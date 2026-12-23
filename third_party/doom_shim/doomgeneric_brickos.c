/* doomgeneric_brickos.c — Fullscreen BrickOS platform backend for doomgeneric
 * Features:
 * - Fullscreen bilinear-free fast scaling to hardware framebuffer (fw x fh)
 * - Real FPS counter toggled via F4
 * - 8-channel DMX SFX mixer routed to BrickOS sound_play_pcm() (SB16/HDA/AC97/ES1371)
 * - Re-entrant fullscreen pause/resume via F10
 */
#include "doomkeys.h"
#include "doomgeneric.h"
#include "i_sound.h"
#include "w_wad.h"
#include "z_zone.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

/* BrickOS kernel symbols */
extern int fw, fh, fpitch, fbpp;
extern u8* fb;
extern volatile u32 ticks;
extern volatile int mouse_btn;
extern u8* doom_wad_data;
extern u32 doom_wad_size;
extern volatile int doom_fullscreen_active;
extern volatile int alt_held;
extern volatile int alt_tab_pending;

extern void serial_print(const char* s);
extern void doom_heap_reset(void);
extern int  doom_run_with_exit_guard(void (*fn)(void));
extern int  sound_is_available(void);
extern int  sound_is_muted(void);
extern void sound_play_pcm(const short* buf, int frames);

static int doom_initted = 0;
int doom_is_running(void) {
    return doom_initted;
}
void doom_quit_session(void) {
    doom_fullscreen_active = 0;
    doom_initted = 0;
}

/* Referenced by i_sound.c under FEATURE_SOUND */
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;

/* ---- Real FPS Counter (toggle with F4) ---- */
static volatile int doom_show_fps = 0;
static u32 fps_window_start = 0;
static u32 fps_frame_count  = 0;
static u32 fps_last_value   = 0;

