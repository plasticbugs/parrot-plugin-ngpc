// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// ngpz80.c -- see ngpz80.h. Written from the Z80's documentation (Zilog's
// user manual and "The Undocumented Z80 Documented", Sean Young): the
// opcodes decoded by their fields, one switch for the main table, CB, ED and
// the DD and FD prefixes, which put IX or IY (and their halves) where HL
// is, (IX+d) where (HL) is.
#include "ngpz80.h"

#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define HOT __attribute__((section(".time_critical.ngpz80")))
#else
#define HOT
#endif

ngpz80_t ngpz80;
uint32_t ngpz80_idle;
#define Z ngpz80

enum { CF = 1, NF = 2, PF = 4, VF = 4, XF = 8, HF = 16, YF = 32, ZF = 64, SF = 128 };

static uint8_t SZ[256], SZP[256], SZHV_INC[256], SZHV_DEC[256];

#define A  Z.af.b.h
#define F  Z.af.b.l
#define B  Z.bc.b.h
#define C  Z.bc.b.l
#define D  Z.de.b.h
#define E  Z.de.b.l
#define H  Z.hl.b.h
#define L  Z.hl.b.l
#define BC Z.bc.w
#define DE Z.de.w
#define HL Z.hl.w
#define SP Z.sp.w
#define PC Z.pc.w
#define WZ Z.wz.w

// the writes that changed something (a write to the board always), for
// the idle loops (loop_check)
static uint32_t z_writes;

#ifdef NGPZ80_ALL_BUS                       // (test/z80check: every access to the board)
static inline uint8_t rd(uint16_t a) { return ngpz80_rd(a); }
static inline void wr(uint16_t a, uint8_t v) { z_writes++; ngpz80_wr(a, v); }
#else
static inline uint8_t rd(uint16_t a) { return a < 0x1000 ? Z.mem[a] : ngpz80_rd(a); }
static inline void wr(uint16_t a, uint8_t v) {
    if (a < 0x1000) {
        if (Z.mem[a] != v) {
            Z.mem[a] = v;
            z_writes++;
        }
    } else {
        z_writes++;
        ngpz80_wr(a, v);
    }
}
#endif

// Idle loops. ngpz80_run() runs a slice of time in which nothing outside
// the Z80 changes (the TLCS-900h runs before and after it), so a loop
// that comes back to the same jump with the same registers and nothing
// changed in between would do the same for the rest of the slice: a
// sound driver waiting for its next interrupt or command. z_idle says so,
// and ngpz80_run() lets the rest of the time pass at once.
static bool z_idle;
// something for ngpz80_run() to look at before the next instruction: an EI,
// a HALT, interrupts let in again, an idle loop. (Between instructions it
// looks at nothing else: the interrupt lines change only between slices.)
static uint8_t z_attn;
static uint16_t idle_pc = 0xFFFF, idle_r[12];
static uint32_t idle_w;

static uint8_t idle_miss;

static inline uint16_t irq_state(void) { return (uint16_t)(Z.iff1 | Z.iff2 << 1 | Z.im << 2 | Z.i << 8); }

static void loop_check(void) {
    if (Z.pc.w == idle_pc && z_writes == idle_w) {
        // (the ones a loop changes most often first)
        if (Z.af.w == idle_r[0] && Z.bc.w == idle_r[1] && Z.de.w == idle_r[2] && Z.hl.w == idle_r[3] &&
            Z.ix.w == idle_r[4] && Z.iy.w == idle_r[5] && Z.sp.w == idle_r[6] && Z.af2.w == idle_r[7] &&
            Z.bc2.w == idle_r[8] && Z.de2.w == idle_r[9] && Z.hl2.w == idle_r[10] && irq_state() == idle_r[11]) {
            z_idle = true;
            z_attn = 1;
            return;
        }
        // Not the same: the snapshot is kept for 7 times more. A match with
        // an older one, with nothing written since, says as much (the Z80
        // came round to where it was), and a loop that counts is copied
        // less often.
        if (++idle_miss & 7) return;
    }
    idle_miss = 0;
    idle_pc = Z.pc.w;
    idle_w = z_writes;
    idle_r[0] = Z.af.w;
    idle_r[1] = Z.bc.w;
    idle_r[2] = Z.de.w;
    idle_r[3] = Z.hl.w;
    idle_r[4] = Z.ix.w;
    idle_r[5] = Z.iy.w;
    idle_r[6] = Z.sp.w;
    idle_r[7] = Z.af2.w;
    idle_r[8] = Z.bc2.w;
    idle_r[9] = Z.de2.w;
    idle_r[10] = Z.hl2.w;
    idle_r[11] = irq_state();
}
#define BACK(from) do { if (PC <= (from)) loop_check(); } while (0)
static inline uint16_t rd16(uint16_t a) { return (uint16_t)(rd(a) | rd((uint16_t)(a + 1)) << 8); }
static inline void wr16(uint16_t a, uint16_t v) {
    wr(a, (uint8_t)v);
    wr((uint16_t)(a + 1), (uint8_t)(v >> 8));
}
static inline uint8_t fetch(void) { return rd(PC++); }
static inline uint16_t fetch16(void) {
    uint16_t v = rd16(PC);
    PC += 2;
    return v;
}
static inline void push(uint16_t v) {      // high byte first, as the Z80 does
    wr(--SP, (uint8_t)(v >> 8));
    wr(--SP, (uint8_t)v);
}
static inline uint16_t pop(void) {
    uint16_t v = rd16(SP);
    SP += 2;
    return v;
}

