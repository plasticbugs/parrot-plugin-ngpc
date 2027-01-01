// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (c) 2026 Parrot Cart
//
// Neo Geo Pocket Color: Neo Geo Pocket Color and Neo Geo Pocket games on the
// ColecoVision, from the cart's menu (.ngc and .ngp).
//
// The emulator is NeoPop 0.71 (neopop_uk) as xrip's pico-neogeo-pocket has
// it, in vendor/neopop, with the kit's lib/z80 for the sound CPU
// (vendor/neopop/VENDORED.md has what changed). The game is read into the
// PSRAM. Each TV frame the console gets one list (the frame kernel): the
// sound chip's registers and as much of the newest picture as fits, the
// picture made by nescv (the NES plugin's tile cache) from the lines that
// ngpcv draws in the TMS9918's colours. One Pocket frame runs a TV frame
// when the emulator keeps up; when it doesn't, the game runs slower.
//
// Controls: the stick is the d-pad, the left fire A, the right fire B, # or
// * Option. A USB pad: d-pad or left stick, the bottom face button A, the
// right one B, Start (+) Option.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"

#include "cvdiag.h"
#include "cvframes.h"
#include "cvinput.h"
#include "cvpsram.h"
#include "cvsd.h"
#include "cvusb.h"
#include "font8.h"
#include "gbkernel.h"
#include "handoff.h"

#include "nescv.h"
#include "ngpcv.h"

#include "neopop.h"
#include "bios.h"
#include "flash.h"
#include "gfx.h"
#include "interrupt.h"
#include "mem.h"
#include "sound.h"
#include "Z80_interface.h"

#define VERSION "0.1.0"

enum { C_BLACK = 1, C_DBLUE = 4, C_LBLUE = 5, C_LRED = 9, C_LYELLOW = 11, C_GRAY = 14, C_WHITE = 15 };

// ---- the PSRAM ----------------------------------------------------------------------------
#define ROM_MAX   0x400000u     // 32 Mbit, the biggest cartridge
#define NGF_AT    0x480000u     // the .ngf, made and read here (flash.c)
#define NGF_MAX   0x21000u      // 128K of flash blocks and their headers
#define BIOS_AT   0x7F0000u     // the BIOS image (bios_install)

// ---- the console, a list a TV frame ---------------------------------------------------------
static nescv_t enc;
static uint8_t list[NESCV_LIST_MAX];
static size_t list_len;
static bool list_pending;
static uint32_t tv_seen;        // cvf_frames() when the last list was made
static uint32_t late;           // TV frames that ran a list again (none new in time)
static cvin_t in;
static uint8_t ident[256];      // nescv's colour table: the bands are TMS9918 colours already
static uint64_t pic_index;
static uint8_t psg[11];
static int npsg;

static void make_psg(void);
static void scr_offer(void);
static bool scr_waiting;
static uint8_t band[8][256];    // a band of the picture (the text screen's too)
static bool borders_set;        // the black around the Pocket's screen is in nescv

static bool watchdog_on;

static void feed(void) {
    if (watchdog_on) watchdog_update();
}

// Every pass, and from inside the emulator every 16 lines: the console's
// task, the USB port, and a new list once a TV frame has begun.
static void service(void) {
    cvf_task(time_us_32());
    cvusb_task();
    feed();
    if (list_pending && cvf_publish(list, list_len)) list_pending = false;
    if (list_pending) return;
    const uint32_t f = cvf_frames();
    if (f == tv_seen) return;
    if (tv_seen && f - tv_seen > 1) late += f - tv_seen - 1;
    tv_seen = f;
    uint8_t joy, fire, key;
    cvf_input(&joy, &fire, &key);
    cvin_frame(&in, joy, fire, key);
    cvin_update(&in);
    if (scr_waiting) scr_offer();
    make_psg();
    list_len = nescv_tv_frame(&enc, psg, npsg, list);
    list_pending = !cvf_publish(list, list_len);
}

// ---- the text screen: messages, loading ------------------------------------------------------
// 24 rows of 32 characters (the TV cuts 2 at each side), each its colour.
static char scr[24][33];
static uint8_t scr_colour[24];
static int bar = -1;            // loading: a bar this many percent full (-1: none)

static void scr_clear(void) {
    memset(scr, 0, sizeof scr);
    memset(scr_colour, C_WHITE, sizeof scr_colour);
}

