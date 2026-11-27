// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// test/z80check: the plugin's Z80 (src/ngpz80.c) beside the kit's lib/z80
// (MAME 0.288's), instruction by instruction. lib/z80 runs; before each of
// its instructions (Z80_TRACE) ngpz80 runs the one before and the two are
// compared: every register, the flags, the cycles and every write.
//
//   z80check [N]          N instructions of random code (default 20 million),
//                         with interrupts in IM 0, 1 and 2 and NMIs now and then
//   z80check -m FILE [N]  the 4K of a sound driver at 0x0000 (as the plugin's
//                         Mac harness dumps it), with the Pocket's interrupts
//
// Left out on purpose: the X and Y flags after SCF and CCF (MAME has the Q
// register for them; a sound driver never reads them) and the P flag that
// LD A,I and LD A,R leave when an interrupt comes straight after.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "z80/z80.h"

static uint8_t memB[0x10000];
typedef struct { uint16_t a; uint8_t v; } wlog_t;
static wlog_t logA[64], logB[64];
static int nA, nB;
static void hook(void);

#define Z80_CPUS 1
#define Z80_WR(cpu, a, d) (memB[(a)] = (d), nB < 64 ? (logB[nB].a = (a), logB[nB].v = (d), nB++) : 0)
#define Z80_IRQ_VECTOR(cpu) (z80_set_irq(0, 0), 0xff)
#define Z80_TRACE(cpu) hook()
#include "z80/z80.c"

#include "ngpz80.h"

static uint8_t memA[0x10000];
uint8_t ngpz80_rd(uint16_t a) { return memA[a]; }
void ngpz80_wr(uint16_t a, uint8_t v) {
    memA[a] = v;
    if (nA < 64) { logA[nA].a = a; logA[nA].v = v; nA++; }
}

static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)rng;
}

static long steps, limit, fails, skips_xy;
static int mode_driver;
static uint8_t last_op[4];
static uint16_t last_pc;
static int irq_every = 997, nmi_every = 50021;

static void dump(const char *why, const z80_regs_t *r) {
    fprintf(stderr, "step %ld: %s after %02X %02X %02X %02X at %04X\n", steps, why, last_op[0], last_op[1], last_op[2], last_op[3], last_pc);
    fprintf(stderr, "  MAME pc %04X sp %04X af %04X bc %04X de %04X hl %04X ix %04X iy %04X wz %04X r %02X i %02X im %d iff %d%d halt %d total %llu\n",
            r->pc, r->sp, r->af, r->bc, r->de, r->hl, r->ix, r->iy, r->wz, r->r, r->i, r->im, r->iff1, r->iff2, r->halt,
            (unsigned long long)z80_total(0));
    fprintf(stderr, "  ours pc %04X sp %04X af %04X bc %04X de %04X hl %04X ix %04X iy %04X wz %04X r %02X i %02X im %d iff %d%d halt %d total %llu\n",
            ngpz80.pc.w, ngpz80.sp.w, ngpz80.af.w, ngpz80.bc.w, ngpz80.de.w, ngpz80.hl.w, ngpz80.ix.w, ngpz80.iy.w, ngpz80.wz.w,
            (ngpz80.r & 0x7f) | ngpz80.r7, ngpz80.i, ngpz80.im, ngpz80.iff1, ngpz80.iff2, ngpz80.halt, (unsigned long long)ngpz80.total);
}

static bool takes_int(void) { return ngpz80.nmi || (ngpz80.irq && ngpz80.iff1 && !ngpz80.ei); }