// ---- the arithmetic ----------------------------------------------------------------------
static inline void add8(uint8_t v) {
    const unsigned r = A + v;
    F = (uint8_t)(SZ[r & 0xFF] | (r >> 8 & CF) | ((A ^ r ^ v) & HF) | (((v ^ A ^ 0x80) & (v ^ r) & 0x80) >> 5));
    A = (uint8_t)r;
}
static inline void adc8(uint8_t v) {
    const unsigned r = A + v + (F & CF);
    F = (uint8_t)(SZ[r & 0xFF] | (r >> 8 & CF) | ((A ^ r ^ v) & HF) | (((v ^ A ^ 0x80) & (v ^ r) & 0x80) >> 5));
    A = (uint8_t)r;
}
static inline void sub8(uint8_t v) {
    const unsigned r = (unsigned)A - v;
    F = (uint8_t)(SZ[r & 0xFF] | (r >> 8 & CF) | NF | ((A ^ r ^ v) & HF) | (((v ^ A) & (A ^ r) & 0x80) >> 5));
    A = (uint8_t)r;
}
static inline void sbc8(uint8_t v) {
    const unsigned r = (unsigned)A - v - (F & CF);
    F = (uint8_t)(SZ[r & 0xFF] | (r >> 8 & CF) | NF | ((A ^ r ^ v) & HF) | (((v ^ A) & (A ^ r) & 0x80) >> 5));
    A = (uint8_t)r;
}
static inline void cp8(uint8_t v) {
    const unsigned r = (unsigned)A - v;
    F = (uint8_t)((SZ[r & 0xFF] & ~(YF | XF)) | (v & (YF | XF)) | (r >> 8 & CF) | NF | ((A ^ r ^ v) & HF) |
                  (((v ^ A) & (A ^ r) & 0x80) >> 5));
}
static inline void and8(uint8_t v) { A &= v; F = SZP[A] | HF; }
static inline void xor8(uint8_t v) { A ^= v; F = SZP[A]; }
static inline void or8(uint8_t v) { A |= v; F = SZP[A]; }
static inline uint8_t inc8(uint8_t v) { v++; F = (F & CF) | SZHV_INC[v]; return v; }
static inline uint8_t dec8(uint8_t v) { v--; F = (F & CF) | SZHV_DEC[v]; return v; }

static inline void alu(int op, uint8_t v) {
    switch (op) {
    case 0: add8(v); break;
    case 1: adc8(v); break;
    case 2: sub8(v); break;
    case 3: sbc8(v); break;
    case 4: and8(v); break;
    case 5: xor8(v); break;
    case 6: or8(v); break;
    default: cp8(v); break;
    }
}

static inline uint16_t add16(uint16_t a, uint16_t b) {
    const uint32_t r = (uint32_t)a + b;
    WZ = (uint16_t)(a + 1);
    F = (uint8_t)((F & (SF | ZF | VF)) | (((a ^ r ^ b) >> 8) & HF) | ((r >> 16) & CF) | ((r >> 8) & (YF | XF)));
    return (uint16_t)r;
}
static inline void adc16(uint16_t b) {
    const uint32_t r = (uint32_t)HL + b + (F & CF);
    WZ = (uint16_t)(HL + 1);
    F = (uint8_t)((((HL ^ r ^ b) >> 8) & HF) | ((r >> 16) & CF) | ((r >> 8) & (SF | YF | XF)) | ((r & 0xFFFF) ? 0 : ZF) |
                  (((b ^ HL ^ 0x8000) & (b ^ r) & 0x8000) >> 13));
    HL = (uint16_t)r;
}
static inline void sbc16(uint16_t b) {
    const uint32_t r = (uint32_t)HL - b - (F & CF);
    WZ = (uint16_t)(HL + 1);
    F = (uint8_t)((((HL ^ r ^ b) >> 8) & HF) | NF | ((r >> 16) & CF) | ((r >> 8) & (SF | YF | XF)) | ((r & 0xFFFF) ? 0 : ZF) |
                  (((b ^ HL) & (HL ^ r) & 0x8000) >> 13));
    HL = (uint16_t)r;
}

