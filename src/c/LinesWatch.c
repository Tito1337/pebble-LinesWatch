#include <pebble.h>

/* LinesWatch - a minimalistic watchface inspired by the Tokyo Flash
   "Kisai Stencil". The screen is split in four quadrants by a cross; each
   quadrant shows one digit of HH:MM. A digit starts as a full "8" stencil
   (two dots plus eight possible bars) and the bars that are *drawn* are the
   ones that cut the stencil open. Bars slide in and out on every change.

   Geometry is computed from the screen size at load time, so the same code
   runs on 144x168 (aplite/basalt/diorite/flint) and 200x228 (emery).

   Power notes:
   - Everything is drawn by a single layer, so a frame is one cheap pass.
   - All bars of a transition share one AppTimer running at ~15 fps for
     TRANSITION_FRAMES frames, instead of one PropertyAnimation per bar at the
     framework's ~30 fps for 2 s. That is ~12 renders per minute change
     instead of ~60.
   - The transition is skipped (one redraw only) when the battery is low and
     not charging, or while Quiet Time is active. */

#define NUM_QUADRANTS 4
#define NUM_SEGMENTS 8
#define NUM_POINTS 2

#define TRANSITION_FRAMES 12
#define FRAME_INTERVAL_MS 66
#define LOW_BATTERY_PERCENT 20

/* Progress of a bar: 0 = retracted, FULL = fully drawn. */
#define FULL 256

#define BACKGROUND_COLOR GColorBlack
#define FOREGROUND_COLOR GColorWhite

typedef struct {
  GRect visible;    /* frame when the bar is shown */
  GRect invisible;  /* zero-size frame the bar retracts to */
} Segment;

typedef struct {
  GPoint origin;                    /* top-left of the quadrant on screen */
  uint8_t mask;                     /* target segments for the current digit */
  int16_t start[NUM_SEGMENTS];      /* progress when the transition began */
  int16_t target[NUM_SEGMENTS];     /* progress at the end of the transition */
} Quadrant;

static Window *s_window;
static Layer *s_canvas;
static AppTimer *s_timer;
static int s_frame = TRANSITION_FRAMES;  /* TRANSITION_FRAMES = idle */

static Quadrant s_quadrants[NUM_QUADRANTS];
static Segment s_segments[NUM_SEGMENTS];
static GRect s_points[NUM_POINTS];
static int s_stroke;

/* Bit i of a digit mask = segment i is drawn (i.e. the stencil is cut there). */
static const uint8_t DIGIT_MASKS[10] = {
  0x08,  /* 0: 0b00001000 */
  0x0B,  /* 1: 0b00001011 */
  0x84,  /* 2: 0b10000100 */
  0x90,  /* 3: 0b10010000 */
  0x52,  /* 4: 0b01010010 */
  0x30,  /* 5: 0b00110000 */
  0x20,  /* 6: 0b00100000 */
  0x8A,  /* 7: 0b10001010 */
  0x00,  /* 8: 0b00000000 */
  0x10,  /* 9: 0b00010000 */
};

/*************/
/* GEOMETRY  */
/*************/

/* Derive the segment and point rectangles for a quadrant of size w x h with
   bar thickness t. On 144x168 with t=4 this reproduces the original
   hand-tuned coordinates exactly (quadrant 70x82, cx=33, a=25, y2=53). */