static void __attribute__((format(printf, 3, 4))) scr_say(int row, uint8_t colour, const char *fmt, ...) {
    char s[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    int n = (int)strlen(s);
    if (n > 28) n = 28;
    memset(scr[row], 0, sizeof scr[row]);
    const int at = (32 - n) / 2;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        scr[row][at + i] = c;
    }
    scr_colour[row] = colour;
}

// the screen as a picture, when nescv takes one (else at the next TV frame)
static void scr_offer(void) {
    if (!nescv_wants_picture(&enc) || enc.has_latest) {
        scr_waiting = true;
        return;
    }
    uint8_t (*b)[256] = band;           // (the picture's band: no picture is being drawn)
    borders_set = false;
    for (int r = 0; r < 24; r++) {
        memset(b, C_BLACK, sizeof band);
        for (int col = 0; col < 32; col++) {
            int c = (unsigned char)scr[r][col];
            if (!c || c == ' ') continue;
            if (c < 32 || c > 95) c = '?';
            for (int y = 0; y < 8; y++) {
                const uint8_t g = font8[c - 32][y];
                for (int x = 0; x < 8; x++)
                    if (g >> (7 - x) & 1) b[y][col * 8 + x] = scr_colour[r];
            }
        }
        if (bar >= 0 && r == 16) {              // the loading bar (the font has no %)
            for (int y = 1; y < 7; y++) {
                memset(&b[y][76], C_GRAY, 104);
                memset(&b[y][77], C_BLACK, 102);
                if (y > 1 && y < 6 && bar) memset(&b[y][78], C_WHITE, (size_t)bar);
            }
        }
        nescv_band(&enc, r, &b[0][0], 256, ident);
    }
    nescv_band_done(&enc, ++pic_index, C_BLACK);
    scr_waiting = false;
}

static char game[33];           // the file's name, for the screens

static void message(const char *head, const char *l1, const char *l2) {
    scr_clear();
    scr_say(5, C_LBLUE, "NEO GEO POCKET");
    scr_say(6, C_LBLUE, "COLOR");
    if (game[0]) scr_say(10, C_WHITE, "%s", game);
    scr_say(13, C_LYELLOW, "%s", head);
    if (l1) scr_say(16, C_GRAY, "%s", l1);
    if (l2) scr_say(17, C_GRAY, "%s", l2);
    scr_say(22, C_DBLUE, "RESET: BACK TO THE MENU");
    scr_offer();
}

static void __attribute__((noreturn)) fail(const char *why, const char *more, const char *menu_note) {
    bar = -1;
    message("IT CAN'T RUN", why, more);
    if (menu_note) cvf_note(menu_note);
    for (;;) service();
}

static const char *fs_why(int r) {
    switch (r) {
    case FS_EIO:     return cvsd_card_in() ? "THE CARD DIDN'T ANSWER" : "NO CARD IN THE SLOT";
    case FS_ENOFS:   return "NO FAT OR EXFAT ON THE CARD";
    case FS_ENOFILE: return "THE FILE IS EMPTY OR GONE";
    case FS_ECHAIN:  return "ITS CLUSTERS ARE BROKEN";
    case FS_EFRAG:   return "IT'S IN TOO MANY PIECES";
    default:         return "THE CARD'S FILE SYSTEM IS ODD";
    }
}

// ---- the game's file --------------------------------------------------------------------------
static fs_t fs;                 // (static: big)
static fs_file_t rom_file;
static char rom_dir[sizeof CVL_BLOCK->path];   // its folder ("" the top)
static uint32_t sec[128];

// the file into the PSRAM, a sector at a time, serving the console between
static void read_rom(void) {
    const uint32_t n = (uint32_t)rom_file.size;
    int shown = -1;
    for (uint32_t at = 0; at < n; at += 512) {
        const uint32_t lba = fs_lba(&fs, at / 512);
        if (!lba || !cvsd_read(lba, (uint8_t *)sec)) fail("A CARD READ FAILED", NULL, "NGPC: a card read failed");
        volatile uint32_t *d = CVPSRAM_UNCACHED + at / 4;
        for (int i = 0; i < 128; i++) d[i] = sec[i];
        const int pc = (int)((uint64_t)at * 100 / n);
        if (pc / 5 != shown / 5) {
            shown = pc;
            bar = pc;
            message("LOADING", NULL, NULL);
        }
        service();
    }
    // the rest of its last 64K bank and a little: 0, as NeoPop reads past the end
    volatile uint32_t *d = CVPSRAM_UNCACHED;
    const uint32_t end = ((n + 0xFFFF) & ~0xFFFFu) + 16;
    uint32_t w = n / 4;
    if (n & 3) {                                // the last word's bytes past the end
        const uint32_t keep = (1u << 8 * (n & 3)) - 1;
        d[w] &= keep;
        w++;
    }
    for (; w < end / 4; w++) d[w] = 0;
    xip_cache_invalidate_all();
    bar = -1;
}

