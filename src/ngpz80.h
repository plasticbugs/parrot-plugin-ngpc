// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// ngpz80: a small Z80 for the Neo Geo Pocket's sound CPU. The kit's lib/z80
// (MAME's, cycle for cycle) is 109 KB of code at any optimisation, more
// than this plugin has room for beside the TLCS-900h; a sound driver needs
// the instructions and their times, not MAME's every step. This one runs
// whole instructions, with the documented flags (and the undocumented X
// and Y bits as the Z80 sets them), IM 0, 1 and 2, NMI, HALT and the EI
// delay. Its memory is the Pocket's: 4K of RAM at 0x0000 (the TLCS-900h's
// 0x7000), the rest through ngpz80_rd() and ngpz80_wr().
//
// test/z80check runs it beside lib/z80 on the games' sound drivers and
// compares them instruction by instruction.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef union {
    uint16_t w;
    struct { uint8_t l, h; } b;
} ngpz80_pair_t;

typedef struct {
    ngpz80_pair_t af, bc, de, hl, ix, iy, sp, pc, af2, bc2, de2, hl2, wz;
    uint8_t i, r, r7, im, iff1, iff2, halt, ei;    // ei: an EI just ran (no interrupt yet)
    uint8_t irq, nmi;                               // the lines: irq held until taken, nmi pending
    uint8_t *mem;                                   // its 4K of RAM
    uint64_t total;                                 // cycles run since the reset
} ngpz80_t;

extern ngpz80_t ngpz80;
extern uint32_t ngpz80_idle;       // cycles let pass in idle loops (the plugin's numbers)

void ngpz80_reset(uint8_t *mem);
// runs whole instructions until at least `cycles` have passed (or it halts
// with nothing to wake it, or waits in an idle loop: the rest pass at
// once); returns the cycles run
int ngpz80_run(int cycles);
// one instruction (or the interrupt it takes first); its cycles
int ngpz80_step(void);

// the board's: an access outside the RAM
uint8_t ngpz80_rd(uint16_t a);
void ngpz80_wr(uint16_t a, uint8_t v);