// CB's shifts and rotates (op 0-7: RLC RRC RL RR SLA SRA SLL SRL)
static inline uint8_t rot(int op, uint8_t v) {
    uint8_t r, c;
    switch (op) {
    case 0: c = v >> 7; r = (uint8_t)(v << 1 | c); break;
    case 1: c = v & 1; r = (uint8_t)(v >> 1 | c << 7); break;
    case 2: c = v >> 7; r = (uint8_t)(v << 1 | (F & CF)); break;
    case 3: c = v & 1; r = (uint8_t)(v >> 1 | (F & CF) << 7); break;
    case 4: c = v >> 7; r = (uint8_t)(v << 1); break;
    case 5: c = v & 1; r = (uint8_t)(v >> 1 | (v & 0x80)); break;
    case 6: c = v >> 7; r = (uint8_t)(v << 1 | 1); break;
    default: c = v & 1; r = v >> 1; break;
    }
    F = SZP[r] | c;
    return r;
}

static inline void bit(int b, uint8_t v, uint8_t xy) {
    F = (uint8_t)((F & CF) | HF | (xy & (YF | XF)));
    if (!(v & (1 << b))) F |= ZF | PF;
    else if (b == 7) F |= SF;
}

static inline bool cond(int c) {
    switch (c) {
    case 0: return !(F & ZF);
    case 1: return F & ZF;
    case 2: return !(F & CF);
    case 3: return F & CF;
    case 4: return !(F & PF);
    case 5: return F & PF;
    case 6: return !(F & SF);
    default: return F & SF;
    }
}

// ---- the times -----------------------------------------------------------------------------
// the main table's cycles (a jump or call not taken; taken adds CC_EX's)
static const uint8_t CC[256] = {
    4, 10, 7, 6, 4, 4, 7, 4, 4, 11, 7, 6, 4, 4, 7, 4,
    8, 10, 7, 6, 4, 4, 7, 4, 12, 11, 7, 6, 4, 4, 7, 4,
    7, 10, 16, 6, 4, 4, 7, 4, 7, 11, 16, 6, 4, 4, 7, 4,
    7, 10, 13, 6, 11, 11, 10, 4, 7, 11, 13, 6, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    7, 7, 7, 7, 7, 7, 4, 7, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    4, 4, 4, 4, 4, 4, 7, 4, 4, 4, 4, 4, 4, 4, 7, 4,
    5, 10, 10, 10, 10, 11, 7, 11, 5, 10, 10, 0, 10, 17, 7, 11,
    5, 10, 10, 11, 10, 11, 7, 11, 5, 4, 10, 11, 10, 0, 7, 11,
    5, 10, 10, 19, 10, 11, 7, 11, 5, 4, 10, 4, 10, 0, 7, 11,
    5, 10, 10, 4, 10, 11, 7, 11, 5, 6, 10, 4, 10, 0, 7, 11,
};
// ED's (0: no instruction there, an 8-cycle NOP)
static uint8_t CC_ED(int op) {
    if (op >= 0x40 && op < 0x80) {
        switch (op & 7) {
        case 0: case 1: return 12;                          // IN r,(C) / OUT (C),r
        case 2: return 15;                                  // SBC/ADC HL,rr
        case 3: return 20;                                  // LD (nn),rr / LD rr,(nn)
        case 4: return 8;                                   // NEG
        case 5: return 14;                                  // RETN/RETI
        case 6: return 8;                                   // IM
        default: return op == 0x67 || op == 0x6F ? 18 : 9;  // RRD RLD, LD I,A etc.
        }
    }
    if (op >= 0xA0 && op < 0xC0 && (op & 7) < 4) return 16; // the block ones, once
    return 8;
}

// ---- an instruction ---------------------------------------------------------------------------
// The prefix: xy is HL, IX or IY; px says which (0 none). They're the
// parameters of exec() and cb(), and the macros below pass them on (in the
// copy of exec() the loop has for no prefix, they're constants).
#define ALWAYS __attribute__((always_inline)) inline