// ---- saves: the game's flash, as NeoPop's .ngf next to the game ----------------------------
#define SAVE_QUIET_US 1000000   // written once the flash has been left alone this long
static uint16_t ngf_nm[FS_LNAME];
static int ngf_n;               // 0: no saves (no name)
static bool ngf_have;           // the .ngf was there and read
static uint32_t ngf_len;
static uint32_t ngf_hash[NGF_MAX / 512];
static bool save_owed;
static uint32_t save_change_t;
static uint32_t saves, save_fails;
static char save_msg[40] = "";

static uint32_t sec_hash(const uint8_t *p) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 512; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

// the .ngf's name, and the file into flash_file if it's there
static void saves_start(void) {
    flash_file = CVPSRAM_CACHED + NGF_AT;
    flash_file_max = NGF_MAX;
    static uint16_t nm[FS_LNAME];
    const int n = fs_name16(&fs, rom_dir, rom_file.first_clus, nm, FS_LNAME - 1);
    if (n <= 0) { snprintf(save_msg, sizeof save_msg, "no saves: odd name"); return; }
    int stem = n;
    for (int i = 0; i < n; i++) if (nm[i] == '.') stem = i;
    if (stem + 4 > FS_LNAME - 1) { snprintf(save_msg, sizeof save_msg, "no saves: long name"); return; }
    memcpy(ngf_nm, nm, (size_t)stem * 2);
    const char *ext = ".ngf";
    for (int i = 0; i < 4; i++) ngf_nm[stem + i] = (uint16_t)ext[i];
    ngf_n = stem + 4;
    fs_file_t f;
    bool made;
    const int r = fs_create(&fs, rom_dir, ngf_nm, ngf_n, 0, &f, &made);
    if (r == FS_ENOFILE) { snprintf(save_msg, sizeof save_msg, "no .ngf yet"); return; }
    if (r || fs_open(&fs, &f)) { snprintf(save_msg, sizeof save_msg, ".ngf won't open: not used"); ngf_n = 0; return; }
    const uint32_t len = (uint32_t)(f.size < NGF_MAX ? f.size : NGF_MAX);
    for (uint32_t k = 0; k * 512 < len; k++) {
        const uint32_t lba = fs_lba(&fs, k);
        if (!lba || !cvsd_read(lba, (uint8_t *)sec)) { snprintf(save_msg, sizeof save_msg, ".ngf didn't read: unused"); ngf_n = 0; return; }
        memcpy(flash_file + k * 512, sec, 512);
        ngf_hash[k] = sec_hash((const uint8_t *)sec);
        service();
    }
    ngf_have = true;
    ngf_len = len;
    snprintf(save_msg, sizeof save_msg, ".ngf read, %lu bytes", (unsigned long)len);
}

BOOL system_io_flash_read(_u8 *buffer, _u32 n) {
    if (!ngf_have || n > ngf_len) return FALSE;
    if (buffer != flash_file) memcpy(buffer, flash_file, n);
    return TRUE;
}