static bool first = true;
static int line_irq, line_nmi;
static uint64_t halt_sync;          // raised for MAME before its instruction: for ours after it
static void hook(void) {
    if (!first) {
        // ours: the instruction MAME just ran, and an interrupt it took after it
        last_pc = ngpz80.pc.w;
        for (int k = 0; k < 4; k++) last_op[k] = memA[(uint16_t)(last_pc + k)];
        nA = 0;
        if (ngpz80.halt) {              // (MAME's halt has no hook: the lines are seen now)
            if (line_irq) ngpz80.irq = 1;
            if (line_nmi) ngpz80.nmi = 1;
            line_irq = line_nmi = 0;
        }
        ngpz80_step();
        bool resumed = false;
        if (ngpz80.halt && halt_sync) {     // MAME sat in it until the run ended (its R and
            ngpz80.total = halt_sync;       // cycles from there aren't compared)
            halt_sync = 0;
            resumed = true;
        }
        if (line_irq) ngpz80.irq = 1;
        if (line_nmi) ngpz80.nmi = 1;
        line_irq = line_nmi = 0;
        while (takes_int() || (ngpz80.halt && ngpz80.total < z80_total(0))) ngpz80_step();
        z80_regs_t r;
        z80_regs(0, &r);
        int bad = 0;
        uint16_t af = ngpz80.af.w, maf = r.af;
        const uint8_t op0 = last_op[0];
        if ((op0 == 0x37 || op0 == 0x3F) && (af & ~0x28) == (maf & ~0x28) && af != maf) { af = maf; ngpz80.af.w = maf; skips_xy++; }
        if (r.pc != ngpz80.pc.w || r.sp != ngpz80.sp.w || maf != af || r.bc != ngpz80.bc.w || r.de != ngpz80.de.w ||
            r.hl != ngpz80.hl.w || r.ix != ngpz80.ix.w || r.iy != ngpz80.iy.w || r.af2 != ngpz80.af2.w ||
            r.bc2 != ngpz80.bc2.w || r.de2 != ngpz80.de2.w || r.hl2 != ngpz80.hl2.w || r.i != ngpz80.i ||
            r.im != ngpz80.im || r.iff1 != ngpz80.iff1 || r.iff2 != ngpz80.iff2)
            bad |= 1;
        if (r.wz != ngpz80.wz.w) bad |= 2;
        if (resumed) {
            ngpz80.r = r.r & 0x7f;
            ngpz80.total = z80_total(0);
        }
        if (r.r != (uint8_t)((ngpz80.r & 0x7f) | ngpz80.r7)) bad |= 4;
        if (z80_total(0) != ngpz80.total) bad |= 8;
        if (nA != nB || memcmp(logA, logB, sizeof(wlog_t) * (size_t)nA)) bad |= 16;
        if (bad) {
            static const char *what[] = {"registers", "WZ", "R", "cycles", "writes"};
            char why[128] = "";
            for (int k = 0; k < 5; k++) if (bad & 1 << k) { strcat(why, what[k]); strcat(why, " "); }
            dump(why, &r);
            if (bad & 16) {
                fprintf(stderr, "  writes MAME:");
                for (int k = 0; k < nB; k++) fprintf(stderr, " %04X=%02X", logB[k].a, logB[k].v);
                fprintf(stderr, "\n  writes ours:");
                for (int k = 0; k < nA; k++) fprintf(stderr, " %04X=%02X", logA[k].a, logA[k].v);
                fprintf(stderr, "\n");
            }
            // carry on from MAME's state
            ngpz80.pc.w = r.pc; ngpz80.sp.w = r.sp; ngpz80.af.w = r.af; ngpz80.bc.w = r.bc; ngpz80.de.w = r.de;
            ngpz80.hl.w = r.hl; ngpz80.ix.w = r.ix; ngpz80.iy.w = r.iy; ngpz80.wz.w = r.wz;
            ngpz80.af2.w = r.af2; ngpz80.bc2.w = r.bc2; ngpz80.de2.w = r.de2; ngpz80.hl2.w = r.hl2;
            ngpz80.r = r.r & 0x7f; ngpz80.r7 = r.r & 0x80; ngpz80.i = r.i; ngpz80.im = r.im;
            ngpz80.iff1 = r.iff1; ngpz80.iff2 = r.iff2; ngpz80.total = z80_total(0);
            memcpy(memA, memB, sizeof memA);
            if (++fails >= 40) { fprintf(stderr, "(40 differences: stopping)\n"); exit(1); }
        }
        nB = 0;
    }
    first = false;
    if (++steps >= limit) { z80_abort(0); return; }
    // the lines, the same for both
    if (irq_every && rnd() % (unsigned)irq_every == 0) { z80_set_irq(0, 1); line_irq = 1; }
    if (nmi_every && rnd() % (unsigned)nmi_every == 0) { z80_set_nmi(0, 1); z80_set_nmi(0, 0); line_nmi = 1; }
    if (!mode_driver && rnd() % 4096 == 0) {         // random code: a new page of it now and then
        const uint16_t p = (uint16_t)(rnd() & 0xff00);
        for (int k = 0; k < 256; k++) memA[p + k] = memB[p + k] = (uint8_t)rnd();
    }
}