static ALWAYS uint8_t get_r_(ngpz80_pair_t *xy, int r) {   // r != 6, with IXH/IXL under a prefix
    switch (r) {
    case 0: return B;
    case 1: return C;
    case 2: return D;
    case 3: return E;
    case 4: return xy->b.h;
    case 5: return xy->b.l;
    default: return A;
    }
}
static ALWAYS void set_r_(ngpz80_pair_t *xy, int r, uint8_t v) {
    switch (r) {
    case 0: B = v; break;
    case 1: C = v; break;
    case 2: D = v; break;
    case 3: E = v; break;
    case 4: xy->b.h = v; break;
    case 5: xy->b.l = v; break;
    default: A = v; break;
    }
}
static ALWAYS uint8_t get_real(int r) {     // H and L themselves (beside (IX+d))
    return get_r_(&Z.hl, r);
}
static ALWAYS void set_real(int r, uint8_t v) { set_r_(&Z.hl, r, v); }
// (HL), or (IX+d) with d fetched
static ALWAYS uint16_t ea_(int px, ngpz80_pair_t *xy) {
    if (!px) return HL;
    const uint16_t a = (uint16_t)(xy->w + (int8_t)fetch());
    WZ = a;
    return a;
}
static ALWAYS uint16_t *rp_(ngpz80_pair_t *xy, int p) {   // BC DE HL SP (HL: xy)
    switch (p) {
    case 0: return &BC;
    case 1: return &DE;
    case 2: return &xy->w;
    default: return &SP;
    }
}
static ALWAYS uint16_t *rp2_(ngpz80_pair_t *xy, int p) {  // BC DE HL AF
    switch (p) {
    case 0: return &BC;
    case 1: return &DE;
    case 2: return &xy->w;
    default: return &Z.af.w;
    }
}

#define get_r(r) get_r_(xy, r)
#define set_r(r, v) set_r_(xy, r, v)
#define ea() ea_(px, xy)
#define rp(p) rp_(xy, p)
#define rp2(p) rp2_(xy, p)

static int cb(int px, ngpz80_pair_t *xy);
static int ed(void);