// flash_commit(): the .ngf made in flash_file, n bytes (NULL: too big)
BOOL system_io_flash_write(_u8 *buffer, _u32 n) {
    if (!ngf_n) return FALSE;
    if (!buffer) { save_fails++; snprintf(save_msg, sizeof save_msg, "save too big: %lu", (unsigned long)n); return FALSE; }
    const uint32_t size = (n + 0x3FFF) & ~0x3FFFu;  // in 16K steps
    fs_file_t f;
    bool made;
    int r = fs_create(&fs, rom_dir, ngf_nm, ngf_n, size, &f, &made);
    if (!r && !made && f.size < n) {             // too small for it now: made again, bigger
        r = fs_delete(&fs, rom_dir, ngf_nm, ngf_n);
        if (!r) r = fs_create(&fs, rom_dir, ngf_nm, ngf_n, size, &f, &made);
    }
    if (r || fs_open(&fs, &f)) { save_fails++; snprintf(save_msg, sizeof save_msg, ".ngf can't be made (%d)", r); return FALSE; }
    if (made) memset(ngf_hash, 0, sizeof ngf_hash);
    const uint32_t secs = (n + 511) / 512;
    for (uint32_t k = 0; k < secs; k++) {
        uint8_t *b = (uint8_t *)sec;
        const uint32_t take = n - k * 512 < 512 ? n - k * 512 : 512;
        memset(b, 0, 512);
        memcpy(b, buffer + k * 512, take);
        const uint32_t h = sec_hash(b);
        if (!made && h == ngf_hash[k]) continue;
        if (fs_write_sec(&fs, k, b)) { save_fails++; snprintf(save_msg, sizeof save_msg, "the .ngf didn't write"); return FALSE; }
        ngf_hash[k] = h;
        service();
    }
    saves++;
    snprintf(save_msg, sizeof save_msg, "saved, %lu bytes", (unsigned long)n);
    return TRUE;
}

// each Pocket frame: the save once the game has left its flash alone a while
static void saves_service(uint32_t now) {
    if (flash_dirty) {
        flash_dirty = FALSE;
        save_owed = true;
        save_change_t = now;
    }
    if (save_owed && now - save_change_t > SAVE_QUIET_US) {
        save_owed = false;
        flash_commit();
    }
}

static void going_back(void) {
    if (save_owed || flash_dirty) {
        save_owed = false;
        flash_commit();
    }
}

// ---- the rest of NeoPop's system side ------------------------------------------------------
void system_message(char *m, ...) { (void)m; }
char *system_get_string(STRINGS s) { (void)s; return ""; }
void system_sound_chipreset(void) { sound_init(44100); }
void system_sound_silence(void) {}
BOOL system_comms_read(_u8 *b) { (void)b; return FALSE; }
BOOL system_comms_poll(_u8 *b) { (void)b; return FALSE; }
void system_comms_write(_u8 d) { (void)d; }
BOOL system_io_rom_read(char *f, _u8 *b, _u32 n) { (void)f; (void)b; (void)n; return FALSE; }
BOOL system_io_state_read(char *f, _u8 *b, _u32 n) { (void)f; (void)b; (void)n; return FALSE; }
BOOL system_io_state_write(char *f, _u8 *b, _u32 n) { (void)f; (void)b; (void)n; return FALSE; }

static uint32_t dac_writes;
void system_dac_write(_u8 v) { (void)v; dac_writes++; }

// The clock: the cart has none, so 2026-01-01 00:00 (a Thursday) and the
// time since the start
static uint8_t bcd(int v) { return (uint8_t)((v / 10) << 4 | v % 10); }
void system_rtc(_u8 t[7]) {
    const uint32_t s = time_us_32() / 1000000u;
    const int day = (int)(s / 86400) % 28;
    t[0] = bcd(26);
    t[1] = bcd(1);
    t[2] = bcd(1 + day);
    t[3] = bcd((int)(s / 3600 % 24));
    t[4] = bcd((int)(s / 60 % 60));
    t[5] = bcd((int)(s % 60));
    t[6] = (uint8_t)((26 % 4) << 4 | (4 + day) % 7);
}

// the controls, as the Pocket's 0x6F82: up 1, down 2, left 4, right 8, A
// 0x10, B 0x20, Option 0x40
static uint8_t buttons(void) {
    const uint8_t h = in.held;
    uint8_t b = 0;
    if (h & CVIN_UP) b |= 0x01;
    if (h & CVIN_DOWN) b |= 0x02;
    if (h & CVIN_LEFT) b |= 0x04;
    if (h & CVIN_RIGHT) b |= 0x08;
    if (h & CVIN_FIRE_L) b |= 0x10;
    if (h & CVIN_FIRE_R) b |= 0x20;
    if (in.key == CVIN_HASH || in.key == CVIN_STAR) b |= 0x40;
    gamepad_t p;
    if (cvusb_pad(0, &p) && (p.buttons & GP_PLUS)) b |= 0x40;
    if ((b & 0x03) == 0x03) b &= (uint8_t)~0x03;   // (a pad can't press both ways)
    if ((b & 0x0C) == 0x0C) b &= (uint8_t)~0x0C;
    return b;
}

