Changes since 0.1.2:

- Fixes the full-screen flashes and most of the stray lines on consoles without the Super Game Module.
- When the console misreads a byte from the cart, the stray line or wrong colour it leaves now goes away by itself within a second or two.
- More USB pads work: Xbox 360, Xbox One and Series pads, and the Logitech F310 in either mode. Pads that showed up but never sent their buttons work now too. The Xbox pad support is ported from OGX-Mini (MIT).

It's made with NeoPop 0.71 by neopop_uk (GPL-2.0-or-later), as ported to the Raspberry Pi Pico by xrip, TinyUSB (MIT) and OGX-Mini's Xbox pad drivers (MIT). The plugin is under the GPL-2.0-or-later. The README and THIRD-PARTY.md have the full credits, and vendor/neopop/VENDORED.md has the changes made to NeoPop.

Source: https://github.com/plasticbugs/parrot-plugin-ngpc/tree/v0.1.5