// one instruction from the main table, its prefix (if any) and opcode
// fetched
static ALWAYS int exec_body(uint8_t op, const int px, ngpz80_pair_t *const xy) {
    int cyc = CC[op];
    const int y = op >> 3 & 7, zz = op & 7, p = y >> 1;
    switch (op >> 6) {
    case 1:                                 // LD r,r' and HALT
        if (op == 0x76) {
            Z.halt = 1;                     // (PC past it, as MAME's)
            z_attn = 1;
        } else if (zz == 6) {
            set_real(y, rd(ea()));
            if (px) cyc += 8;
        } else if (y == 6) {
            wr(ea(), get_real(zz));
            if (px) cyc += 8;
        } else {
            set_r(y, get_r(zz));
        }
        return cyc + (px ? 4 : 0);
    case 2:                                 // ALU A,r
        if (zz == 6) {
            alu(y, rd(ea()));
            if (px) cyc += 8;
        } else {
            alu(y, get_r(zz));
        }
        return cyc + (px ? 4 : 0);
    }
    switch (op) {
    case 0x00: break;                                               // NOP
    case 0x01: case 0x11: case 0x21: case 0x31: *rp(p) = fetch16(); break;   // LD rr,nn
    case 0x02: wr(BC, A); Z.wz.b.l = (uint8_t)(BC + 1); Z.wz.b.h = A; break;
    case 0x12: wr(DE, A); Z.wz.b.l = (uint8_t)(DE + 1); Z.wz.b.h = A; break;
    case 0x0A: A = rd(BC); WZ = (uint16_t)(BC + 1); break;
    case 0x1A: A = rd(DE); WZ = (uint16_t)(DE + 1); break;
    case 0x22: { uint16_t a = fetch16(); wr16(a, xy->w); WZ = (uint16_t)(a + 1); break; }
    case 0x2A: { uint16_t a = fetch16(); xy->w = rd16(a); WZ = (uint16_t)(a + 1); break; }
    case 0x32: { uint16_t a = fetch16(); wr(a, A); Z.wz.b.l = (uint8_t)(a + 1); Z.wz.b.h = A; break; }
    case 0x3A: { uint16_t a = fetch16(); A = rd(a); WZ = (uint16_t)(a + 1); break; }
    case 0x03: case 0x13: case 0x23: case 0x33: (*rp(p))++; break;    // INC rr
    case 0x0B: case 0x1B: case 0x2B: case 0x3B: (*rp(p))--; break;    // DEC rr
    case 0x09: case 0x19: case 0x29: case 0x39: xy->w = add16(xy->w, *rp(p)); break;   // ADD HL,rr
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x3C: set_r(y, inc8(get_r(y))); break;
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x3D: set_r(y, dec8(get_r(y))); break;
    case 0x34: { uint16_t a = ea(); wr(a, inc8(rd(a))); if (px) cyc += 8; break; }
    case 0x35: { uint16_t a = ea(); wr(a, dec8(rd(a))); if (px) cyc += 8; break; }
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x3E: set_r(y, fetch()); break;
    case 0x36: { uint16_t a = ea(); wr(a, fetch()); if (px) cyc += 5; break; }
    case 0x07: A = (uint8_t)(A << 1 | A >> 7); F = (F & (SF | ZF | PF)) | (A & (YF | XF | CF)); break;   // RLCA
    case 0x0F: F = (F & (SF | ZF | PF)) | (A & CF); A = (uint8_t)(A >> 1 | A << 7); F |= A & (YF | XF); break;   // RRCA
    case 0x17: { uint8_t r = (uint8_t)(A << 1 | (F & CF)); F = (F & (SF | ZF | PF)) | (A >> 7) | (r & (YF | XF)); A = r; break; }   // RLA
    case 0x1F: { uint8_t r = (uint8_t)(A >> 1 | (F & CF) << 7); F = (F & (SF | ZF | PF)) | (A & CF) | (r & (YF | XF)); A = r; break; }   // RRA
    case 0x08: { uint16_t t = Z.af.w; Z.af.w = Z.af2.w; Z.af2.w = t; break; }   // EX AF,AF'
    case 0x10: { int8_t d = (int8_t)fetch(); if (--B) { PC = (uint16_t)(PC + d); WZ = PC; cyc += 5; } break; }   // DJNZ
    case 0x18: { int8_t d = (int8_t)fetch(); const uint16_t from = PC; PC = (uint16_t)(PC + d); WZ = PC; BACK(from); break; }   // JR
    case 0x20: case 0x28: case 0x30: case 0x38: {                    // JR cc
        int8_t d = (int8_t)fetch();
        if (cond(y - 4)) { const uint16_t from = PC; PC = (uint16_t)(PC + d); WZ = PC; cyc += 5; BACK(from); }
        break;
    }
    case 0x27: {                                                    // DAA
        uint8_t a = A;
        if (F & NF) {
            if ((F & HF) || (A & 15) > 9) a -= 6;
            if ((F & CF) || A > 0x99) a -= 0x60;
        } else {
            if ((F & HF) || (A & 15) > 9) a += 6;
            if ((F & CF) || A > 0x99) a += 0x60;
        }
        F = (uint8_t)((F & (CF | NF)) | (A > 0x99) | ((A ^ a) & HF) | SZP[a]);
        A = a;
        break;
    }
    case 0x2F: A ^= 0xFF; F = (F & (SF | ZF | PF | CF)) | HF | NF | (A & (YF | XF)); break;   // CPL
    case 0x37: F = (F & (SF | ZF | PF)) | CF | (A & (YF | XF)); break;   // SCF
    case 0x3F: F = (uint8_t)(((F & (SF | ZF | PF | CF)) | ((F & CF) << 4) | (A & (YF | XF))) ^ CF); break;   // CCF
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8:   // RET cc
        if (cond(y)) { PC = pop(); WZ = PC; cyc += 6; }
        break;
    case 0xC1: case 0xD1: case 0xE1: case 0xF1: *rp2(p) = pop(); break;
    case 0xC5: case 0xD5: case 0xE5: case 0xF5: push(*rp2(p)); break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA: {   // JP cc
        uint16_t a = fetch16();
        WZ = a;
        if (cond(y)) { const uint16_t from = PC; PC = a; BACK(from); }
        break;
    }
    case 0xC3: { const uint16_t a = fetch16(), from = PC; PC = a; WZ = PC; BACK(from); break; }
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC: {   // CALL cc
        uint16_t a = fetch16();
        WZ = a;
        if (cond(y)) { push(PC); PC = a; cyc += 7; }
        break;
    }
    case 0xCD: { uint16_t a = fetch16(); push(PC); PC = a; WZ = a; break; }
    case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE: alu(y, fetch()); break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:   // RST
        push(PC);
        PC = (uint16_t)(op & 0x38);
        WZ = PC;
        break;
    case 0xC9: PC = pop(); WZ = PC; break;
    case 0xCB: return cb(px, xy) + (px ? 4 : 0);
    case 0xD3: { uint8_t n = fetch(); Z.wz.b.l = (uint8_t)(n + 1); Z.wz.b.h = A; break; }   // OUT (n),A: nothing there
    case 0xDB: { uint8_t n = fetch(); WZ = (uint16_t)((A << 8 | n) + 1); A = 0; break; }   // IN A,(n): (InZ80) 0
    case 0xD9: {                                                    // EXX
        uint16_t t;
        t = BC; BC = Z.bc2.w; Z.bc2.w = t;
        t = DE; DE = Z.de2.w; Z.de2.w = t;
        t = HL; HL = Z.hl2.w; Z.hl2.w = t;
        break;
    }
    case 0xE3: {                                                    // EX (SP),HL
        uint16_t t = rd16(SP);
        wr((uint16_t)(SP + 1), xy->b.h);    // (high byte first)
        wr(SP, xy->b.l);
        xy->w = t;
        WZ = t;
        break;
    }
    case 0xE9: PC = xy->w; break;                                   // JP (HL)
    case 0xEB: { uint16_t t = DE; DE = HL; HL = t; break; }         // EX DE,HL (never IX)
    case 0xED: return ed();
    case 0xF3: Z.iff1 = Z.iff2 = 0; break;                          // DI
    case 0xFB: Z.iff1 = Z.iff2 = 1; Z.ei = 1; z_attn = 1; break;    // EI
    case 0xF9: SP = xy->w; break;                                   // LD SP,HL
    case 0xDD: case 0xFD: break;                                    // (a second prefix: prefixed() takes it)
    default: break;
    }
    return cyc + (px ? 4 : 0);
}

