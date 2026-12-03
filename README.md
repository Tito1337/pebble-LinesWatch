# LinesWatch for Pebble

> **This repository is archived and no longer maintained.**
> The maintained version, ported to the current Pebble SDK with Pebble Time 2 support, lives at **[Fullmono/pebble-LinesWatch](https://github.com/Fullmono/pebble-LinesWatch)**. Please send issues and pull requests there.

LinesWatch is a beautiful and minimalistic watch face for the Pebble watch.

![Animated GIF](http://www.mypebblefaces.com/files/5313/6622/3207/Lines3.gif) -  ![Actual picture](http://i.imgur.com/vGckS3M.jpg)

Inspired by [Elzor's concept](http://www.mypebblefaces.com/view?fID=295&aName=Elzor&pageTitle=LinesWatch&auID=6) that was adapted from [Tokyo Flash "Kisai Stencil"](http://www.tokyoflash.com/fr/watches/kisai/stencil/).

## Changelog

### New in version 3.0
* Ported to Pebble SDK 3/4 (package.json project, per-platform wscript)
* Runs on Pebble Time 2 (emery, 200x228) as well as aplite, basalt, diorite and flint; layout is computed from the screen size
* Fixed a crash on SDK 3+: finished animations are freed by the system and were being destroyed a second time
* The time is drawn as soon as the face opens instead of after the next minute tick
* Interrupted transitions continue from the bar's current position
* Lower power: one drawing layer instead of 26, and one shared 2 s linear transition at 15 fps (~30 redraws per minute change instead of ~60)
* No animation (single redraw) when the battery is at 20% or less and not charging, or during Quiet Time

![Pebble Time 2](screenshots/emery.png) ![Pebble Time](screenshots/basalt.png)

## Building

    pebble build
    pebble install --emulator emery   # or --phone <ip>

### New in version 2.1
* Fixed a rare bug crashing the Pebble when the minute ticks while already drawing some segments (like when exiting the menu at 11:59:59)

### New in version 2.0
* Animated transitions !
* Enormous rewriting of the code

### New in version 1.1
* Improved design of some numbers (serif on the 1, dots in the 6, 8 and 9)
* Drawing of the time done before the face is loaded
* 12-hour format support

Enjoy ;-)

## License

LinesWatch is released under the [MIT License](LICENSE).

Thanks to the contributors to this repository: Harold De Armas (Pebble 2.0 SDK port, #2), Victor Dieppa Garriga (app icon and header fix, #4) and jawshuwah (#5). If you contributed and object to the MIT License, open an issue on the maintained fork and your contribution will be removed or replaced.