static void compute_geometry(int w, int h, int t) {
  const int cx = (w - t) / 2;      /* x of the central vertical column */
  const int a = (h * 25) / 82;     /* y of the upper dot */
  const int y2 = h - a - t;        /* y of the lower dot */

  s_points[0] = GRect(cx, a, t, t);
  s_points[1] = GRect(cx, y2, t, t);

  /* 0: serif left of the top stem (the flag on the "1") */
  s_segments[0] = (Segment){ GRect(cx - t, 0, t, a + t), GRect(cx - t, a + t, t, 0) };
  /* 1: lower stem, lower dot to bottom edge */
  s_segments[1] = (Segment){ GRect(cx, y2, t, h - y2), GRect(cx, y2 + t, t, 0) };
  /* 2: lower bar, centre to right edge */
  s_segments[2] = (Segment){ GRect(cx, y2, w - cx, t), GRect(cx + t, y2, 0, t) };
  /* 3: middle stem between the two dots */
  s_segments[3] = (Segment){ GRect(cx, a, t, y2 + t - a), GRect(cx, y2, t, 0) };
  /* 4: lower bar, left edge to centre */
  s_segments[4] = (Segment){ GRect(0, y2, cx + t, t), GRect(cx, y2, 0, t) };
  /* 5: upper bar, centre to right edge */
  s_segments[5] = (Segment){ GRect(cx, a, w - cx, t), GRect(cx + t, a, 0, t) };
  /* 6: upper stem, top edge to upper dot */
  s_segments[6] = (Segment){ GRect(cx, 0, t, a + t), GRect(cx, a, t, 0) };
  /* 7: upper bar, left edge to centre */
  s_segments[7] = (Segment){ GRect(0, a, cx + t, t), GRect(cx, a, 0, t) };
}

/*************/
/* PROGRESS  */
/*************/

/* Ease-out (quadratic): fast start, gentle landing. Returns 0..FULL. */
static int eased(int frame) {
  const int inv = TRANSITION_FRAMES - frame;
  return FULL - (FULL * inv * inv) / (TRANSITION_FRAMES * TRANSITION_FRAMES);
}

static int segment_progress(const Quadrant *q, int i) {
  return q->start[i] + ((q->target[i] - q->start[i]) * eased(s_frame)) / FULL;
}

static int lerp(int from, int to, int p) {
  return from + ((to - from) * p) / FULL;
}

/*************/
/* DRAWING   */
/*************/

static void fill(GContext *ctx, GPoint origin, GRect r) {
  if (r.size.w > 0 && r.size.h > 0) {
    r.origin.x += origin.x;
    r.origin.y += origin.y;
    graphics_fill_rect(ctx, r, 0, GCornerNone);
  }
}

static void canvas_update(Layer *layer, GContext *ctx) {
  const GRect b = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, FOREGROUND_COLOR);

  /* Cross */
  graphics_fill_rect(ctx, GRect((b.size.w - s_stroke) / 2, 0, s_stroke, b.size.h), 0, GCornerNone);
  graphics_fill_rect(ctx, GRect(0, (b.size.h - s_stroke) / 2, b.size.w, s_stroke), 0, GCornerNone);

  for (int q = 0; q < NUM_QUADRANTS; q++) {
    const Quadrant *quad = &s_quadrants[q];

    for (int i = 0; i < NUM_POINTS; i++) {
      fill(ctx, quad->origin, s_points[i]);
    }

    for (int i = 0; i < NUM_SEGMENTS; i++) {
      const int p = segment_progress(quad, i);
      if (p <= 0) continue;
      const GRect v = s_segments[i].visible;
      const GRect h = s_segments[i].invisible;
      fill(ctx, quad->origin, GRect(lerp(h.origin.x, v.origin.x, p),
                                    lerp(h.origin.y, v.origin.y, p),
                                    lerp(h.size.w, v.size.w, p),
                                    lerp(h.size.h, v.size.h, p)));
    }
  }
}

/***************/
/* TRANSITIONS */
/***************/

static void frame_tick(void *context) {
  s_frame++;
  layer_mark_dirty(s_canvas);
  s_timer = (s_frame < TRANSITION_FRAMES)
              ? app_timer_register(FRAME_INTERVAL_MS, frame_tick, NULL)
              : NULL;
}

static bool should_animate(void) {
  if (quiet_time_is_active()) {
    return false;
  }
  const BatteryChargeState battery = battery_state_service_peek();
  return battery.is_plugged || battery.charge_percent > LOW_BATTERY_PERCENT;
}