// CB: under a prefix, DD CB d op: the operand is (IX+d), and a register
// in the op gets the result too (undocumented)
static int cb(const int px, ngpz80_pair_t *const xy) {
    uint16_t a = 0;
    if (px) a = ea();
    const uint8_t op = fetch();
    const int y = op >> 3 & 7, zz = op & 7;
    if (!px) Z.r++;
    const bool mem = px || zz == 6;
    if (mem && !px) a = HL;
    uint8_t v = mem ? rd(a) : get_real(zz);
    uint8_t r;
    switch (op >> 6) {
    case 0: r = rot(y, v); break;
    case 1:
        bit(y, v, px ? (uint8_t)(a >> 8) : mem ? Z.wz.b.h : v);
        return px ? 16 : mem ? 12 : 8;
    case 2: r = (uint8_t)(v & ~(1 << y)); break;
    default: r = (uint8_t)(v | 1 << y); break;
    }
    if (mem) {
        wr(a, r);
        if (px && zz != 6) set_real(zz, r);
        return px ? 19 : 15;
    }
    set_real(zz, r);
    return 8;
}

// INI .. OTDR's flags (and, repeating, the ones an interrupted one leaves)
static void block_io(uint8_t v, unsigned t, bool rep, int *cyc) {
    F = (uint8_t)(SZ[B] | (v & 0x80 ? NF : 0) | (t > 0xFF ? HF | CF : 0) | (SZP[(t & 7) ^ B] & PF));
    if (rep && B) {
        PC -= 2;
        *cyc += 5;
        F = (F & ~(YF | XF)) | ((PC >> 8) & (YF | XF));
        uint8_t pv;
        if (F & CF) {
            F &= ~HF;
            if (v & 0x80) {
                pv = (uint8_t)((B - 1) & 7);
                if ((B & 15) == 0) F |= HF;
            } else {
                pv = (uint8_t)((B + 1) & 7);
                if ((B & 15) == 15) F |= HF;
            }
        } else {
            pv = B & 7;
        }
        F ^= (SZP[pv] & PF) ^ PF;           // (MAME's: P is set when it and pv's parity agree)
    }
}

