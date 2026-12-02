#include <pebble.h>

/* LinesWatch - a minimalistic watchface inspired by the Tokyo Flash
   "Kisai Stencil". The screen is split in four quadrants by a cross; each
   quadrant shows one digit of HH:MM. A digit starts as a full "8" stencil
   (two dots plus eight possible bars) and the bars that are *drawn* are the
   ones that cut the stencil open. Bars slide in and out on every change.

   Geometry is computed from the screen size at load time, so the same code
   runs on 144x168 (aplite/basalt/diorite/flint) and 200x228 (emery). */

#define NUM_QUADRANTS 4
#define NUM_SEGMENTS 8
#define NUM_POINTS 2
#define ANIMATION_MS 2000

#define BACKGROUND_COLOR GColorBlack
#define FOREGROUND_COLOR GColorWhite

typedef struct {
  GRect visible;    /* frame when the bar is shown */
  GRect invisible;  /* zero-size frame the bar retracts to */
} Segment;

typedef struct {
  Layer *layer;
  Layer *points[NUM_POINTS];
  Layer *segments[NUM_SEGMENTS];
  Animation *animations[NUM_SEGMENTS];
  uint8_t current_segments;
} Quadrant;

static Window *s_window;
static Layer *s_cross;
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

/*******************/
/* DRAWING         */
/*******************/

static void fill_layer(Layer *layer, GContext *ctx) {
  graphics_context_set_fill_color(ctx, FOREGROUND_COLOR);
  graphics_fill_rect(ctx, layer_get_bounds(layer), 0, GCornerNone);
}

static void draw_cross(Layer *layer, GContext *ctx) {
  const GRect b = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, FOREGROUND_COLOR);
  graphics_fill_rect(ctx, GRect((b.size.w - s_stroke) / 2, 0, s_stroke, b.size.h), 0, GCornerNone);
  graphics_fill_rect(ctx, GRect(0, (b.size.h - s_stroke) / 2, b.size.w, s_stroke), 0, GCornerNone);
}

/*************/
/* SEGMENTS  */
/*************/

/* Since SDK 3 the system destroys an animation once it stops, so we only keep
   a handle while it runs and clear it from the stopped handler. The context
   is the slot that holds the handle. */
static void animation_stopped(Animation *animation, bool finished, void *context) {
  Animation **slot = context;
  if (*slot == animation) {
    *slot = NULL;
  }
}

static void cancel_animation(Animation **slot) {
  if (*slot) {
    animation_unschedule(*slot);  /* fires animation_stopped, which clears *slot */
    *slot = NULL;
  }
}

static void segment_animate(Quadrant *quadrant, int id, bool show) {
  Layer *layer = quadrant->segments[id];
  Animation **slot = &quadrant->animations[id];

  cancel_animation(slot);

  /* Start from wherever the bar currently is, so an interrupted transition
     continues smoothly instead of jumping. */
  GRect from = layer_get_frame(layer);
  GRect to = show ? s_segments[id].visible : s_segments[id].invisible;

  PropertyAnimation *prop = property_animation_create_layer_frame(layer, &from, &to);
  if (!prop) {
    layer_set_frame(layer, to);
    return;
  }
  Animation *anim = property_animation_get_animation(prop);
  animation_set_duration(anim, ANIMATION_MS);
  animation_set_curve(anim, AnimationCurveLinear);
  animation_set_handlers(anim, (AnimationHandlers){ .stopped = animation_stopped }, slot);
  *slot = anim;
  animation_schedule(anim);
}

static void quadrant_show_digit(Quadrant *quadrant, int digit) {
  const uint8_t next = DIGIT_MASKS[digit % 10];
  const uint8_t changed = quadrant->current_segments ^ next;
  for (int i = 0; i < NUM_SEGMENTS; i++) {
    if (changed & (1 << i)) {
      segment_animate(quadrant, i, next & (1 << i));
    }
  }
  quadrant->current_segments = next;
}

/*************/
/* QUADRANTS */
/*************/

static void quadrant_init(Quadrant *quadrant, GRect frame, Layer *parent) {
  quadrant->layer = layer_create(frame);

  for (int i = 0; i < NUM_POINTS; i++) {
    quadrant->points[i] = layer_create(s_points[i]);
    layer_set_update_proc(quadrant->points[i], fill_layer);
    layer_add_child(quadrant->layer, quadrant->points[i]);
  }

  for (int i = 0; i < NUM_SEGMENTS; i++) {
    quadrant->segments[i] = layer_create(s_segments[i].invisible);
    layer_set_update_proc(quadrant->segments[i], fill_layer);
    layer_add_child(quadrant->layer, quadrant->segments[i]);
    quadrant->animations[i] = NULL;
  }

  quadrant->current_segments = 0;
  layer_add_child(parent, quadrant->layer);
}

static void quadrant_deinit(Quadrant *quadrant) {
  /* Stop animations before destroying the layers they animate. */
  for (int i = 0; i < NUM_SEGMENTS; i++) {
    cancel_animation(&quadrant->animations[i]);
    layer_destroy(quadrant->segments[i]);
  }
  for (int i = 0; i < NUM_POINTS; i++) {
    layer_destroy(quadrant->points[i]);
  }
  layer_destroy(quadrant->layer);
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
  quadrant_show_digit(&s_quadrants[0], hour / 10);
  quadrant_show_digit(&s_quadrants[1], hour % 10);
  quadrant_show_digit(&s_quadrants[2], t->tm_min / 10);
  quadrant_show_digit(&s_quadrants[3], t->tm_min % 10);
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

  s_cross = layer_create(bounds);
  layer_set_update_proc(s_cross, draw_cross);
  layer_add_child(root, s_cross);

  quadrant_init(&s_quadrants[0], GRect(0, 0, left_w, top_h), root);
  quadrant_init(&s_quadrants[1], GRect(right_x, 0, right_w, top_h), root);
  quadrant_init(&s_quadrants[2], GRect(0, bottom_y, left_w, bottom_h), root);
  quadrant_init(&s_quadrants[3], GRect(right_x, bottom_y, right_w, bottom_h), root);

  /* Draw the current time immediately instead of waiting for the next minute. */
  time_t now = time(NULL);
  update_time(localtime(&now));
}

static void window_unload(Window *window) {
  for (int i = 0; i < NUM_QUADRANTS; i++) {
    quadrant_deinit(&s_quadrants[i]);
  }
  layer_destroy(s_cross);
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