/* Minimal 5x7 bitmap font for FPS overlay (0-9, F, P, S, :, space) */
static void draw_char_5x7(int x0, int y0, char c, u32 col, int scale) {
    static const u8 glyphs[][7] = {
        /* '0' */ {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
        /* '1' */ {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
        /* '2' */ {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
        /* '3' */ {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
        /* '4' */ {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
        /* '5' */ {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
        /* '6' */ {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
        /* '7' */ {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
        /* '8' */ {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
        /* '9' */ {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
        /* 'F' */ {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
        /* 'P' */ {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
        /* 'S' */ {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
        /* ':' */ {0x00,0x04,0x04,0x00,0x04,0x04,0x00},
        /* ' ' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    };
    int gi = 14;
    if (c >= '0' && c <= '9') gi = c - '0';
    else if (c == 'F') gi = 10;
    else if (c == 'P') gi = 11;
    else if (c == 'S') gi = 12;
    else if (c == ':') gi = 13;

    for (int row = 0; row < 7; row++) {
        u8 bits = glyphs[gi][row];
        for (int col_i = 0; col_i < 5; col_i++) {
            if (bits & (1u << (4 - col_i))) {
                for (int sy = 0; sy < scale; sy++) {
                    int py = y0 + row * scale + sy;
                    if (py < 0 || py >= fh) continue;
                    u32* dst = (u32*)(fb + py * fpitch);
                    for (int sx = 0; sx < scale; sx++) {
                        int px = x0 + col_i * scale + sx;
                        if (px >= 0 && px < fw) dst[px] = col;
                    }
                }
            }
        }
    }
}

static void draw_fps_overlay(void) {
    char buf[16];
    snprintf(buf, sizeof(buf), "FPS:%u", (unsigned int)fps_last_value);
    int len = (int)strlen(buf);
    int scale = (fw >= 1024) ? 3 : 2;
    int cw = 6 * scale;
    int ch = 7 * scale;
    int pad = 4 * scale;
    int bw = len * cw + pad * 2;
    int bh = ch + pad * 2;
    int bx = fw - bw - 12;
    int by = 10;
    if (bx < 0) bx = 0;

    for (int y = by; y < by + bh && y < fh; y++) {
        u32* dst = (u32*)(fb + y * fpitch);
        for (int x = bx; x < bx + bw && x < fw; x++) {
            dst[x] = 0x101010u;
        }
    }
    for (int i = 0; i < len; i++) {
        draw_char_5x7(bx + pad + i * cw, by + pad, buf[i], 0x33FF33u, scale);
    }
}

/* ---- Key Queue (filled from IRQ1 kbd_handler) ---- */
#define KQ_SIZE 64
static volatile u16 kq[KQ_SIZE];
static volatile u32 kq_head = 0;
static volatile u32 kq_tail = 0;
static volatile int e0_prefix = 0;

static unsigned char scancode_to_doom(u8 sc, int ext) {
    if (ext) {
        switch (sc) {
            case 0x48: return KEY_UPARROW;
            case 0x50: return KEY_DOWNARROW;
            case 0x4B: return KEY_LEFTARROW;
            case 0x4D: return KEY_RIGHTARROW;
            case 0x1D: return KEY_RCTRL;
            case 0x38: return KEY_RALT;
            case 0x1C: return KEY_ENTER;
            case 0x47: return KEY_HOME;
            case 0x4F: return KEY_END;
            case 0x49: return KEY_PGUP;
            case 0x51: return KEY_PGDN;
            case 0x52: return KEY_INS;
            case 0x53: return KEY_DEL;
            default:   return 0;
        }
    }
    switch (sc) {
        case 0x01: return KEY_ESCAPE;
        case 0x0E: return KEY_BACKSPACE;
        case 0x0F: return KEY_TAB;
        case 0x1C: return KEY_ENTER;
        case 0x1D: return KEY_FIRE;      /* Left Ctrl = Fire */
        case 0x2A:
        case 0x36: return KEY_RSHIFT;    /* Shift = Run */
        case 0x38: return KEY_RALT;      /* Alt = Strafe */
        case 0x39: return KEY_USE;       /* Space = Use/Open */
        case 0x48: return KEY_UPARROW;
        case 0x50: return KEY_DOWNARROW;
        case 0x4B: return KEY_LEFTARROW;
        case 0x4D: return KEY_RIGHTARROW;
        case 0x0C: return KEY_MINUS;
        case 0x0D: return KEY_EQUALS;
        case 0x3B: return KEY_F1;
        case 0x3C: return KEY_F2;
        case 0x3D: return KEY_F3;
        case 0x3E: return KEY_F4;
        case 0x3F: return KEY_F5;
        case 0x40: return KEY_F6;
        case 0x41: return KEY_F7;
        case 0x42: return KEY_F8;
        case 0x43: return KEY_F9;
        case 0x44: return KEY_F10;
        case 0x02: return '1'; case 0x03: return '2'; case 0x04: return '3';
        case 0x05: return '4'; case 0x06: return '5'; case 0x07: return '6';
        case 0x08: return '7'; case 0x09: return '8'; case 0x0A: return '9';
        case 0x0B: return '0';
        case 0x10: return 'q'; case 0x11: return 'w'; case 0x12: return 'e';
        case 0x13: return 'r'; case 0x14: return 't'; case 0x15: return 'y';
        case 0x16: return 'u'; case 0x17: return 'i'; case 0x18: return 'o';
        case 0x19: return 'p';
        case 0x1E: return 'a'; case 0x1F: return 's'; case 0x20: return 'd';
        case 0x21: return 'f'; case 0x22: return 'g'; case 0x23: return 'h';
        case 0x24: return 'j'; case 0x25: return 'k'; case 0x26: return 'l';
        case 0x2C: return 'z'; case 0x2D: return 'x'; case 0x2E: return 'c';
        case 0x2F: return 'v'; case 0x30: return 'b'; case 0x31: return 'n';
        case 0x32: return 'm';
        default:   return 0;
    }
}

static void kq_push(int pressed, unsigned char dkey) {
    if (!dkey) return;
    u32 nxt = (kq_head + 1) & (KQ_SIZE - 1);
    if (nxt != kq_tail) {
        kq[kq_head] = (u16)(((pressed ? 1 : 0) << 8) | dkey);
        kq_head = nxt;
    }
}

void doom_push_scancode(u8 sc) {
    if (sc == 0xE0) {
        e0_prefix = 1;
        return;
    }
    int ext = e0_prefix;
    e0_prefix = 0;

    int pressed = (sc & 0x80) ? 0 : 1;
    u8 code = sc & 0x7F;

    if (!ext && code == 0x38) {
        alt_held = pressed;
    }

    /* Alt+Tab = exit fullscreen DOOM into BrickOS Alt+Tab switcher */
    if (pressed && !ext && code == 0x0F && alt_held) {
        alt_tab_pending = 1;
        doom_fullscreen_active = 0;
        return;
    }

    /* F4 = toggle real FPS counter */
    if (pressed && !ext && code == 0x3E) {
        doom_show_fps = !doom_show_fps;
        return;
    }

    /* F10 = pause & exit back to BrickOS desktop */
    if (pressed && !ext && code == 0x44) {
        doom_fullscreen_active = 0;
        return;
    }

    unsigned char dkey = scancode_to_doom(code, ext);
    kq_push(pressed, dkey);
}

/* ---- Fullscreen Scaling Table ---- */
#define MAX_FB_W 1920
static int x_map[MAX_FB_W];
static int mapped_fw = 0;

void DG_Init(void) {
    int w = (fw > MAX_FB_W) ? MAX_FB_W : fw;
    for (int x = 0; x < w; x++) {
        x_map[x] = (x * DOOMGENERIC_RESX) / (w ? w : 1);
    }
    mapped_fw = w;
}

void DG_DrawFrame(void) {
    if (!fb || !DG_ScreenBuffer || fw <= 0 || fh <= 0) return;
    if (mapped_fw != fw) DG_Init();

    int w = (fw > MAX_FB_W) ? MAX_FB_W : fw;
    for (int y = 0; y < fh; y++) {
        int sy = (y * DOOMGENERIC_RESY) / fh;
        const u32* src = (const u32*)DG_ScreenBuffer + sy * DOOMGENERIC_RESX;
        u32* dst = (u32*)(fb + y * fpitch);
        for (int x = 0; x < w; x++) {
            dst[x] = src[x_map[x]];
        }
    }

    /* Measure real rendered FPS over 100-tick (1 second) windows */
    fps_frame_count++;
    if (fps_window_start == 0) fps_window_start = ticks;
    u32 elapsed = ticks - fps_window_start;
    if (elapsed >= 100u) {
        fps_last_value = (fps_frame_count * 100u) / elapsed;
        fps_frame_count = 0;
        fps_window_start = ticks;
    }
    if (doom_show_fps) {
        draw_fps_overlay();
    }
}

void DG_SleepMs(uint32_t ms) {
    if (ms < 10) return;
    u32 target = ticks + (ms / 10u);
    while ((int)(ticks - target) < 0 && doom_fullscreen_active) {
        __asm__ volatile("hlt");
    }
}

uint32_t DG_GetTicksMs(void) {
    return ticks * 10u;
}

int DG_GetKey(int* pressed, unsigned char* key) {
    if (kq_head == kq_tail) return 0;
    u16 item = kq[kq_tail];
    kq_tail = (kq_tail + 1) & (KQ_SIZE - 1);
    *pressed = (item >> 8) & 1;
    *key     = (unsigned char)(item & 0xFF);
    return 1;
}

void DG_SetWindowTitle(const char* title) {
    (void)title;
}

/* ================================================================
 * DOOM Sound & Music Modules -> BrickOS Sound Driver
 * ================================================================ */
#define DOOM_SFX_CHANNELS 8
#define DOOM_MIX_RATE     48000u
#define DOOM_MIX_FRAMES   2400u  /* 50 ms chunk @ 48 kHz (5 PIT ticks) */

typedef struct {
    int active;
    const u8* samples;
    u32 num_samples;
    u32 src_rate;
    u32 pos_fp;   /* 16.16 fixed point sample position */
    u32 step_fp;  /* 16.16 fixed point step per 48kHz frame */
    int vol_l;    /* 0..256 */
    int vol_r;    /* 0..256 */
} DoomSfxChan;

static DoomSfxChan sfx_chans[DOOM_SFX_CHANNELS];
static short sfx_mix_buf[DOOM_MIX_FRAMES * 2];
static boolean snd_use_prefix = true;
static int snd_initted = 0;
static u32 snd_next_tick = 0;

static void brick_calc_vol(int vol, int sep, int* out_l, int* out_r) {
    /* vol: 0..127, sep: 0 (left) .. 128 (center) .. 255 (right) */
    if (vol < 0) vol = 0;
    if (vol > 127) vol = 127;
    if (sep < 0) sep = 0;
    if (sep > 255) sep = 255;
    *out_l = (vol * (255 - sep)) >> 6; /* max ~506 */
    *out_r = (vol * sep) >> 6;
}

static boolean Brick_Snd_Init(boolean use_sfx_prefix) {
    snd_use_prefix = use_sfx_prefix;
    memset(sfx_chans, 0, sizeof(sfx_chans));
    snd_initted = 1;
    snd_next_tick = 0;
    serial_print("[DOOM] Sound module initialized.\n");
    return true;
}

static void Brick_Snd_Shutdown(void) {
    memset(sfx_chans, 0, sizeof(sfx_chans));
    snd_initted = 0;
}

static int Brick_Snd_GetSfxLumpNum(sfxinfo_t *sfx) {
    char namebuf[16];
    if (sfx->link != NULL) sfx = sfx->link;
    if (snd_use_prefix) snprintf(namebuf, sizeof(namebuf), "ds%s", sfx->name);
    else snprintf(namebuf, sizeof(namebuf), "%s", sfx->name);
    return W_CheckNumForName(namebuf);
}

static void Brick_Snd_UpdateParams(int channel, int vol, int sep) {
    if (channel < 0 || channel >= DOOM_SFX_CHANNELS) return;
    brick_calc_vol(vol, sep, &sfx_chans[channel].vol_l, &sfx_chans[channel].vol_r);
}

static int Brick_Snd_StartSound(sfxinfo_t *sfxinfo, int channel, int vol, int sep) {
    if (!snd_initted || !sound_is_available() || sound_is_muted()) return -1;
    if (channel < 0 || channel >= DOOM_SFX_CHANNELS) return -1;
    if (sfxinfo->lumpnum < 0) return -1;

    int lump = sfxinfo->lumpnum;
    int lumplen = W_LumpLength(lump);
    if (lumplen <= 8) return -1;

    const u8* data = (const u8*)W_CacheLumpNum(lump, PU_STATIC);
    if (!data) return -1;

    /* DMX header: uint16 fmt(3), uint16 rate, uint32 length */
    u16 fmt  = (u16)data[0] | ((u16)data[1] << 8);
    u16 rate = (u16)data[2] | ((u16)data[3] << 8);
    u32 len  = (u32)data[4] | ((u32)data[5] << 8) | ((u32)data[6] << 16) | ((u32)data[7] << 24);
    if (fmt != 3 || rate == 0) return -1;
    if (len > (u32)(lumplen - 8)) len = (u32)(lumplen - 8);
    if (len <= 32) return -1;

    /* Skip 16-byte DMX lead-in and 16-byte trail-out padding */
    const u8* pcm = data + 8 + 16;
    u32 nsamples = len - 32;

    DoomSfxChan* ch = &sfx_chans[channel];
    ch->samples     = pcm;
    ch->num_samples = nsamples;
    ch->src_rate    = rate;
    ch->pos_fp      = 0;
    ch->step_fp     = ((u32)rate << 16) / DOOM_MIX_RATE;
    brick_calc_vol(vol, sep, &ch->vol_l, &ch->vol_r);
    ch->active      = 1;

    /* Trigger immediate audio mix on next Update() */
    snd_next_tick = 0;
    return channel;
}

static void Brick_Snd_StopSound(int channel) {
    if (channel >= 0 && channel < DOOM_SFX_CHANNELS) {
        sfx_chans[channel].active = 0;
    }
}

static boolean Brick_Snd_SoundIsPlaying(int channel) {
    if (channel < 0 || channel >= DOOM_SFX_CHANNELS) return false;
    return sfx_chans[channel].active ? true : false;
}

static void Brick_Snd_Update(void) {
    if (!snd_initted || !sound_is_available() || sound_is_muted()) return;
    if (snd_next_tick != 0 && (int)(ticks - snd_next_tick) < 0) return;

    int any_active = 0;
    for (int c = 0; c < DOOM_SFX_CHANNELS; c++) {
        if (sfx_chans[c].active) { any_active = 1; break; }
    }
    if (!any_active) return;

    for (u32 i = 0; i < DOOM_MIX_FRAMES; i++) {
        int acc_l = 0, acc_r = 0;
        for (int c = 0; c < DOOM_SFX_CHANNELS; c++) {
            DoomSfxChan* ch = &sfx_chans[c];
            if (!ch->active) continue;
            u32 idx = ch->pos_fp >> 16;
            if (idx >= ch->num_samples) {
                ch->active = 0;
                continue;
            }
            int s = (int)ch->samples[idx] - 128; /* -128..127 */
            acc_l += (s * ch->vol_l) >> 1;
            acc_r += (s * ch->vol_r) >> 1;
            ch->pos_fp += ch->step_fp;
        }
        if (acc_l > 32767) acc_l = 32767;
        if (acc_l < -32768) acc_l = -32768;
        if (acc_r > 32767) acc_r = 32767;
        if (acc_r < -32768) acc_r = -32768;
        sfx_mix_buf[i * 2]     = (short)acc_l;
        sfx_mix_buf[i * 2 + 1] = (short)acc_r;
    }

    sound_play_pcm(sfx_mix_buf, (int)DOOM_MIX_FRAMES);
    snd_next_tick = ticks + 5u; /* 50 ms */
}

static void Brick_Snd_Precache(sfxinfo_t *sounds, int num_sounds) {
    (void)sounds; (void)num_sounds;
}

static snddevice_t brick_snd_devices[] = { SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS };
sound_module_t DG_sound_module = {
    brick_snd_devices,
    3,
    Brick_Snd_Init,
    Brick_Snd_Shutdown,
    Brick_Snd_GetSfxLumpNum,
    Brick_Snd_Update,
    Brick_Snd_UpdateParams,
    Brick_Snd_StartSound,
    Brick_Snd_StopSound,
    Brick_Snd_SoundIsPlaying,
    Brick_Snd_Precache,
};

/* Music stub (no OPL/MIDI synth) */
static boolean Brick_Mus_Init(void) { return false; }
static void Brick_Mus_Shutdown(void) {}
static void Brick_Mus_SetVol(int v) { (void)v; }
static void Brick_Mus_Pause(void) {}
static void Brick_Mus_Resume(void) {}
static void* Brick_Mus_Reg(void* d, int l) { (void)d; (void)l; return NULL; }
static void Brick_Mus_Unreg(void* h) { (void)h; }
static void Brick_Mus_Play(void* h, boolean loop) { (void)h; (void)loop; }
static void Brick_Mus_Stop(void) {}
static boolean Brick_Mus_IsPlaying(void) { return false; }
static void Brick_Mus_Poll(void) {}

static snddevice_t brick_mus_devices[] = { SNDDEVICE_NONE };
music_module_t DG_music_module = {
    brick_mus_devices,
    1,
    Brick_Mus_Init,
    Brick_Mus_Shutdown,
    Brick_Mus_SetVol,
    Brick_Mus_Pause,
    Brick_Mus_Resume,
    Brick_Mus_Reg,
    Brick_Mus_Unreg,
    Brick_Mus_Play,
    Brick_Mus_Stop,
    Brick_Mus_IsPlaying,
    Brick_Mus_Poll,
};

/* ---- Entry point called from BrickOS WM ---- */
static void doom_create_thunk(void) {
    static char arg0[] = "doom";
    static char arg1[] = "-iwad";
    static char arg2[] = "doom1.wad";
    static char* argv[] = { arg0, arg1, arg2, NULL };
    doomgeneric_Create(3, argv);
}

void doom_start_fullscreen(void) {
    if (!doom_wad_data || doom_wad_size == 0) {
        serial_print("[DOOM] No DOOM1.WAD module loaded!\n");
        if (fb && fw >= 320 && fh >= 100) {
            for (int y = 20; y < 60; y++) {
                u32* dst = (u32*)(fb + y * fpitch);
                for (int x = 20; x < 300; x++) dst[x] = 0x800000u;
            }
            u32 target = ticks + 150u;
            while ((int)(ticks - target) < 0) __asm__ volatile("hlt");
        }
        return;
    }

    serial_print("[DOOM] Starting original DOOM fullscreen...\n");
    kq_head = 0;
    kq_tail = 0;
    e0_prefix = 0;
    mapped_fw = 0;
    fps_window_start = ticks;
    fps_frame_count = 0;
    doom_fullscreen_active = 1;

    if (!doom_initted) {
        doom_heap_reset();
        serial_print("[DOOM] Calling doomgeneric_Create...\n");
        if (doom_run_with_exit_guard(doom_create_thunk) != 0) {
            doom_fullscreen_active = 0;
            doom_initted = 0;
            return;
        }
        doom_initted = 1;
        serial_print("[DOOM] doomgeneric_Create returned, entering loop.\n");
    } else {
        serial_print("[DOOM] Resuming DOOM session...\n");
    }

    int prev_lmb = 0;
    while (doom_fullscreen_active) {
        int lmb = (mouse_btn & 1) ? 1 : 0;
        if (lmb != prev_lmb) {
            kq_push(lmb, KEY_FIRE);
            prev_lmb = lmb;
        }
        doomgeneric_Tick();
    }

    doom_fullscreen_active = 0;
    serial_print("[DOOM] Exited fullscreen DOOM.\n");
}