static int ed(void) {
    ngpz80_pair_t *const xy = &Z.hl;        // (DD ED: ED's alone)
    const uint8_t op = fetch();
    Z.r++;
    const int y = op >> 3 & 7, p = y >> 1;
    int cyc = CC_ED(op);
    if (op >= 0x40 && op < 0x80) {
        switch (op & 7) {
        case 0: {                                                   // IN r,(C): 0
            const uint8_t v = 0;
            if (y != 6) set_real(y, v);
            WZ = (uint16_t)(BC + 1);
            F = (F & CF) | SZP[v];
            break;
        }
        case 1: WZ = (uint16_t)(BC + 1); break;                     // OUT (C),r
        case 2: {
            uint16_t v = p == 2 ? HL : *rp(p);
            if (op & 8) adc16(v);
            else sbc16(v);
            break;
        }
        case 3: {
            uint16_t a = fetch16();
            uint16_t *r = p == 2 ? &HL : rp(p);
            if (op & 8) *r = rd16(a);
            else wr16(a, *r);
            WZ = (uint16_t)(a + 1);
            break;
        }
        case 4: { uint8_t v = A; A = 0; sub8(v); break; }           // NEG
        case 5: Z.iff1 = Z.iff2; PC = pop(); WZ = PC; z_attn = 1; break;   // RETN, RETI
        case 6: Z.im = (uint8_t)(y & 3) == 0 ? 0 : (y & 3) == 1 ? 0 : (y & 3) == 2 ? 1 : 2; break;
        default:
            switch (op) {
            case 0x47: Z.i = A; break;
            case 0x4F: Z.r = A; Z.r7 = A & 0x80; break;
            case 0x57: A = Z.i; F = (F & CF) | SZ[A] | (Z.iff2 ? PF : 0); break;
            case 0x5F: A = (uint8_t)((Z.r & 0x7F) | Z.r7); F = (F & CF) | SZ[A] | (Z.iff2 ? PF : 0); break;
            case 0x67: {                                            // RRD
                uint8_t m = rd(HL);
                WZ = (uint16_t)(HL + 1);
                wr(HL, (uint8_t)(A << 4 | m >> 4));
                A = (uint8_t)((A & 0xF0) | (m & 15));
                F = (F & CF) | SZP[A];
                break;
            }
            case 0x6F: {                                            // RLD
                uint8_t m = rd(HL);
                WZ = (uint16_t)(HL + 1);
                wr(HL, (uint8_t)(m << 4 | (A & 15)));
                A = (uint8_t)((A & 0xF0) | m >> 4);
                F = (F & CF) | SZP[A];
                break;
            }
            default: break;                                         // ED 77, 7F: NOP
            }
        }
        return cyc;
    }
    if (op >= 0xA0 && op < 0xC0 && (op & 7) < 4) {
        const bool dec = op & 8, rep = op & 0x10;
        switch (op & 3) {
        case 0: {                                                   // LDI LDD LDIR LDDR
            const uint8_t v = rd(HL);
            wr(DE, v);
            HL = dec ? HL - 1 : HL + 1;
            DE = dec ? DE - 1 : DE + 1;
            BC--;
            const uint8_t n = (uint8_t)(v + A);
            F = (uint8_t)((F & (SF | ZF | CF)) | (n & XF) | ((n << 4) & YF) | (BC ? PF : 0));
            if (rep && BC) { PC -= 2; WZ = (uint16_t)(PC + 1); cyc += 5; F = (F & ~(YF | XF)) | ((PC >> 8) & (YF | XF)); }
            break;
        }
        case 1: {                                                   // CPI CPD CPIR CPDR
            const uint8_t v = rd(HL);
            uint8_t r = (uint8_t)(A - v);
            WZ = dec ? WZ - 1 : WZ + 1;
            HL = dec ? HL - 1 : HL + 1;
            BC--;
            F = (uint8_t)((F & CF) | (SZ[r] & ~(YF | XF)) | ((A ^ v ^ r) & HF) | NF);
            if (F & HF) r--;
            F |= (r & XF) | ((r << 4) & YF);
            if (BC) F |= PF;
            if (rep && BC && !(F & ZF)) { PC -= 2; WZ = (uint16_t)(PC + 1); cyc += 5; F = (F & ~(YF | XF)) | ((PC >> 8) & (YF | XF)); }
            break;
        }
        case 2: {                                                   // INI IND INIR INDR: 0s
            const uint8_t v = 0;
            WZ = dec ? BC - 1 : BC + 1;
            B--;
            wr(HL, v);
            HL = dec ? HL - 1 : HL + 1;
            block_io(v, (unsigned)((dec ? C - 1 : C + 1) & 0xFF) + v, rep, &cyc);
            break;
        }
        default: {                                                  // OUTI OUTD OTIR OTDR
            const uint8_t v = rd(HL);
            B--;
            WZ = dec ? BC - 1 : BC + 1;
            HL = dec ? HL - 1 : HL + 1;
            block_io(v, (unsigned)L + v, rep, &cyc);
            break;
        }
        }
        return cyc;
    }
    return cyc;                                                     // the rest: NOP
}

// The loop's own: a case for each opcode, exec_body() made with the opcode
// a constant, so that the registers and conditions in it are worked out
// as it's built, not each time it runs.
#define X(o) case o: return exec_body(o, 0, &Z.hl);
#define X8(o) X(o) X(o + 1) X(o + 2) X(o + 3) X(o + 4) X(o + 5) X(o + 6) X(o + 7)
#define X64(o) X8(o) X8(o + 8) X8(o + 16) X8(o + 24) X8(o + 32) X8(o + 40) X8(o + 48) X8(o + 56)
static ALWAYS int exec(uint8_t op) {
    switch (op) {
    X64(0x00) X64(0x40) X64(0x80) X64(0xC0)
    }
    return 4;
}
#undef X
#undef X8
#undef X64

// ---- interrupts and the loop ------------------------------------------------------------------
// (any prefix, and the test's one at a time: exec_body() for them all)
static __attribute__((noinline)) int exec_any(uint8_t op, int px, ngpz80_pair_t *xy) { return exec_body(op, px, xy); }

