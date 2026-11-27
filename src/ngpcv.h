// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// ngpcv: the Neo Geo Pocket's picture a line at a time, in the TMS9918's
// colours. NeoPop's own renderers (gfx_scanline_colour.c and _mono.c) drew
// 16-bit pixels into a 256 x 256 frame buffer; this draws the same planes,
// sprites and window into one line of TMS9918 colours (1-15), which the
// plugin hands to nescv a band of 8 lines at a time.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define NGPCV_W 160             // the Pocket's screen
#define NGPCV_H 152
#define NGPCV_X 48              // where it goes in the ColecoVision's 256 x 192: whole cells, in the middle
#define NGPCV_Y 16

// once: the colour tables
void ngpcv_init(void);

// line (0-151) of the picture, as the Pocket's video chip has it now (and
// NeoPop's delayed settings, gfx.h), into out[0..159]. It draws tiles and
// sprites that hang off the edges whole: out[-8..-1] and out[160..167] are
// written too, and must be there.
void ngpcv_line(uint8_t line, uint8_t *out);

// the TMS9918 colour of a Pocket Color colour (12 bits: 0x0BGR)
uint8_t ngpcv_colour(uint16_t bgr);

// lines drawn so far, for the plugin's numbers
extern uint32_t ngpcv_lines_drawn;