void system_VBL(void) { ram[0x6F82] = buttons(); }

// ---- the picture: bands of 8 lines into nescv -----------------------------------------------
// The Pocket's screen is cells 6-25 of rows 2-20; the black around it goes
// into nescv once (and again after a text screen), and each picture after
// that is only the Pocket's cells (nescv_band_cols).
static uint8_t black_row[256];
static bool drawing;
static uint32_t pictures;
// Behind (more frames due than this one): a frame with no picture costs
// about half as much, so up to MAX_SKIP frames in a row go without one,
// and the game keeps its speed where it can.
#define MAX_SKIP 2
static bool behind;
static uint8_t undrawn;         // frames since the last picture

// Moved 4 pixels right (ngpcv_shift), it takes 21 cells across, half of the
// first and the last black.
static int pic_x = NGPCV_X;

void system_draw_line(_u8 line) {
    uint8_t *const o = &band[line & 7][pic_x];
    ngpcv_line(line, o);
    if (pic_x & 7) {                            // (what hangs off its edges)
        memset(o - 4, C_BLACK, 4);
        memset(o + NGPCV_W, C_BLACK, 4);
    }
    if ((line & 7) == 7)
        nescv_band_cols(&enc, NGPCV_Y / 8 + (line >> 3), &band[0][0], 256, NULL, pic_x / 8, (pic_x + NGPCV_W + 7) / 8);
}

// the end of each line (line is the next one)
void system_line(_u8 line) {
    if (line == 0) {
        // a picture if nescv will take one, and the last one offered has gone in
        drawing = nescv_wants_picture(&enc) && !enc.has_latest && !(behind && undrawn < MAX_SKIP);
        undrawn = drawing ? 0 : (uint8_t)(undrawn < 255 ? undrawn + 1 : 255);
        gfx_draw_on = drawing;
        if (drawing) {
            nescv_band_start(&enc);
            const int x = NGPCV_X + ngpcv_shift();
            if (x != pic_x) {                   // (the cells it leaves go black)
                pic_x = x;
                borders_set = false;
            }
            if (!borders_set) {
                for (int r = 0; r < NESCV_ROWS; r++) nescv_band_cols(&enc, r, black_row, 0, ident, 0, NESCV_COLS);
                borders_set = true;
            }
        }
    } else if (line == SCREEN_HEIGHT && drawing) {
        nescv_band_done(&enc, ++pic_index, C_BLACK);
        drawing = false;
        gfx_draw_on = FALSE;
        pictures++;
    }
    if ((line & 15) == 0) service();
}

// ---- the sound: the T6W28 on the SN76489 -----------------------------------------------------
// NeoPop plays the tones from the chip at 0xA1 (the Z80's 0x4001) and the
// noise from the one at 0xA0 (0x4000). The Pocket's chip runs at 3.072
// MHz, the ColecoVision's at 3.579545: a tone's period goes up to match,
// and one too low for the SN76489 goes up an octave. Every list carries
// all ten bytes; the noise's control only when it changes (writing it
// restarts the noise).
static int sent_noise = -1;

static uint16_t cv_period(int r) {
    uint32_t p = ((uint32_t)(r ? r : 1) * 3579545u + 1536000u) / 3072000u;
    while (p > 1023) p = (p + 1) / 2;
    return (uint16_t)(p ? p : 1);
}

// Until the emulator's chips are set up (sound_live), every list carries
// silence: their registers are all 0 before that, and 0 is the loudest
// volume, which buzzed through the loading screen.
static bool sound_live;