// a DD or FD prefix (and any after it: the last one counts), then the
// instruction
static int prefixed(uint8_t op) {
    int px, extra = 0;
    ngpz80_pair_t *xy;
    do {
        px = op == 0xDD ? 1 : 2;
        xy = op == 0xDD ? &Z.ix : &Z.iy;
        op = fetch();
        Z.r++;
        if (op == 0xDD || op == 0xFD) extra += 4;
    } while (op == 0xDD || op == 0xFD);
    if (op == 0xED) return ed() + extra + 4;  // DD ED: the ED one alone
    return exec_any(op, px, xy) + extra;
}

// an NMI or interrupt to take now: its cycles, or 0
static int take_int(void) {
    if (Z.nmi) {
        Z.nmi = 0;
        Z.halt = 0;
        Z.iff1 = 0;
        Z.r++;
        push(PC);
        PC = 0x66;
        WZ = PC;
        return 11;
    }
    if (Z.irq && Z.iff1 && !Z.ei) {
        Z.irq = 0;                          // (held until taken)
        Z.halt = 0;
        Z.iff1 = Z.iff2 = 0;
        Z.r++;
        int cyc;
        push(PC);
        if (Z.im == 2) {                    // the vector: 0xFF on the bus
            PC = rd16((uint16_t)(Z.i << 8 | 0xFF));
            cyc = 19;
        } else {                            // IM 0 with 0xFF (RST 38h), IM 1
            PC = 0x38;
            cyc = 13;
        }
        WZ = PC;
        return cyc;
    }
    return 0;
}

#ifdef NGPZ80_COUNT
uint32_t ngpz80_steps;                      // (the Mac harness's numbers)
#define COUNT() ngpz80_steps++
#else
#define COUNT() ((void)0)
#endif
int ngpz80_step(void) {
    COUNT();
    int cyc = take_int();
    if (!cyc) {
        Z.ei = 0;
        if (Z.halt) {                       // a NOP, again and again
            Z.r++;
            cyc = 4;
        } else {
            const uint8_t op = fetch();
            Z.r++;
#ifdef NGPZ80_FAST_STEP                     // (test/z80check: the loop's own exec())
            cyc = op == 0xDD || op == 0xFD ? prefixed(op) : exec(op);
#else
            cyc = op == 0xDD || op == 0xFD ? prefixed(op) : exec_any(op, 0, &Z.hl);
#endif
        }
    }
    Z.total += (uint64_t)cyc;
    return cyc;
}

HOT int ngpz80_run(int cycles) {
    int done = 0;
    idle_pc = 0xFFFF;                       // (the world may have changed since the last slice)
    z_idle = false;
    z_attn = 1;                             // (and the interrupt lines)
    while (done < cycles) {
        if (z_attn) {
            z_attn = 0;
            if (z_idle) {                   // waiting: the rest of the slice passes
                const int rest = cycles - done;
                Z.r = (uint8_t)(Z.r + rest / 4);
                ngpz80_idle += (uint32_t)rest;
                done = cycles;
                break;
            }
            const int c = take_int();
            if (c) {
                COUNT();
                done += c;
                continue;
            }
            if (Z.ei) {                     // the instruction after EI runs first
                Z.ei = 0;
                z_attn = 1;
                if (Z.halt) {
                    COUNT();
                    Z.r++;
                    done += 4;
                    continue;
                }
            } else if (Z.halt) {            // halted, nothing to wake it: the time passes
                const int rest = cycles - done;
                Z.r = (uint8_t)(Z.r + rest / 4);
                done = cycles;
                break;
            }
        }
        COUNT();
        const uint8_t op = fetch();
        Z.r++;
        if (op == 0xDD || op == 0xFD) done += prefixed(op);
        else done += exec(op);
    }
    Z.total += (uint64_t)done;
    return done;
}

void ngpz80_reset(uint8_t *mem) {
    for (int i = 0; i < 256; i++) {
        uint8_t s = (uint8_t)((i & SF) | (i & (YF | XF)) | (i ? 0 : ZF));
        int par = i;
        par ^= par >> 4;
        par ^= par >> 2;
        par ^= par >> 1;
        SZ[i] = s;
        SZP[i] = (uint8_t)(s | ((par & 1) ? 0 : PF));
        SZHV_INC[i] = (uint8_t)(s | (i == 0x80 ? VF : 0) | ((i & 15) == 0 ? HF : 0));
        SZHV_DEC[i] = (uint8_t)(s | NF | (i == 0x7F ? VF : 0) | ((i & 15) == 15 ? HF : 0));
    }
    memset(&Z, 0, sizeof Z);
    Z.mem = mem;
    Z.af.w = 0xFFFF;                        // (as MAME's reset leaves them)
    SP = 0xFFFF;
    Z.ix.w = Z.iy.w = 0xFFFF;
}
