# vendor/neopop

NeoPop 0.71, the Neo Geo Pocket (Color) emulator by neopop_uk, as
[xrip/pico-neogeo-pocket](https://github.com/xrip/pico-neogeo-pocket) has
it for the RP2040, at commit `14b86ed0255ad8c39939578a3077d096db6a1afd`
(`src/neopop/`). GPL-2.0-or-later, as each file's header says. The
original NeoPop readme and notes are in `docs/`.

The first commit that adds this folder has the files as they came. The
changes after it are all marked `(Parrot Cart)` where they aren't
obvious.

## Left out

- `z80/`: Marat Fayzullin's Z80. Its license allows no commercial use,
  so it can't go out with GPL code. The plugin's own Z80 is
  `src/ngpz80.c` (GPL-2.0-or-later), checked instruction by instruction
  against MAME's (`test/z80check/`).
- `gfx_scanline_colour.c`, `gfx_scanline_mono.c`: the plugin draws the
  lines itself (`src/ngpcv.c`).
- `state.c`, `state.h`: no save states.
- The TLCS-900h disassembler.

## Changed

- **Every file**: no `#pragma GCC optimize("Ofast")` (CMakeLists.txt
  builds these files with `-O3`).
- **neopop.c, neopop.h**: `emulate_frame()`, a frame from one vertical
  blank to the next, and `system_line()` at the end of each line. The
  frame buffer and NeoPop's frame skipping are gone; the system draws a
  line at a time (`gfx_draw_on`, `system_draw_line()`). `ram[]` is
  0xC004 bytes. `bios` is a pointer the system sets.
- **TLCS900h_interpret.c, .h, _single.c, _dst.c, _reg.c, _src.c**: idle
  loops. A backward jump of 256 bytes or less checks whether nothing has
  changed since the last time it came there (the registers, all four
  banks, SR and the writes that changed memory); if so, the time to the
  next thing that can change what the loop reads (the line's end or a
  timer's tick) passes at once. HALT does the same. `TLCS900h_line()`
  runs the CPU to the end of a line, with the first steps of each
  instruction inlined.
- **mem.c, mem.h**: reads through a table of 64K banks (RAM, the ROM in
  PSRAM, the BIOS image), inlined; writes to 0x0100-0x7FFF straight to
  RAM. A write counts in `mem_writes` only when it changes something.
  The writes that matter to the plugin set flags: palettes
  (`gfx_pal_dirty`), sprites (`gfx_spr_dirty`), the timers. A write to
  the Z80's control registers (0xB6-0xBC) first brings the Z80 up to the
  same moment. After a flash command at 0x220000 or 0x230000
  the table is emptied until the status read that follows, so that read
  still gets NeoPop's answer (0xFF, erased).
- **interrupt.c, interrupt.h**: the timers are brought up to date only
  when one is due to tick or the game touches them (`timers_sync()`),
  not after every instruction. The line's end is `line_end()`.
- **Z80_interface.c, .h**: the glue for `src/ngpz80.c`. The Z80 runs a
  line at a time, after the TLCS-900h's part of it. It is reset when the
  game turns it on, and its interrupts are ignored while it is off.
- **bios.c, bios.h**: the 64K BIOS image (NeoPop's own, with its font
  and the calls it emulates) is made by `bios_install()` where the system
  points `bios`, not kept as a 64K array. The clock comes from
  `system_rtc()`.
- **flash.c, flash.h**: the game's saves (NeoPop's `.ngf`) are made in a
  buffer the system gives (`flash_file`), with no `malloc`; `flash_dirty`
  says a save is owed.
- **sound.c, sound.h**: the two sound chips are kept as registers only,
  which the plugin reads once a frame and plays on the ColecoVision's
  SN76489. The DAC's bytes go to `system_dac_write()`.
- **gfx.c, gfx.h**: no frame buffer or scanline renderers.
- **dma.c, rom.c**: small fixes for the above.