static void make_psg(void) {
    if (!sound_live) {
        static const uint8_t quiet[4] = {0x9F, 0xBF, 0xDF, 0xFF};
        memcpy(psg, quiet, sizeof quiet);
        npsg = (int)sizeof quiet;
        return;
    }
    uint16_t per[3];
    uint8_t att[4];
    for (int k = 0; k < 3; k++) {
        per[k] = cv_period(toneChip.Register[2 * k] & 0x3FF);
        att[k] = (uint8_t)(toneChip.Register[2 * k + 1] & 15);
    }
    const int r6 = noiseChip.Register[6] & 7;
    att[3] = (uint8_t)(noiseChip.Register[7] & 15);
    int ctl = 0xE0 | r6;
    if ((r6 & 3) == 3 && att[3] != 15) {
        // the noise at its chip's tone 2's rate: the SN76489's tone 2 if
        // that's silent, else the fixed rate nearest (512, 1024 or 2048
        // clocks a shift: tone periods 16, 32, 64)
        const uint16_t p2 = cv_period(noiseChip.Register[4] & 0x3FF);
        if (att[2] == 15) {
            per[2] = p2;
        } else if (per[2] != p2) {
            const int rate = p2 < 23 ? 0 : p2 < 45 ? 1 : 2;
            ctl = 0xE0 | (r6 & 4) | rate;
        }
    }
    int n = 0;
    for (int k = 0; k < 3; k++) {
        psg[n++] = (uint8_t)(0x80 | k << 5 | (per[k] & 15));
        psg[n++] = (uint8_t)(per[k] >> 4 & 0x3F);
        psg[n++] = (uint8_t)(0x90 | k << 5 | att[k]);
    }
    if (ctl != sent_noise) {
        psg[n++] = (uint8_t)ctl;
        sent_noise = ctl;
    }
    psg[n++] = (uint8_t)(0xF0 | att[3]);
    npsg = n;
}

// ---- the numbers: the menu's note when RESET takes the console back --------------------------
// "NGPC 98% 24P 3L 19MS": the Pocket frames run as a share of the TV
// frames, the pictures shown a second (both over the last 4 seconds or
// so), the TV frames whose list came late (since the start), and the
// slowest Pocket frame in milliseconds (over the same 4 seconds).
static uint32_t emu_frames, w_tv0, w_emu0, w_pic0, slowest_us;
static char note[33];

#ifdef NGPC_BENCH
// The 150 and 200 MHz test builds: the whole session since the game
// started, "N200 100% 24P 0L 16.1/9.8MS": the Pocket frames run per TV
// frame, pictures a second, late TV frames, and the average ms of work for
// a Pocket frame with a picture / without one ("-" if there were none).
#ifndef CVCART_CLOCK_MHZ
#define CVCART_CLOCK_MHZ 150
#endif
static uint64_t b_draw_us, b_bare_us;
static uint32_t b_draw, b_bare, b_tv0, b_emu0, b_pic0;   // (set as the game starts)

static void b_ms(char *s, size_t n, uint64_t us, uint32_t frames) {
    if (!frames) { snprintf(s, n, "-"); return; }
    const unsigned d = (unsigned)((us + frames * 50u) / (frames * 100u));   // tenths of a ms
    snprintf(s, n, "%u.%u", d / 10 > 99 ? 99u : d / 10, d % 10);
}

static void update_note(void) {
    (void)w_tv0; (void)w_emu0; (void)w_pic0;
    const uint32_t tv = tv_seen - b_tv0, emu = emu_frames - b_emu0, pic = enc.stats.shown - b_pic0;
    if (!tv) return;
    const unsigned pct = (unsigned)(emu * 100u / tv), pps = (unsigned)(pic * 60u / tv);
    char d[8], u[8];
    b_ms(d, sizeof d, b_draw_us, b_draw);
    b_ms(u, sizeof u, b_bare_us, b_bare);
    char s[64];
    snprintf(s, sizeof s, "N%u %u%% %uP %uL %s/%sMS", (unsigned)CVCART_CLOCK_MHZ, pct > 999 ? 999 : pct,
             pps > 99 ? 99 : pps, late > 9999 ? 9999u : (unsigned)late, d, u);
    size_t n = strlen(s);                  // (the menu shows 32 characters)
    if (n > sizeof note - 1) n = sizeof note - 1;
    memcpy(note, s, n);
    note[n] = 0;
    if (save_fails) strncat(note, " SAVE!", sizeof note - strlen(note) - 1);
    else if (saves) strncat(note, " S", sizeof note - strlen(note) - 1);
    cvf_note(note);
}
#else
static void update_note(void) {
    const uint32_t tv = tv_seen - w_tv0, emu = emu_frames - w_emu0, pic = enc.stats.shown - w_pic0;
    if (tv < 240) return;
    const unsigned pct = (unsigned)(emu * 100u / tv), pps = (unsigned)(pic * 60u / tv);
    const unsigned ms = (unsigned)((slowest_us + 500) / 1000);
    snprintf(note, sizeof note, "NGPC %u%% %uP %uL %uMS", pct > 999 ? 999 : pct, pps > 99 ? 99 : pps,
             late > 9999 ? 9999u : (unsigned)late, ms > 999 ? 999 : ms);
    if (save_fails) strncat(note, " SAVE!", sizeof note - strlen(note) - 1);
    else if (saves) strncat(note, " S", sizeof note - strlen(note) - 1);
    cvf_note(note);
    w_tv0 = tv_seen;
    w_emu0 = emu_frames;
    w_pic0 = enc.stats.shown;
    slowest_us = 0;
}
#endif