int main(int argc, char **argv) {
    limit = 20000000;
    int ai = 1;
    if (ai < argc && !strcmp(argv[ai], "-m")) {
        mode_driver = 1;
        FILE *f = fopen(argv[ai + 1], "rb");
        if (!f || fread(memB, 1, 0x1000, f) != 0x1000) { fprintf(stderr, "can't read %s\n", argv[ai + 1]); return 2; }
        fclose(f);
        ai += 2;
        irq_every = 2000;           // about the Pocket's: a timer's interrupt now and then
        nmi_every = 0;
    } else {
        for (int k = 0; k < 0x10000; k++) memB[k] = (uint8_t)rnd();
    }
    if (ai < argc) limit = atol(argv[ai]);
    memcpy(memA, memB, sizeof memA);
    for (int p = 0; p < 256; p++) z80_rd_page[0][p] = memB + (p << 8);
    z80_start(0);
    z80_reset(0);
    ngpz80_reset(memA);
    z80_regs_t r;
    z80_regs(0, &r);
    if (!mode_driver) {                     // random registers
        r.af = (uint16_t)rnd(); r.bc = (uint16_t)rnd(); r.de = (uint16_t)rnd(); r.hl = (uint16_t)rnd();
        r.ix = (uint16_t)rnd(); r.iy = (uint16_t)rnd(); r.sp = (uint16_t)rnd(); r.pc = (uint16_t)rnd();
        r.af2 = (uint16_t)rnd(); r.bc2 = (uint16_t)rnd(); r.de2 = (uint16_t)rnd(); r.hl2 = (uint16_t)rnd();
        r.i = (uint8_t)rnd();
    }
    z80_set_regs(0, &r);
    z80_regs(0, &r);
    ngpz80.pc.w = r.pc; ngpz80.sp.w = r.sp; ngpz80.af.w = r.af; ngpz80.bc.w = r.bc; ngpz80.de.w = r.de;
    ngpz80.hl.w = r.hl; ngpz80.ix.w = r.ix; ngpz80.iy.w = r.iy; ngpz80.wz.w = r.wz;
    ngpz80.af2.w = r.af2; ngpz80.bc2.w = r.bc2; ngpz80.de2.w = r.de2; ngpz80.hl2.w = r.hl2;
    ngpz80.r = r.r & 0x7f; ngpz80.r7 = r.r & 0x80; ngpz80.i = r.i; ngpz80.im = r.im;
    ngpz80.iff1 = r.iff1; ngpz80.iff2 = r.iff2;
    while (steps < limit) {
        z80_run(0, 1 << 24);
        if (z80_halted(0)) {                // nothing to wake it: an NMI does
            halt_sync = z80_total(0);
            z80_set_nmi(0, 1); z80_set_nmi(0, 0); line_nmi = 1;
        }
    }
    printf("z80check: %ld instructions, %ld differences (%ld SCF/CCF X/Y flags left out)\n", steps, fails, skips_xy);
    return fails != 0;
}
