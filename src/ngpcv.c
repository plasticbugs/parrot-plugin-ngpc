// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// ngpcv.c -- see ngpcv.h. What a line shows is NeoPop's (gfx_scanline_
// colour.c and gfx_scanline_mono.c, by neopop_uk): the window's colour
// outside the window, the background colour inside it, scroll plane 2
// behind scroll plane 1 (or the other way round), and the 64 sprites at
// three depths, an earlier sprite over a later one at the same depth.
#include "ngpcv.h"

#include <math.h>
#include <string.h>

#include "neopop.h"
#include "gfx.h"
#include "mem.h"

uint32_t ngpcv_lines_drawn;

// ---- colours --------------------------------------------------------------------------

// TMS9918 colours as the kit's encoder (nescv.c) has them
static const uint8_t TMS[16][3] = {
    {0, 0, 0},       {0, 0, 0},       {33, 200, 66},   {94, 220, 120},
    {84, 85, 237},   {125, 118, 252}, {212, 82, 77},   {66, 235, 245},
    {252, 85, 84},   {255, 121, 120}, {212, 193, 84},  {230, 206, 128},
    {33, 176, 59},   {201, 91, 186},  {204, 204, 204}, {255, 255, 255},
};

static uint8_t lut[4096];       // 0x0BGR -> 1-15

static float lin(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }

// OKLab (Björn Ottosson's), from linear sRGB
static void oklab(float r, float g, float b, float *o) {
    float l = cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    float m = cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    float s = cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    o[0] = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    o[1] = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    o[2] = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

// Settings for one game, known by its cartridge header: the software ID
// (0x20-0x21), its sub-code (0x22) and the title (0x24-0x2F).
typedef struct {
    uint16_t id;
    uint8_t sub;
    char title[13];
    uint16_t from;              // this colour (0x0BGR)
    uint8_t to;                 // becomes this one (1-15)
    bool shift;                 // ngpcv_shift()
} game_t;
static const game_t GAMES[] = {
    // Bust-A-Move Pocket (USA): the pale blue behind the balls in light blue,
    // not grey. Its wide rounds (1, 10, 20 ...) are 4 pixels off the cells.
    {0x0031, 0x01, "PUZZLE-B-USA", 0xFDC, 5, true},
};
static const game_t *game;      // the one running, or NULL

static const game_t *find_game(const uint8_t *h) {
    for (unsigned i = 0; i < sizeof GAMES / sizeof GAMES[0]; i++) {
        const game_t *g = &GAMES[i];
        if ((h[0x20] | h[0x21] << 8) == g->id && h[0x22] == g->sub && !memcmp(h + 0x24, g->title, 12)) return g;
    }
    return NULL;
}

// Each colour to the TMS9918 colour nearest in OKLab, except that one with
// little colour in it goes to black, grey or white: the nearest to a
// middle grey is the light blue, and a grey that turns blue looks wrong.
void ngpcv_init(nescv_t *e, const uint8_t *header) {
    float tab[16][3];
    for (int c = 1; c < 16; c++) oklab(lin(TMS[c][0] / 255.0f), lin(TMS[c][1] / 255.0f), lin(TMS[c][2] / 255.0f), tab[c]);
    for (int i = 0; i < 4096; i++) {
        float o[3];
        oklab(lin((i & 15) / 15.0f), lin((i >> 4 & 15) / 15.0f), lin((i >> 8 & 15) / 15.0f), o);
        const float chroma = sqrtf(o[1] * o[1] + o[2] * o[2]);
        uint8_t best = 1;
        float bd = 1e9f;
        for (int c = 1; c < 16; c++) {
            if (chroma < 0.04f && c != 1 && c != 14 && c != 15) continue;
            const float d0 = o[0] - tab[c][0], d1 = o[1] - tab[c][1], d2 = o[2] - tab[c][2];
            const float d = d0 * d0 + d1 * d1 + d2 * d2;
            if (d < bd) { bd = d; best = (uint8_t)c; }
        }
        lut[i] = best;
    }
    game = find_game(header);
    if (game) {
        lut[game->from] = game->to;
        // What's in front keeps its colour, and gives up its outline if it
        // must. Dark blue is nearer: a blue ball keeps its outline where the
        // corners round it are all that's left of the background.
        for (int c = 2; c < 16; c++)
            if (c != game->to && c != 11 && c != 12) nescv_distance(e, game->to, c, c == 4 ? 100000 : 190000);
    }
    gfx_pal_dirty = TRUE;
}

int ngpcv_shift(void) {
    return game && game->shift && (scroll1x & 7) == 4 && (scroll2x & 7) == 4 ? 4 : 0;
}

uint8_t ngpcv_colour(uint16_t bgr) { return lut[bgr & 0xFFF]; }

// The palettes as TMS9918 colours: [0, 64) the sprites', [64, 128) scroll
// 1's, [128, 192) scroll 2's (palette p's colour i at p * 4 + i), then the
// 8 background colours and the 8 window colours. Made again when the game
// writes a palette (mem.c's gfx_pal_dirty) or the mode changes.
static uint8_t pal[208];
enum { P_SPR = 0, P_S1 = 64, P_S2 = 128, P_BG = 192, P_WIN = 200 };
static int pal_mode = -1;       // colour << 1 | negative, as made

static inline uint16_t word(uint32_t a) { return (uint16_t)(ram[a] | ram[a + 1] << 8); }

// a mono shade (0 white .. 7 black) as NeoPop draws it: grey, or its negative
static uint8_t mono(int shade, bool neg) {
    const int r = (shade & 7) << 1;
    uint16_t c = (uint16_t)(r | r << 4 | r << 8);
    if (!neg) c = (uint16_t)~c;
    const int level = c & 15;                   // 1 (shade 7) .. 15 (shade 0)
    return level >= 12 ? 15 : level >= 6 ? 14 : 1;
}

static void palettes(bool colour, bool neg) {
    if (colour) {
        for (int i = 0; i < 192; i++) {
            uint16_t c = word(0x8200 + 2 * i);
            if (neg) c = (uint16_t)~c;
            pal[i] = lut[c & 0xFFF];
        }
        for (int i = 0; i < 8; i++) {
            uint16_t b = word(0x83E0 + 2 * i), w = word(0x83F0 + 2 * i);
            if (neg) { b = (uint16_t)~b; w = (uint16_t)~w; }
            pal[P_BG + i] = lut[b & 0xFFF];
            pal[P_WIN + i] = lut[w & 0xFFF];
        }
    } else {
        // two palettes of four for each: sprites 0x8100, scroll 1 0x8108, scroll 2 0x8110
        for (int p = 0; p < 2; p++)
            for (int i = 0; i < 4; i++) {
                pal[P_SPR + p * 4 + i] = mono(ram[0x8100 + p * 4 + i], neg);
                pal[P_S1 + p * 4 + i] = mono(ram[0x8108 + p * 4 + i], neg);
                pal[P_S2 + p * 4 + i] = mono(ram[0x8110 + p * 4 + i], neg);
            }
        for (int i = 0; i < 8; i++) {
            pal[P_BG + i] = mono(i, neg);           // (bgc below)
            pal[P_WIN + i] = mono(i, neg);
        }
    }
}

// ---- a line ---------------------------------------------------------------------------
// Painted back to front, which comes to what NeoPop's depth buffer did: the
// background, the sprites behind both planes, the back plane, the sprites
// between, the front plane, the sprites in front; at each depth the
// sprites from the last to the first, so that an earlier one is on top.

// 8 pixels of a tile's row d (2 bits each, pixel 0 in bits 15-14) at o,
// through p, colour 0 clear. (Pixel by pixel: masks for four at a time
// from tables took longer on the M33.)
static inline void row8(uint8_t *o, uint16_t d, bool mirror, const uint8_t *p) {
    if (mirror) {
        for (int k = 0; k < 8; k++) {
            const int i = d >> (2 * k) & 3;
            if (i) o[k] = p[i];
        }
    } else {
        for (int k = 0; k < 8; k++) {
            const int i = d >> (14 - 2 * k) & 3;
            if (i) o[k] = p[i];
        }
    }
}

// a scroll plane (map at 0x9000 or 0x9800)
static void plane(uint8_t *out, uint32_t map, int sx, int sy, uint8_t line, const uint8_t *pals, bool colour) {
    const uint8_t y = (uint8_t)(line + sy);
    const int row = y & 7, fine = sx & 7, tx = (sx >> 3) & 31;
    const uint32_t m = map + (uint32_t)(y >> 3) * 64;
    uint8_t *o = out - fine;
    for (int i = 0; i < 21; i++, o += 8) {
        const uint16_t e = word(m + 2 * ((tx + i) & 31));
        const int r = e & 0x4000 ? 7 - row : row;
        const uint16_t d = word(0xA000 + (e & 0x1FF) * 16 + r * 2);
        if (!d) continue;
        const int p = colour ? (e >> 9 & 15) : (e >> 13 & 1);
        row8(o, d, e & 0x8000, pals + p * 4);
    }
}

// The sprites, worked out as NeoPop does (a chained one takes the last
// one's place plus its own): made at a picture's first line, and again
// when the game changes them in the middle of one (mem.c's gfx_spr_dirty).
// One list for each depth, last sprite first.
typedef struct {
    int16_t x, y;
    uint16_t e;
    const uint8_t *p;           // its palette in pal[]
} spr_t;
static spr_t spr[3][64];
static int nspr[3];
static int spr_made_with = -1;  // scrollsprx, scrollspry and the mode they were made with

static void sprites_make(bool colour) {
    int last_x = 0, last_y = 0, n = 0;
    static spr_t all[64];
    static uint8_t pri_of[64];
    for (int s = 0; s < 64; s++) {
        const uint32_t a = 0x8800 + 4 * s;
        const uint16_t e = word(a);
        int x = ram[a + 2], y = ram[a + 3];
        if (e & 0x0400) x = last_x + x;         // chained across
        if (e & 0x0200) y = last_y + y;         // and down
        last_x = x;
        last_y = y;
        const int pri = e >> 11 & 3;
        if (!pri) continue;
        x += scrollsprx;
        y += scrollspry;
        if (x > 248 && x < 256) x -= 256; else x &= 0xFF;
        if (y > 248 && y < 256) y -= 256; else y &= 0xFF;
        if (x >= NGPCV_W || y >= NGPCV_H) continue;     // (NeoPop's wrap past 255 lands off screen too)
        all[n].x = (int16_t)x;
        all[n].y = (int16_t)y;
        all[n].e = e;
        all[n].p = pal + P_SPR + (colour ? (ram[0x8C00 + s] & 15) : (e >> 13 & 1)) * 4;
        pri_of[n++] = (uint8_t)(pri - 1);
    }
    nspr[0] = nspr[1] = nspr[2] = 0;
    for (int k = n - 1; k >= 0; k--) spr[pri_of[k]][nspr[pri_of[k]]++] = all[k];
    spr_made_with = scrollsprx | scrollspry << 8 | colour << 16;
    gfx_spr_dirty = FALSE;
}

static void sprites(uint8_t *out, int depth, uint8_t line) {
    const spr_t *s = spr[depth];
    for (int k = nspr[depth]; k > 0; k--, s++) {
        const int dy = line - s->y;
        if ((unsigned)dy > 7) continue;
        const int r = s->e & 0x4000 ? 7 - dy : dy;
        const uint16_t d = word(0xA000 + (s->e & 0x1FF) * 16 + r * 2);
        if (d) row8(out + s->x, d, s->e & 0x8000, s->p);
    }
}

static inline void fill(uint8_t *o, uint8_t c, int n) {
    while (n > 0 && ((uintptr_t)o & 3)) { *o++ = c; n--; }
    const uint32_t w = c * 0x01010101u;
    for (; n >= 4; n -= 4, o += 4) *(uint32_t *)(void *)o = w;
    while (n-- > 0) *o++ = c;
}

void ngpcv_line(uint8_t line, uint8_t *out) {
    const bool colour = ram[0x6F95] == 0x10, neg = negative != 0;
    const int mode = colour << 1 | neg;
    if (gfx_pal_dirty || mode != pal_mode) {
        palettes(colour, neg);
        pal_mode = mode;
        gfx_pal_dirty = FALSE;
    }
    ngpcv_lines_drawn++;
    if (line == 0 || gfx_spr_dirty || spr_made_with != (scrollsprx | scrollspry << 8 | colour << 16)) sprites_make(colour);
    const uint8_t win = pal[P_WIN + (oowc & 7)];
    if (line < winy || line >= winy + winh) {
        fill(out, win, NGPCV_W);
        return;
    }
    uint8_t bg;
    if (colour) bg = pal[P_BG + (bgc & 7)];                         // (NeoPop: always on)
    else bg = (bgc & 0xC0) == 0x80 ? pal[P_BG + (bgc & 7)] : (neg ? 1 : 15);
    fill(out, bg, NGPCV_W);
    sprites(out, 0, line);
    if (planeSwap) {
        plane(out, 0x9000, scroll1x, scroll1y, line, pal + P_S1, colour);
        sprites(out, 1, line);
        plane(out, 0x9800, scroll2x, scroll2y, line, pal + P_S2, colour);
    } else {
        plane(out, 0x9800, scroll2x, scroll2y, line, pal + P_S2, colour);
        sprites(out, 1, line);
        plane(out, 0x9000, scroll1x, scroll1y, line, pal + P_S1, colour);
    }
    sprites(out, 2, line);
    // outside the window across: the window's colour
    int x0 = winx, x1 = winx + winw;
    if (x0 > NGPCV_W) x0 = NGPCV_W;
    if (x1 > NGPCV_W) x1 = NGPCV_W;
    if (x1 < x0) x1 = x0;
    fill(out, win, x0);
    fill(out + x1, win, NGPCV_W - x1);
}