/* Start a transition from wherever each bar is now towards new_masks. */
static void show_digits(const uint8_t new_masks[NUM_QUADRANTS]) {
  bool changed = false;

  for (int q = 0; q < NUM_QUADRANTS; q++) {
    Quadrant *quad = &s_quadrants[q];
    changed |= (quad->mask != new_masks[q]);
    for (int i = 0; i < NUM_SEGMENTS; i++) {
      quad->start[i] = segment_progress(quad, i);  /* freeze current position */
      quad->target[i] = (new_masks[q] & (1 << i)) ? FULL : 0;
    }
    quad->mask = new_masks[q];
  }

  if (!changed && s_frame >= TRANSITION_FRAMES) {
    return;  /* nothing moved: no redraw at all */
  }

  if (s_timer) {
    app_timer_cancel(s_timer);
    s_timer = NULL;
  }

  if (should_animate()) {
    s_frame = 0;
    s_timer = app_timer_register(FRAME_INTERVAL_MS, frame_tick, NULL);
  } else {
    s_frame = TRANSITION_FRAMES;  /* jump straight to the end state */
  }
  layer_mark_dirty(s_canvas);
}

/****************/
/* TIME         */
/****************/

static void update_time(struct tm *t) {
  int hour = t->tm_hour;
  if (!clock_is_24h_style()) {
    hour %= 12;
    if (hour == 0) hour = 12;
  }
  const uint8_t masks[NUM_QUADRANTS] = {
    DIGIT_MASKS[hour / 10],
    DIGIT_MASKS[hour % 10],
    DIGIT_MASKS[t->tm_min / 10],
    DIGIT_MASKS[t->tm_min % 10],
  };
  show_digits(masks);
}

static void tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  update_time(tick_time);
}

/****************/
/* WINDOW       */
/****************/

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds(root);

  /* 4px bars on 144-wide screens, 6px on emery's 200-wide screen. */
  s_stroke = bounds.size.w >= 200 ? 6 : 4;

  /* Cross splits the screen; quadrants are what's left on each side. */
  const int left_w = (bounds.size.w - s_stroke) / 2;
  const int top_h = (bounds.size.h - s_stroke) / 2;
  const int right_x = left_w + s_stroke;
  const int bottom_y = top_h + s_stroke;
  const int right_w = bounds.size.w - right_x;
  const int bottom_h = bounds.size.h - bottom_y;

  /* All quadrants share one geometry; use the smaller size so nothing
     overhangs when the screen splits unevenly. */
  compute_geometry(left_w < right_w ? left_w : right_w,
                   top_h < bottom_h ? top_h : bottom_h, s_stroke);

  const GPoint origins[NUM_QUADRANTS] = {
    GPoint(0, 0), GPoint(right_x, 0), GPoint(0, bottom_y), GPoint(right_x, bottom_y),
  };
  for (int q = 0; q < NUM_QUADRANTS; q++) {
    s_quadrants[q] = (Quadrant){ .origin = origins[q] };  /* all bars retracted */
  }
  s_frame = TRANSITION_FRAMES;

  s_canvas = layer_create(bounds);
  layer_set_update_proc(s_canvas, canvas_update);
  layer_add_child(root, s_canvas);

  /* Draw the current time immediately instead of waiting for the next minute. */
  time_t now = time(NULL);
  update_time(localtime(&now));
}

static void window_unload(Window *window) {
  if (s_timer) {
    app_timer_cancel(s_timer);
    s_timer = NULL;
  }
  layer_destroy(s_canvas);
}

/****************/
/* APP          */
/****************/

static void init(void) {
  s_window = window_create();
  window_set_background_color(s_window, BACKGROUND_COLOR);
  window_set_window_handlers(s_window, (WindowHandlers){
    .load = window_load,
    .unload = window_unload,
  });
  window_stack_push(s_window, true);
  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