// ---- the start, and the loop ----------------------------------------------------------------
int main(void) {
    static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
    cvf_start(&cfg);
    cvd_start();
    cvin_init(&in);
    cvf_note("NGPC " VERSION ": starting");
    for (int i = 0; i < 256; i++) ident[i] = (uint8_t)(i & 15 ? i & 15 : C_BLACK);
    memset(black_row, C_BLACK, sizeof black_row);
    memset(band, C_BLACK, sizeof band);
    nescv_init(&enc);
    message("STARTING", NULL, NULL);
    cvd_stage(1);

    const cvl_t *b = cvf_launch();
    if (!b || !b->path[0]) fail("PICK A GAME IN THE MENU", ".NGC OR .NGP", "NGPC: pick a game in the menu");
    const char *path = b->path, *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    snprintf(game, sizeof game, "%.28s", name);
    char *dot = strrchr(game, '.');
    if (dot) *dot = 0;
    if (slash) {
        const size_t d = (size_t)(slash - path);
        memcpy(rom_dir, path, d);
        rom_dir[d] = 0;
    }
    message("LOADING", NULL, NULL);
    if (!cvpsram_init()) fail("THE PSRAM DIDN'T ANSWER", NULL, "NGPC: no PSRAM");
    const int r = cvsd_open_launched(&fs, b, true, &rom_file);   // (the card's start: up to 1.5 s)
    service();
    if (r != FS_OK) fail("THE GAME WON'T OPEN", fs_why(r), "NGPC: the game won't open");
    if (rom_file.size < 0x100) fail("THAT FILE IS TOO SMALL", NULL, "NGPC: the file is too small");
    if (rom_file.size > ROM_MAX) fail("THAT FILE IS TOO BIG", "4 MB AT MOST", "NGPC: the file is too big");
    cvd_stage(2);
    read_rom();
    saves_start();
    cvd_stage(3);

    // the emulator
    ngpcv_init(&enc, CVPSRAM_CACHED);
    bios = CVPSRAM_CACHED + BIOS_AT;
    bios_install();
    rom.data = CVPSRAM_CACHED;
    rom.length = (uint32_t)rom_file.size;
    snprintf((char *)rom.filename, sizeof rom.filename, "%s", name);
    mem_map();
    system_colour = COLOURMODE_AUTO;
    language_english = TRUE;
    mute = FALSE;
    sound_init(44100);
    rom_loaded();
    reset();
    sound_live = true;
    cvf_on_exit(going_back);
    cvusb_start();
    cvd_stage(4);
    watchdog_enable(4000, true);
    watchdog_on = true;

    // A frame for each TV frame. One that took too long is made up for
    // by the next ones (back to back, with fewer pictures), up to 6 frames
    // behind; past that the game slows down.
    uint32_t emu_tv = tv_seen, last_note = 0;
#ifdef NGPC_BENCH
    b_tv0 = tv_seen;
    b_emu0 = emu_frames;
    b_pic0 = enc.stats.shown;
#endif
    for (;;) {
        service();
        if ((int32_t)(tv_seen - emu_tv) <= 0) continue;
        if (tv_seen - emu_tv > 6) emu_tv = tv_seen - 6;
        behind = tv_seen - emu_tv > 1;
        emu_tv++;
        const uint32_t t0 = time_us_32();
#ifdef NGPC_BENCH
        const uint32_t p0 = pictures;
#endif
        emulate_frame();
        const uint32_t t1 = time_us_32();
        if (t1 - t0 > slowest_us) slowest_us = t1 - t0;
        emu_frames++;
#ifdef NGPC_BENCH
        if (pictures != p0) { b_draw_us += t1 - t0; b_draw++; }
        else { b_bare_us += t1 - t0; b_bare++; }
#endif
        saves_service(t1);
        if (tv_seen - last_note >= 240) {
            last_note = tv_seen;
            update_note();
        }
    }
}
