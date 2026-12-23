#include "wm.h"
#include "gui.h"
#include "../core/kernel.h"
#include "../core/string.h"
#include "../drivers/fat.h"
#include "../drivers/drv_ide.h"
#include "../drivers/drv_display.h"
#include "../drivers/drv_sound.h"
#include "../../userspace/apps/apps.hpp"
#include "../../userspace/apps/app_explorer.hpp"
#include "../../userspace/apps/app_brickver.hpp"
#include "../../userspace/apps/app_run.hpp"
#include "../../userspace/apps/app_setup.hpp"
#include "../../userspace/apps/app_bmpview.hpp"
#include "../../userspace/apps/app_ctrlpanel.hpp"
#include "../../userspace/apps/app_notepad.hpp"
#include "../../userspace/apps/app_mediaplayer.hpp"
#include "../../userspace/apps/app_recyclebin.hpp"
#include "../../userspace/apps/app_imgopen.hpp"
extern void doom_start_fullscreen(void);
extern int  doom_is_running(void);
extern void doom_quit_session(void);

static void shutdown_delay_ticks(u32 dt) {
    u32 target = ticks + dt;
    while ((int)(ticks - target) < 0) __asm__ volatile("hlt");
}

static void draw_power_screen(const char* title_msg, const char* status_msg) {
    gui_reset_clip();
    gui_rect(0, 0, fw, fh, 0x004080);
    int bw = 340, bh = 110;
    int bx = (fw - bw) / 2, by = (fh - bh) / 2;
    gui_rect(bx, by, bw, bh, 0xC0C0C0);
    gui_hline(bx, by, bw, 0xFFFFFF); gui_vline(bx, by, bh, 0xFFFFFF);
    gui_hline(bx, by + bh - 1, bw, 0x404040); gui_vline(bx + bw - 1, by, bh, 0x404040);
    gui_rect(bx + 3, by + 3, bw - 6, 20, 0x000080);
    gui_print("BrickOS 3.0", bx + 10, by + 5, 0xFFFFFF);
    gui_print(title_msg, bx + 20, by + 36, 0x000000);
    gui_print(status_msg, bx + 20, by + 62, 0x404040);
    gui_flip();
}

static void initiate_graceful_power(int is_restart) {
    const char* hdr = is_restart ? "BrickOS is restarting..." : "BrickOS is shutting down...";
    draw_power_screen(hdr, "Closing applications...");
    while (nwins > 0) win_close(nwins - 1);
    if (doom_is_running()) doom_quit_session();
    shutdown_delay_ticks(25);

    draw_power_screen(hdr, "Stopping audio & services...");
    sound_play(SOUND_LOGOUT);
    shutdown_delay_ticks(45);
    sound_set_muted(1);

    draw_power_screen(hdr, "Saving settings & flushing disk...");
    save_config_to_disk();
    fat_flush_to_hdd();
    shutdown_delay_ticks(25);

    if (is_restart) outb(0x64, 0xFE);
    else system_shutdown();
}

static void initiate_graceful_shutdown(void) { initiate_graceful_power(0); }
static void initiate_graceful_restart(void)  { initiate_graceful_power(1); }

struct Window wins[MAX_WINS];
int nwins = 0;
static int drag_win = -1, drag_ox = 0, drag_oy = 0;
static int resize_win = -1, resize_ox = 0, resize_oy = 0;
u32 desktop_color = 0x008080;

/* Deferred sound: set by event handlers, played after gui_flip() so the
 * UI is already redrawn before we block on audio DMA. -1 = nothing queued. */
static int pending_sound = -1;
static void snd_queue(int id) { if (pending_sound < 0) pending_sound = id; }

char user_name[32] = "User";
char computer_name[32] = "BRICK-PC";
char password[32] = "";
int oobe_done = 0;
int user_logged_in = 0;
u32 saved_resolution = 2; /* 0=1280x960 1=1024x768 2=800x600 3=640x480 */
int wallpaper_loaded = 0;
char wallpaper_name[48] = "";
static u32 wallpaper_dir = 0;
static u32* wp_buf = 0;
static int wp_w = 0, wp_h = 0;

void clear_desktop_wallpaper(void) {
    wallpaper_loaded = 0;
    wallpaper_name[0] = 0;
    wallpaper_dir = 0;
    save_config_to_disk();
}

extern int brick_decode_image(const unsigned char* data, int len, int* out_w, int* out_h, unsigned int* out_argb, int max_pixels);

void set_desktop_wallpaper(const char* filename, int dir_clust) {
    if (!filename || !filename[0]) return;
    u8* tmp = (u8*)(safe_mem_base + 0xB80000u);
    int max_sz = 4 * 1024 * 1024;
    int n = (dir_clust > 0) ? fat_read_file_in(dir_clust, filename, tmp, max_sz)
                            : fat_read_file(filename, tmp, max_sz);
    if (n < 0 && dir_clust > 0) n = fat_read_file(filename, tmp, max_sz);
    if (n <= 0) {
        snd_queue(SOUND_ERROR);
        return;
    }

    if (n >= 54 && tmp[0] == 'B' && tmp[1] == 'M') {
        /* Fast native BMP path */
    } else {
        /* PNG / JPG path via stb_image */
        u32* dec = (u32*)0x1B00000;
        int dw = 0, dh = 0;
        if (!brick_decode_image(tmp, n, &dw, &dh, dec, 1280 * 960)) {
            snd_queue(SOUND_ERROR);
            return;
        }
        wp_buf = dec;
        wp_w = dw;
        wp_h = dh;
        int ni = 0;
        while (filename[ni] && ni < 47) { wallpaper_name[ni] = filename[ni]; ni++; }
        wallpaper_name[ni] = 0;
        wallpaper_dir = (u32)(dir_clust > 0 ? dir_clust : 0);
        wallpaper_loaded = 1;
        save_config_to_disk();
        snd_queue(SOUND_NOTIFY);
        return;
    }

    int bw = (int)((u32)tmp[18] | ((u32)tmp[19] << 8) | ((u32)tmp[20] << 16) | ((u32)tmp[21] << 24));
    int bh_raw = (int)((u32)tmp[22] | ((u32)tmp[23] << 8) | ((u32)tmp[24] << 16) | ((u32)tmp[25] << 24));
    int bh = bh_raw < 0 ? -bh_raw : bh_raw;
    int flipped = (bh_raw > 0);
    int bpp = tmp[28] | (tmp[29] << 8);
    u32 data_off = (u32)tmp[10] | ((u32)tmp[11] << 8) | ((u32)tmp[12] << 16) | ((u32)tmp[13] << 24);
    if (data_off < 54 || data_off >= (u32)max_sz) data_off = 54;
    if (bw <= 0 || bh <= 0 || (bpp != 8 && bpp != 24 && bpp != 32)) {
        snd_queue(SOUND_ERROR);
        return;
    }

    int pxsz = (bpp == 8) ? 1 : (bpp / 8);
    int stride = ((bw * pxsz + 3) / 4) * 4;
    const u8* pal = tmp + 54;
    u32 dib_sz = (u32)tmp[14] | ((u32)tmp[15] << 8) | ((u32)tmp[16] << 16) | ((u32)tmp[17] << 24);
    if (dib_sz >= 40 && dib_sz < 128) pal = tmp + 14 + dib_sz;

    if (total_ram_mb >= 32) {
        wp_buf = (u32*)0x1B00000;
        wp_w = fw;
        wp_h = fh - TASKBAR_H;
    } else {
        wp_buf = (u32*)0x980000;
        wp_w = 400;
        wp_h = 300;
    }
    if (wp_w <= 0 || wp_h <= 0) return;

    for (int dy = 0; dy < wp_h; dy++) {
        int sy = (dy * bh) / wp_h;
        int src_y = flipped ? (bh - 1 - sy) : sy;
        if (src_y < 0) src_y = 0;
        if (src_y >= bh) src_y = bh - 1;
        u32 roff = data_off + (u32)src_y * (u32)stride;
        if (roff + (u32)bw * (u32)pxsz > (u32)max_sz) continue;
        const u8* row = tmp + roff;
        u32* dst = wp_buf + dy * wp_w;
        for (int dx = 0; dx < wp_w; dx++) {
            int sx = (dx * bw) / wp_w;
            u8 r, g, b;
            if (bpp == 8) {
                u8 idx = row[sx];
                b = pal[idx * 4 + 0]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2];
            } else {
                b = row[sx * pxsz + 0]; g = row[sx * pxsz + 1]; r = row[sx * pxsz + 2];
            }
            dst[dx] = ((u32)r << 16) | ((u32)g << 8) | (u32)b;
        }
    }

    int ni = 0;
    while (filename[ni] && ni < 47) { wallpaper_name[ni] = filename[ni]; ni++; }
    wallpaper_name[ni] = 0;
    wallpaper_dir = (u32)(dir_clust > 0 ? dir_clust : 0);
    wallpaper_loaded = 1;
    save_config_to_disk();
    snd_queue(SOUND_NOTIFY);
}static int login_pwd_len = 0;
static char login_pwd_buf[32];
static int login_failed = 0;
static int oobe_field = 0;

/* Save all persistent settings to the HDD config sector */
void save_config_to_disk(void) {
    struct BrickOSConfig cfg;
    my_memset(&cfg, 0, sizeof(cfg));
    cfg.magic         = BRICKOS_CFG_MAGIC;
    cfg.magic2        = 0x43666721UL;
    cfg.oobe_done     = (u32)oobe_done;
    cfg.desktop_color = desktop_color;
    cfg.resolution    = saved_resolution;
    my_memcpy(cfg.wallpaper_name, wallpaper_name, 48);
    cfg.wallpaper_dir = wallpaper_dir;
    my_memcpy(cfg.user_name,     user_name,     32);
    my_memcpy(cfg.computer_name, computer_name, 32);
    my_memcpy(cfg.password,      password,      32);
    brickos_save_config(&cfg);
}

/* Load persistent settings from HDD; returns 0 if valid config found */
static int load_config_from_disk(void) {
    struct BrickOSConfig cfg;
    if (brickos_load_config(&cfg) != 0) return -1;
    oobe_done        = (int)cfg.oobe_done;
    desktop_color    = cfg.desktop_color;
    saved_resolution = cfg.resolution;
    my_memcpy(wallpaper_name, cfg.wallpaper_name, 48);
    wallpaper_name[47] = 0;
    wallpaper_dir = cfg.wallpaper_dir;
    my_memcpy(user_name,     cfg.user_name,     32);
    my_memcpy(computer_name, cfg.computer_name, 32);
    my_memcpy(password,      cfg.password,      32);
    user_name[31]     = 0;
    computer_name[31] = 0;
    password[31]      = 0;
    return 0;
}

extern volatile int mouse_x, mouse_y, mouse_btn;
extern volatile int esc_pressed;
extern char kbd_try(void);

static const char* cursor_sprite[16] = {
    "*               ", "**              ", "*.*             ", "*..*            ",
    "*...*           ", "*....*          ", "*.....*         ", "*......*        ",
    "*.......*       ", "*.....****      ", "*..*..*         ", "*.* .*..*       ",
    "**   *..*       ", "*     *..*      ", "       **       ", "                "
};

static const char* cursor_hand[16] = {
    "   *            ", "  *.*           ", "  *.*           ", "  *.*           ",
    "  *.***         ", "  *.*..*..      ", " **.*...*..     ", "*.*..........   ",
    "*............   ", "*.............  ", "*.............  ", " *............  ",
    " *............  ", "  *...........  ", "  *..........   ", "   **********   "
};

static int cursor_is_link = 0;

void draw_cursor_normal(int mx, int my) {
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            char c = cursor_sprite[y][x];
            if (c == '*') gui_pixel(mx + x, my + y, 0x000000);
            else if (c == '.') gui_pixel(mx + x, my + y, 0xFFFFFF);
        }
    }
}

void draw_cursor_hand(int mx, int my) {
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            char c = cursor_hand[y][x];
            if (c == '*') gui_pixel(mx + x, my + y, 0x000000);
            else if (c == '.') gui_pixel(mx + x, my + y, 0xFFFFFF);
        }
    }
}

void draw_cursor(int mx, int my) {
    if (cursor_is_link) draw_cursor_hand(mx, my);
    else draw_cursor_normal(mx, my);
}

/* Brick wall logo: W x H pixel grid of alternating brick rows.
   Each brick is BRICKW wide x BRICKH tall, mortar gap = 1px.
   Odd rows offset by half a brick. Total size ~44x44 px. */
static void draw_brickos_emblem(int fx, int fy) {
    const int BW = 10;  /* brick width  */
    const int BH = 6;   /* brick height */
    const int M  = 1;   /* mortar gap   */
    const int COLS = 4;
    const int ROWS = 6;
    const int TW = COLS * (BW + M) + M;  /* ~45 px */
    const int TH = ROWS * (BH + M) + M;  /* ~43 px */

    /* Mortar background */
    gui_rect(fx, fy, TW, TH, 0xB0A090);

    for (int row = 0; row < ROWS; row++) {
        int offset = (row & 1) ? (BW + M) / 2 : 0;
        int py = fy + M + row * (BH + M);
        for (int col = -1; col <= COLS; col++) {
            int px = fx + M + col * (BW + M) + offset;
            /* Clip bricks that go outside the emblem */
            int x0 = px,     x1 = px + BW - 1;
            int y0 = py,     y1 = py + BH - 1;
            if (x1 < fx || x0 >= fx + TW) continue;
            if (x0 < fx)      x0 = fx;
            if (x1 >= fx+TW)  x1 = fx + TW - 1;

            /* Brick body — warm orange-red */
            for (int cy = y0; cy <= y1; cy++) {
                for (int cx = x0; cx <= x1; cx++) {
                    u32 col_c;
                    if (cy == y0)             col_c = 0xE89060; /* top highlight */
                    else if (cx == x0)        col_c = 0xD07840; /* left highlight */
                    else if (cy == y1)        col_c = 0x904028; /* bottom shadow  */
                    else if (cx == x1)        col_c = 0xA04830; /* right shadow   */
                    else                      col_c = 0xC05830; /* face           */
                    gui_pixel(cx, cy, col_c);
                }
            }
        }
    }
}

void boot_anim(void) {
    gui_rect(0, 0, fw, fh, 0x000000);

    int lockup_w = 190;
    int lx = (fw - lockup_w) / 2;
    int ly = fh / 2 - 55;

    draw_brickos_emblem(lx, ly + 2);

    int tx = lx + 58;
    gui_str_big("BrickOS", tx, ly + 8, 0xFFFFFF, 2);

    int track_w = 160, track_h = 13;
    int bx = (fw - track_w) / 2;
    int by = ly + 72;

    gui_rect(bx - 2, by - 2, track_w + 4, track_h + 4, 0x2A3852);
    gui_rect(bx - 1, by - 1, track_w + 2, track_h + 2, 0x141C2A);
    gui_rect(bx, by, track_w, track_h, 0x000000);

    gui_pixel(bx - 2, by - 2, 0x000000);
    gui_pixel(bx + track_w + 1, by - 2, 0x000000);
    gui_pixel(bx - 2, by + track_h + 1, 0x000000);
    gui_pixel(bx + track_w + 1, by + track_h + 1, 0x000000);

    const char* foot = "(C) Copyright FlatronTech 2026";
    int fl = gui_str_width(foot);
    gui_print(foot, (fw - fl) / 2, fh - 35, 0x555566);
    gui_flip();

    int group_w = 24;
    u32 t = ticks;

    for (int pass = 0; pass < 4; pass++) {
        for (int pos = -group_w; pos < track_w + 5; pos += 3) {
            while (ticks < t + 2) __asm__ volatile("hlt");
            t = ticks;

            if (kbd_try()) goto boot_done;

            gui_rect(bx, by + 1, track_w, track_h - 2, 0x000000);

            for (int k = 0; k < 3; k++) {
                int x0 = bx + pos + k * 9;
                for (int cx = x0; cx < x0 + 6; cx++) {
                    if (cx < bx || cx >= bx + track_w) continue;
                    for (int ry = 0; ry < 9; ry++) {
                        int cy = by + 2 + ry;
                        u32 color = 0x0066FF;
                        if (ry == 0) color = 0xA0E4FF;
                        else if (ry == 1) color = 0x50B4FF;
                        else if (ry >= 2 && ry <= 5) color = 0x0066FF;
                        else if (ry == 6 || ry == 7) color = 0x0040C0;
                        else color = 0x002080;

                        if (cx == x0 || cx == x0 + 5) {
                            if (ry > 1 && ry < 7) color = 0x3388FF;
                        }
                        gui_pixel(cx, cy, color);
                    }
                }
            }
            gui_flip();
        }
    }

boot_done:
    t = ticks;
    while (ticks < t + 20) __asm__ volatile("hlt");
}

void win_raise(int i) {
    if (i == nwins - 1) return;
    struct Window tmp = wins[i];
    wins[i] = wins[nwins - 1];
    wins[nwins - 1] = tmp;
}

void win_close(int i) {
    if (i < 0 || i >= nwins) return;
    struct Window* w = &wins[i];
    if (w->app_id == APP_NOTEPAD) { note_active = 0; note_dirty = 0; }
    if (w->app_id == APP_TERMINAL) term_active = 0;
    if (w->app_id == APP_CALC) calc_active = 0;
    if (w->app_id == APP_PAINT) paint_dirty = 0;
    for (int j = i; j < nwins - 1; j++) wins[j] = wins[j + 1];
    nwins--;
}

int win_find(int app_id) {
    for (int i = 0; i < nwins; i++) {
        if (wins[i].app_id == app_id) return i;
    }
    return -1;
}

int win_new(int app_id, int x, int y, int w, int h, const char* title) {
    if (nwins >= MAX_WINS) return -1;
    int i = nwins++;
    wins[i].x = x; wins[i].y = y; wins[i].w = w; wins[i].h = h;
    wins[i].visible = 1; wins[i].minimized = 0; wins[i].maximized = 0;
    wins[i].prev_x = x; wins[i].prev_y = y; wins[i].prev_w = w; wins[i].prev_h = h;
    wins[i].app_id = app_id; wins[i].app_state = 0;

    int ti = 0;
    while (title[ti] && ti < 31) {
        wins[i].title[ti] = title[ti];
        ti++;
    }
    wins[i].title[ti] = 0;
    return i;
}

int win_client_x(struct Window* w) { return w->x + BORDER + 2; }
int win_client_y(struct Window* w) { return w->y + BORDER + TITLEBAR_H + 2; }
int win_client_w(struct Window* w) { return w->w - BORDER * 2 - 4; }
int win_client_h(struct Window* w) { return w->h - BORDER - TITLEBAR_H - 4; }

void draw_win_chrome(struct Window* w, int focused) {
    gui_rect(w->x, w->y, w->w, w->h, 0xC0C0C0);
    gui_hline(w->x, w->y, w->w, 0xFFFFFF); gui_vline(w->x, w->y, w->h, 0xFFFFFF);
    gui_hline(w->x, w->y + w->h - 1, w->w, 0x000000); gui_vline(w->x + w->w - 1, w->y, w->h, 0x000000);
    gui_hline(w->x + 1, w->y + 1, w->w - 2, 0xDFDFDF); gui_vline(w->x + 1, w->y + 1, w->h - 2, 0xDFDFDF);
    gui_hline(w->x + 1, w->y + w->h - 2, w->w - 2, 0x808080); gui_vline(w->x + w->w - 2, w->y + 1, w->h - 2, 0x808080);

    u32 tbcol = focused ? 0x000080 : 0x808080;
    gui_rect(w->x + BORDER, w->y + BORDER, w->w - BORDER * 2, TITLEBAR_H, tbcol);
    int title_max_x = w->x + w->w - BORDER - 56;
    gui_print_clipped(w->title, w->x + BORDER + 4, w->y + BORDER + 2, 0xFFFFFF, title_max_x);

    int by_ = w->y + BORDER + 3;
    int cbx = w->x + w->w - BORDER - 18;
    gui_rect(cbx, by_, 14, 14, 0xC0C0C0);
    gui_hline(cbx, by_, 14, 0xFFFFFF); gui_vline(cbx, by_, 14, 0xFFFFFF);
    gui_hline(cbx, by_ + 13, 14, 0x000000); gui_vline(cbx + 13, by_, 14, 0x000000);
    gui_print("X", cbx + 3, by_, 0x000000);

    int mxbx = cbx - 17;
    gui_rect(mxbx, by_, 14, 14, 0xC0C0C0);
    gui_hline(mxbx, by_, 14, 0xFFFFFF); gui_vline(mxbx, by_, 14, 0xFFFFFF);
    gui_hline(mxbx, by_ + 13, 14, 0x000000); gui_vline(mxbx + 13, by_, 14, 0x000000);
    if (w->maximized) {
        gui_print("2", mxbx + 3, by_, 0x000000);
    } else {
        gui_hline(mxbx + 2, by_ + 3, 10, 0x000000);
        gui_hline(mxbx + 2, by_ + 4, 10, 0x000000);
        gui_hline(mxbx + 2, by_ + 11, 10, 0x000000);
        gui_vline(mxbx + 2, by_ + 3, 9, 0x000000);
        gui_vline(mxbx + 11, by_ + 3, 9, 0x000000);
    }

    int mnbx = mxbx - 17;
    gui_rect(mnbx, by_, 14, 14, 0xC0C0C0);
    gui_hline(mnbx, by_, 14, 0xFFFFFF); gui_vline(mnbx, by_, 14, 0xFFFFFF);
    gui_hline(mnbx, by_ + 13, 14, 0x000000); gui_vline(mnbx + 13, by_, 14, 0x000000);
    gui_hline(mnbx + 2, by_ + 9, 10, 0x000000);
    gui_hline(mnbx + 2, by_ + 10, 10, 0x000000);

    int cyo = w->y + BORDER + TITLEBAR_H;
    int cw = w->w - BORDER * 2, ch = w->h - BORDER - TITLEBAR_H;
    gui_rect(w->x + BORDER, cyo, cw, ch, 0xFFFFFF);
    gui_hline(w->x + BORDER, cyo, cw, 0x808080); gui_vline(w->x + BORDER, cyo, ch, 0x808080);
    gui_hline(w->x + BORDER, cyo + ch - 1, cw, 0xFFFFFF); gui_vline(w->x + BORDER + cw - 1, cyo, ch, 0xFFFFFF);

    if (!w->maximized) {
        int gx = w->x + w->w - 12, gy = w->y + w->h - 12;
        for (int g = 0; g < 3; g++) {
            int off = g * 3;
            gui_hline(gx + 6 - off, gy + 8, off + 2, 0xFFFFFF);
            gui_hline(gx + 6 - off, gy + 7, off + 2, 0x808080);
        }
    }
}

int win_close_hit(struct Window* w, int mx, int my) {
    int cbx = w->x + w->w - BORDER - 18, by_ = w->y + BORDER + 3;
    return mx >= cbx && mx < cbx + 14 && my >= by_ && my < by_ + 14;
}

int win_max_hit(struct Window* w, int mx, int my) {
    int cbx = w->x + w->w - BORDER - 35, by_ = w->y + BORDER + 3;
    return mx >= cbx && mx < cbx + 14 && my >= by_ && my < by_ + 14;
}

int win_min_hit(struct Window* w, int mx, int my) {
    int cbx = w->x + w->w - BORDER - 52, by_ = w->y + BORDER + 3;
    return mx >= cbx && mx < cbx + 14 && my >= by_ && my < by_ + 14;
}

void open_file_in_notepad_at(const char* filename, int dir_clust) {
    extern int note_dir_clust;
    int np_win = win_find(APP_NOTEPAD);
    char title[32] = "Notepad - ";
    int ti = 10;
    for (int j = 0; filename[j] && ti < 30; j++) title[ti++] = filename[j];
    title[ti] = 0;

    if (np_win < 0) {
        win_new(APP_NOTEPAD, 100, 50, 540, 390, title);
    } else {
        win_raise(np_win);
        np_win = nwins - 1;
        wins[np_win].minimized = 0;
        wins[np_win].visible = 1;
        my_strcpy(wins[np_win].title, title);
    }
    note_dir_clust = dir_clust;
    note_load_file(filename);
    note_active = 1;
    term_active = 0;
    calc_active = 0;
}

void open_file_in_notepad(const char* filename) {
    open_file_in_notepad_at(filename, expl_dir_clust);
}

void open_app(int app_id) {
    int ex = win_find(app_id);
    if (ex >= 0) {
        win_raise(ex);
        wins[nwins - 1].minimized = 0;
        wins[nwins - 1].visible = 1;
        if (app_id == APP_NOTEPAD) { note_active = 1; term_active = 0; calc_active = 0; }
        else if (app_id == APP_TERMINAL) { term_active = 1; note_active = 0; calc_active = 0; }
        else if (app_id == APP_CALC) { calc_active = 1; term_active = 0; note_active = 0; }
        return;
    }

    switch (app_id) {
        case APP_PAINT: {
            int wi = win_new(APP_PAINT, 100, 50, 560, 400, "Paint");
            if (wi >= 0) { paint_init(); }
            break;
        }
        case APP_NOTEPAD: {
            int wi = win_new(APP_NOTEPAD, 120, 60, 540, 390, "Notepad");
            if (wi >= 0) {
                note_active = 1; term_active = 0; calc_active = 0;
            }
            break;
        }
        case APP_CALC: {
            int wi = win_new(APP_CALC, 160, 80, 220, 260, "Calculator");
            if (wi >= 0) {
                calc_init(); calc_active = 1; note_active = 0; term_active = 0;
            }
            break;
        }
        case APP_TASKMGR:
            win_new(APP_TASKMGR, 140, 70, 480, 350, "Task Manager");
            break;
        case APP_TERMINAL: {
            int wi = win_new(APP_TERMINAL, 110, 80, 560, 340, "Terminal");
            if (wi >= 0) {
                term_active = 1; note_active = 0; calc_active = 0;
            }
            break;
        }
        case APP_SYSINFO:
            win_new(APP_SYSINFO, 140, 50, 480, 330, "System Info");
            break;
        case APP_EXPLORER:
            win_new(APP_EXPLORER, 150, 60, 480, 350, "My Computer");
            break;
        case APP_CTRLPANEL:
            win_new(APP_CTRLPANEL, 140, 50, 520, 380, "Control Panel");
            break;
        case APP_WELCOME:
            win_new(APP_WELCOME, 180, 80, 420, 250, "Welcome");
            break;
        case APP_BMPVIEW:
            open_bmp_viewer("BRICK.BMP");
            break;
        case APP_BRICKVER:
            win_new(APP_BRICKVER, 100, 60, 540, 330, "About BrickOS");
            break;
        case APP_RUN:
            win_new(APP_RUN, 200, 190, 380, 150, "Run");
            run_init();
            break;
        case APP_SETUP:
            win_new(APP_SETUP, 140, 60, 490, 350, "BrickOS Setup");
            setup_init();
            break;
        case APP_MEDIAPLAYER: {
            int wi = win_new(APP_MEDIAPLAYER, 160, 70, 440, 285, "Media Player");
            if (wi >= 0) { mediaplayer_init(); }
            break;
        }
        case APP_DOOM: {
            doom_start_fullscreen();
            mouse_btn = 0;
            break;
        }
        case APP_RECYCLEBIN: {
            int wi = win_new(APP_RECYCLEBIN, 150, 80, 420, 270, "Recycle Bin");
            if (wi >= 0) { recyclebin_init(); }
            break;
        }
        case APP_IMGOPEN: {
            int wi = win_new(APP_IMGOPEN, 120, 60, 500, 330, "Choose Image");
            if (wi >= 0) { imgopen_init(); }
            break;
        }
        default: break;
    }
}

#define DESK_APP      0
#define DESK_FILE     1
#define DESK_FOLDER   2
#define DESK_SHORTCUT 3

#define MAX_DESK_ICONS 32
static int  expl_drag_pending = 0;
static int  expl_drag_active = 0;
static int  expl_drag_idx = -1;
static int  expl_drag_sx = 0, expl_drag_sy = 0;
static char expl_drag_name[48];
static int  expl_drag_is_dir = 0;
static u8   dnd_copy_buf[400 * 1024];

/* Overwrite confirmation modal (?) */
static int  ow_open = 0;
static char ow_name[48] = "";
static int  ow_src_clust = 0;
static int  ow_dst_clust = 0;
static int  ow_delete_src = 0;
static int  ow_remove_desk_idx = -1;
static int  ow_cd_idx = -1;
static int  ow_add_desk_x = -1, ow_add_desk_y = -1;

static int dnd_move_c_file(int src_clust, const char* name, int dst_clust) {
    int sz = fat_read_file_in(src_clust, name, dnd_copy_buf, (int)sizeof(dnd_copy_buf));
    if (sz < 0) return -1;
    fat_delete_in(src_clust, name);
    if (fat_write_file_in(dst_clust, name, dnd_copy_buf, sz) != 0) {
        fat_write_file_in(src_clust, name, dnd_copy_buf, sz);
        fat_flush_to_hdd();
        return -1;
    }
    fat_flush_to_hdd();
    return 0;
}

static struct Window* win_at_point(int px, int py) {
    for (int i = nwins - 1; i >= 0; i--) {
        if (!wins[i].visible || wins[i].minimized) continue;
        if (px >= wins[i].x && px < wins[i].x + wins[i].w &&
            py >= wins[i].y && py < wins[i].y + wins[i].h) {
            return &wins[i];
        }
    }
    return 0;
}
struct DesktopIcon {
    int x, y;
    int kind;
    int app_id;
    char label[48];
    char target[48];
    int dir_clust;
    int locked;
};
static struct DesktopIcon desk_icons[MAX_DESK_ICONS] = {
    {24,  20, DESK_APP, APP_EXPLORER,  "My Computer",   "", 0, 1},
    {24, 105, DESK_APP, APP_CTRLPANEL, "Control Panel", "", 0, 1},
    {24, 190, DESK_APP, APP_SETUP,     "Setup",         "", 0, 1},
    {24, 275, DESK_APP, APP_NOTEPAD,   "Notepad",       "", 0, 1},
    {24, 360, DESK_APP, APP_PAINT,     "Paint",         "", 0, 1},
    {24, 445, DESK_APP, APP_CALC,      "Calculator",    "", 0, 1},
    {110, 20, DESK_APP, APP_TERMINAL,   "Terminal",      "", 0, 1},
    {110,105, DESK_APP, APP_BRICKVER,   "About",         "", 0, 1},
    {110,190, DESK_APP, APP_RECYCLEBIN, "Recycle Bin",   "", 0, 1}
};
static int num_desk_icons = 9;

static int desk_sel = -1;
static int desk_last = -1;
static u32 desk_last_t = 0;
static int drag_icon = -1, drag_icon_ox = 0, drag_icon_oy = 0;
static int drag_icon_sx = 0, drag_icon_sy = 0, drag_icon_moved = 0;
static int desk_renaming = -1;
static char desk_ren_buf[48] = "";
static int desk_ren_len = 0;

static void draw_desk_label(const char* label, int cx, int y, int selected) {
    char w1[16], w2[16];
    int sp = -1;
    for (int i = 0; label[i]; i++) {
        if (label[i] == ' ') { sp = i; break; }
    }
    int fh_box = (font_loaded && sys_font) ? sys_font->height : 14;
    u32 bg_col = selected ? 0x000080 : desktop_color;
    if (sp >= 0) {
        int i;
        for (i = 0; i < sp && i < 15; i++) w1[i] = label[i];
        w1[i] = 0;
        int j = 0;
        for (i = sp + 1; label[i] && j < 15; i++) w2[j++] = label[i];
        w2[j] = 0;
        int l1 = gui_str_width(w1);
        int l2 = gui_str_width(w2);
        int x1 = cx - l1 / 2; if (x1 < 2) x1 = 2;
        int x2 = cx - l2 / 2; if (x2 < 2) x2 = 2;
        gui_rect(x1 - 2, y, l1 + 4, fh_box + 1, bg_col);
        gui_print(w1, x1, y, 0xFFFFFF);
        gui_rect(x2 - 2, y + fh_box + 2, l2 + 4, fh_box + 1, bg_col);
        gui_print(w2, x2, y + fh_box + 2, 0xFFFFFF);
    } else {
        int l = gui_str_width(label);
        int x = cx - l / 2; if (x < 2) x = 2;
        gui_rect(x - 2, y, l + 4, fh_box + 1, bg_col);
        gui_print(label, x, y, 0xFFFFFF);
    }
}

static void draw_icon_my_computer(int x, int y) {
    gui_rect(x + 2, y, 26, 20, 0xC0C0C0);
    gui_hline(x + 2, y, 26, 0xFFFFFF); gui_vline(x + 2, y, 20, 0xFFFFFF);
    gui_hline(x + 2, y + 19, 26, 0x404040); gui_vline(x + 27, y, 20, 0x404040);
    gui_rect(x + 5, y + 3, 20, 14, 0x808080);
    gui_hline(x + 5, y + 3, 20, 0x404040); gui_vline(x + 5, y + 3, 14, 0x404040);
    gui_hline(x + 5, y + 16, 20, 0xFFFFFF); gui_vline(x + 24, y + 3, 14, 0xFFFFFF);
    gui_rect(x + 6, y + 4, 18, 12, 0x008080);
    gui_rect(x + 8, y + 6, 10, 7, 0xFFFFFF);
    gui_rect(x + 8, y + 6, 10, 2, 0x000080);
    gui_rect(x + 12, y + 20, 6, 3, 0xA0A0A0);
    gui_rect(x + 8, y + 22, 14, 2, 0xD0D0D0);
    gui_hline(x + 8, y + 22, 14, 0xFFFFFF);
    gui_hline(x + 8, y + 23, 14, 0x404040);
    gui_rect(x + 1, y + 24, 30, 8, 0xC0C0C0);
    gui_hline(x + 1, y + 24, 30, 0xFFFFFF); gui_vline(x + 1, y + 24, 8, 0xFFFFFF);
    gui_hline(x + 1, y + 31, 30, 0x404040); gui_vline(x + 30, y + 24, 8, 0x404040);
    gui_rect(x + 5, y + 26, 12, 2, 0x000000);
    gui_rect(x + 18, y + 26, 2, 2, 0x808080);
    gui_pixel(x + 23, y + 27, 0x00FF00);
    gui_rect(x + 25, y + 26, 3, 3, 0x808080);
}

static void draw_icon_ctrlpanel(int x, int y) {
    gui_rect(x + 2, y + 4, 11, 4, 0xC89820);
    gui_hline(x + 2, y + 4, 11, 0xFFE080);
    gui_rect(x + 2, y + 7, 28, 22, 0xD4A028);
    gui_hline(x + 2, y + 7, 28, 0xFFE890);
    gui_vline(x + 2, y + 7, 22, 0xFFE890);
    gui_hline(x + 2, y + 28, 28, 0x604000);
    gui_vline(x + 29, y + 7, 22, 0x604000);
    gui_rect(x + 5, y + 10, 22, 16, 0xFFFFFF);
    gui_hline(x + 5, y + 10, 22, 0x808080); gui_vline(x + 5, y + 10, 16, 0x808080);
    for (int s = 0; s < 3; s++) {
        int sy2 = y + 13 + s * 4;
        gui_hline(x + 7, sy2, 18, 0x808080);
        gui_pixel(x + 7, sy2 + 1, 0xC0C0C0);
    }
    int kx[3] = {11, 19, 14};
    for (int s = 0; s < 3; s++) {
        int sx2 = x + kx[s], sy2 = y + 12 + s * 4;
        gui_rect(sx2, sy2, 4, 3, 0xC0C0C0);
        gui_hline(sx2, sy2, 4, 0xFFFFFF);
        gui_vline(sx2, sy2, 3, 0xFFFFFF);
        gui_hline(sx2, sy2 + 2, 4, 0x000000);
        gui_vline(sx2 + 3, sy2, 3, 0x000000);
    }
}

static void draw_icon_notepad(int x, int y) {
    gui_rect(x + 5, y + 2, 19, 27, 0xFFFFFF);
    gui_rect(x + 19, y + 2, 5, 5, 0xC0C0C0);
    gui_hline(x + 19, y + 7, 5, 0x808080);
    gui_vline(x + 18, y + 2, 5, 0x808080);
    gui_hline(x + 5, y + 2, 14, 0x808080);
    gui_vline(x + 5, y + 2, 27, 0x808080);
    gui_hline(x + 5, y + 28, 19, 0x808080);
    gui_vline(x + 23, y + 7, 22, 0x808080);
    for (int r = 0; r < 5; r++) {
        int ry = y + 5 + r * 5;
        gui_rect(x + 3, ry, 4, 2, 0x404040);
        gui_pixel(x + 4, ry, 0xFFFFFF);
    }
    for (int l = 0; l < 4; l++) {
        gui_hline(x + 8, y + 9 + l * 4, 12, 0x5080C0);
    }
    for (int p = 0; p < 12; p++) {
        int px2 = x + 12 + p, py2 = y + 28 - p;
        gui_pixel(px2, py2, 0xFFA500);
        gui_pixel(px2 + 1, py2, 0xFFD700);
        gui_pixel(px2, py2 - 1, 0xD48800);
    }
    gui_pixel(x + 11, y + 29, 0x000000);
    gui_pixel(x + 12, y + 29, 0xC49A6C);
    gui_rect(x + 23, y + 16, 3, 2, 0xC0C0C0);
    gui_rect(x + 24, y + 14, 3, 2, 0xFF6B81);
}

static void draw_icon_paint(int x, int y) {
    for (int r = 0; r < 20; r++) {
        int rw = (r < 3 || r > 16) ? 18 : ((r < 7 || r > 13) ? 24 : 26);
        int rx2 = (r < 3) ? 5 : ((r > 16) ? 7 : 3);
        gui_rect(x + rx2, y + 5 + r, rw, 1, 0xDDB878);
        gui_pixel(x + rx2, y + 5 + r, 0xFFE8B0);
        gui_pixel(x + rx2 + rw - 1, y + 5 + r, 0x8A6020);
    }
    gui_rect(x + 21, y + 16, 4, 5, desktop_color);
    gui_hline(x + 21, y + 15, 4, 0x8A6020);
    gui_vline(x + 20, y + 16, 5, 0x8A6020);
    gui_hline(x + 21, y + 21, 4, 0xFFE8B0);
    gui_rect(x + 6, y + 8, 4, 4, 0xD01010);
    gui_pixel(x + 7, y + 9, 0xFF7070);
    gui_rect(x + 13, y + 7, 4, 4, 0xE8C000);
    gui_pixel(x + 14, y + 8, 0xFFFF80);
    gui_rect(x + 8, y + 15, 4, 4, 0x1030D0);
    gui_pixel(x + 9, y + 16, 0x7090FF);
    gui_rect(x + 13, y + 19, 4, 4, 0x10A020);
    gui_pixel(x + 14, y + 20, 0x70FF70);

    for (int b = 0; b < 14; b++) {
        int bx2 = x + 16 + b, by2 = y + 26 - b;
        gui_pixel(bx2, by2, 0x804010);
    }
    gui_rect(x + 14, y + 27, 3, 2, 0xC0C0C0);
    gui_rect(x + 12, y + 28, 3, 2, 0x202020);
    gui_pixel(x + 11, y + 29, 0xE01010);
}

static void draw_icon_recyclebin(int x, int y) {
    /* Classic metal wastebasket (full with papers if recycle_count() > 0) */
    int full = (recycle_count() > 0);
    if (full) {
        gui_rect(x + 8, y + 3, 7, 6, 0xFFFFFF);
        gui_rect(x + 15, y + 4, 8, 6, 0xFFFFC0);
        gui_hline(x + 9, y + 5, 5, 0xA0A0A0);
        gui_hline(x + 16, y + 6, 5, 0xA0A0A0);
    }
    /* Rim */
    gui_rect(x + 6, y + 7, 20, 3, 0xD0D0D0);
    gui_hline(x + 6, y + 7, 20, 0xFFFFFF);
    gui_hline(x + 6, y + 9, 20, 0x606060);
    /* Basket body */
    gui_rect(x + 8, y + 10, 16, 18, 0xA0A0A0);
    gui_vline(x + 8, y + 10, 18, 0xE0E0E0);
    gui_vline(x + 23, y + 10, 18, 0x404040);
    gui_hline(x + 8, y + 27, 16, 0x404040);
    /* Vertical mesh ribs */
    for (int rx = x + 11; rx <= x + 20; rx += 3) {
        gui_vline(rx, y + 12, 13, 0x606060);
    }
}

static void draw_icon_calc(int x, int y) {
    gui_rect(x + 4, y + 2, 24, 28, 0xC0C0C0);
    gui_hline(x + 4, y + 2, 24, 0xFFFFFF); gui_vline(x + 4, y + 2, 28, 0xFFFFFF);
    gui_hline(x + 4, y + 29, 24, 0x404040); gui_vline(x + 27, y + 2, 28, 0x404040);
    gui_rect(x + 7, y + 5, 18, 7, 0x000000);
    gui_hline(x + 7, y + 5, 18, 0x404040); gui_vline(x + 7, y + 5, 7, 0x404040);
    gui_hline(x + 7, y + 11, 18, 0xFFFFFF); gui_vline(x + 24, y + 5, 7, 0xFFFFFF);
    gui_rect(x + 8, y + 6, 16, 5, 0x203028);
    gui_print("0", x + 19, y + 4, 0x00FF80);
    gui_rect(x + 7, y + 14, 5, 3, 0xD02020);
    gui_pixel(x + 7, y + 14, 0xFFA0A0);
    gui_rect(x + 13, y + 14, 5, 3, 0x808080);
    gui_rect(x + 19, y + 14, 6, 3, 0x000080);
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++) {
            int kx2 = x + 7 + col * 4;
            int ky2 = y + 19 + row * 3;
            gui_rect(kx2, ky2, 3, 2, 0xD0D0D0);
            gui_pixel(kx2, ky2, 0xFFFFFF);
            gui_pixel(kx2 + 2, ky2 + 1, 0x404040);
        }
        int okx = x + 20, oky = y + 19 + row * 3;
        gui_rect(okx, oky, 5, 2, 0x000090);
        gui_pixel(okx, oky, 0x6080FF);
    }
}

static void draw_icon_terminal(int x, int y) {
    gui_rect(x + 3, y + 4, 26, 23, 0xC0C0C0);
    gui_hline(x + 3, y + 4, 26, 0xFFFFFF); gui_vline(x + 3, y + 4, 23, 0xFFFFFF);
    gui_hline(x + 3, y + 26, 26, 0x404040); gui_vline(x + 28, y + 4, 23, 0x404040);
    gui_rect(x + 5, y + 6, 22, 4, 0x000080);
    gui_print("MS", x + 6, y + 4, 0xFFFFFF);
    gui_rect(x + 23, y + 7, 3, 2, 0xC0C0C0);
    gui_rect(x + 5, y + 11, 22, 14, 0x000000);
    gui_print("C:>", x + 7, y + 11, 0x00FF00);
    gui_hline(x + 20, y + 22, 4, 0x00FF00);
}

static void draw_mini_brick(int bx, int by, int bw, int bh) {
    gui_rect(bx, by, bw, bh, 0xC05830);
    gui_hline(bx, by, bw, 0xE89060);
    gui_vline(bx, by, bh, 0xD07840);
    gui_hline(bx, by + bh - 1, bw, 0x883820);
    gui_vline(bx + bw - 1, by, bh, 0x904028);
}

static void draw_icon_brickver(int x, int y) {
    /* Mortar background */
    gui_rect(x + 3, y + 5, 26, 22, 0xB0A090);
    /* Outer border */
    gui_hline(x + 3, y + 5, 26, 0x706050);
    gui_vline(x + 3, y + 5, 22, 0x706050);
    gui_hline(x + 3, y + 26, 26, 0x504030);
    gui_vline(x + 28, y + 5, 22, 0x504030);

    /* Row 0 */
    draw_mini_brick(x + 5, y + 7, 10, 4);
    draw_mini_brick(x + 16, y + 7, 11, 4);

    /* Row 1 (staggered) */
    draw_mini_brick(x + 5, y + 12, 5, 4);
    draw_mini_brick(x + 11, y + 12, 10, 4);
    draw_mini_brick(x + 22, y + 12, 5, 4);

    /* Row 2 */
    draw_mini_brick(x + 5, y + 17, 10, 4);
    draw_mini_brick(x + 16, y + 17, 11, 4);

    /* Row 3 (staggered) */
    draw_mini_brick(x + 5, y + 22, 5, 3);
    draw_mini_brick(x + 11, y + 22, 10, 3);
    draw_mini_brick(x + 22, y + 22, 5, 3);
}

static void draw_icon_welcome(int x, int y) {
    draw_icon_brickver(x, y);
}

static void draw_icon_setup(int x, int y) {
    gui_rect(x + 4, y + 6, 24, 20, 0xC0C0C0);
    gui_hline(x + 4, y + 6, 24, 0xFFFFFF); gui_vline(x + 4, y + 6, 20, 0xFFFFFF);
    gui_hline(x + 4, y + 25, 24, 0x404040); gui_vline(x + 27, y + 6, 20, 0x404040);
    gui_rect(x + 6, y + 8, 20, 10, 0x808080);
    gui_pixel(x + 8, y + 21, 0x00FF00);
    gui_pixel(x + 11, y + 21, 0xFF0000);
    gui_rect(x + 14, y + 14, 12, 10, 0x000080);
    gui_rect(x + 16, y + 16, 8, 6, 0xFFCC00);
}



static void draw_icon_desk_file(int x, int y) {
    gui_rect(x + 4, y + 2, 24, 28, 0xFFFFFF);
    gui_hline(x + 4, y + 2, 18, 0x808080); gui_vline(x + 4, y + 2, 28, 0x808080);
    gui_hline(x + 4, y + 29, 24, 0x404040); gui_vline(x + 27, y + 8, 22, 0x404040);
    /* Folded corner */
    gui_rect(x + 22, y + 2, 6, 6, 0xC0C0C0);
    gui_hline(x + 22, y + 7, 6, 0x404040);
    gui_vline(x + 22, y + 2, 6, 0x404040);
    /* Text lines */
    gui_hline(x + 8, y + 12, 14, 0x000080);
    gui_hline(x + 8, y + 16, 15, 0x606060);
    gui_hline(x + 8, y + 20, 12, 0x606060);
    gui_hline(x + 8, y + 24, 14, 0x606060);
}

static int is_ext_ci(const char* name, const char* ext3) {
    if (!name || !ext3) return 0;
    int len = (int)my_strlen(name);
    if (len < 4 || name[len - 4] != '.') return 0;
    for (int i = 0; i < 3; i++) {
        char a = name[len - 3 + i];
        char b = ext3[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return 0;
    }
    return 1;
}

static void draw_icon_desk_bmp(int x, int y) {
    gui_rect(x + 4, y + 2, 24, 28, 0xFFFFFF);
    gui_hline(x + 4, y + 2, 18, 0x808080); gui_vline(x + 4, y + 2, 28, 0x808080);
    gui_hline(x + 4, y + 29, 24, 0x404040); gui_vline(x + 27, y + 8, 22, 0x404040);
    gui_rect(x + 22, y + 2, 6, 6, 0xC0C0C0);
    gui_hline(x + 22, y + 7, 6, 0x404040);
    gui_vline(x + 22, y + 2, 6, 0x404040);
    /* Picture frame */
    gui_rect(x + 7, y + 10, 18, 16, 0x80D0FF);
    gui_hline(x + 7, y + 10, 18, 0x404040); gui_vline(x + 7, y + 10, 16, 0x404040);
    gui_hline(x + 7, y + 25, 18, 0x404040); gui_vline(x + 24, y + 10, 16, 0x404040);
    /* Sun & green hills */
    gui_rect(x + 19, y + 12, 3, 3, 0xFFFF00);
    gui_rect(x + 8, y + 20, 16, 5, 0x00A000);
    gui_rect(x + 10, y + 17, 6, 3, 0x008000);
    gui_rect(x + 17, y + 18, 5, 2, 0x008000);
}

static void draw_icon_desk_bin(int x, int y) {
    gui_rect(x + 4, y + 2, 24, 28, 0xE0E0E0);
    gui_hline(x + 4, y + 2, 18, 0x808080); gui_vline(x + 4, y + 2, 28, 0x808080);
    gui_hline(x + 4, y + 29, 24, 0x404040); gui_vline(x + 27, y + 8, 22, 0x404040);
    gui_rect(x + 22, y + 2, 6, 6, 0xA0A0A0);
    gui_hline(x + 22, y + 7, 6, 0x404040);
    gui_vline(x + 22, y + 2, 6, 0x404040);
    gui_rect(x + 9, y + 12, 14, 12, 0x000080);
    gui_rect(x + 12, y + 15, 8, 6, 0x00C0FF);
}

void user_ensure_dirs(int* out_desk, int* out_docs, int* out_pics) {
    int usr = fat_find_dir_in(0, "USR");
    if (usr <= 0) usr = fat_mkdir_in(0, "USR");
    char uname[12];
    const char* src = user_name[0] ? user_name : "User";
    int ui = 0;
    for (int i = 0; src[i] && ui < 8; i++) {
        char c = src[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            uname[ui++] = c;
        }
    }
    if (ui == 0) { uname[0] = 'U'; uname[1] = 'S'; uname[2] = 'E'; uname[3] = 'R'; ui = 4; }
    uname[ui] = 0;

    int udir = (usr > 0) ? fat_find_dir_in(usr, uname) : 0;
    if (usr > 0 && udir <= 0) udir = fat_mkdir_in(usr, uname);

    int desk = 0, docs = 0, pics = 0;
    if (udir > 0) {
        desk = fat_find_dir_in(udir, "DESKTOP");
        if (desk <= 0) desk = fat_mkdir_in(udir, "DESKTOP");
        docs = fat_find_dir_in(udir, "DOCUMENTS");
        if (docs <= 0) docs = fat_mkdir_in(udir, "DOCUMENTS");
        pics = fat_find_dir_in(udir, "PICTURES");
        if (pics <= 0) pics = fat_mkdir_in(udir, "PICTURES");
    }
    if (out_desk) *out_desk = desk;
    if (out_docs) *out_docs = docs;
    if (out_pics) *out_pics = pics;
}

static void draw_icon_desk_folder(int x, int y) {
    gui_rect(x + 3, y + 4, 12, 4, 0xD0A000);
    gui_hline(x + 3, y + 4, 12, 0xFFE880);
    gui_rect(x + 2, y + 8, 28, 20, 0xFFD040);
    gui_hline(x + 2, y + 8, 28, 0xFFF0A0);
    gui_vline(x + 2, y + 8, 20, 0xFFF0A0);
    gui_hline(x + 2, y + 27, 28, 0x805800);
    gui_vline(x + 29, y + 8, 20, 0x805800);
}

static void draw_shortcut_badge(int x, int y) {
    int bx = x + 2, by = y + 22;
    gui_rect(bx, by, 10, 10, 0xFFFFFF);
    gui_hline(bx, by, 10, 0x404040); gui_vline(bx, by, 10, 0x404040);
    gui_hline(bx, by + 9, 10, 0x404040); gui_vline(bx + 9, by, 10, 0x404040);
    /* Little black arrow pointing up-right */
    gui_pixel(bx + 3, by + 6, 0x000000);
    gui_pixel(bx + 4, by + 5, 0x000000);
    gui_pixel(bx + 5, by + 4, 0x000000);
    gui_pixel(bx + 6, by + 3, 0x000000);
    gui_hline(bx + 4, by + 3, 3, 0x000000);
    gui_vline(bx + 6, by + 3, 3, 0x000000);
}

#define DESK_GRID_X0 24
#define DESK_GRID_Y0 20
#define DESK_GRID_DX 86
#define DESK_GRID_DY 85

static int desktop_slot_occupied(int gx, int gy, int skip_idx) {
    extern int iso_boot_mode;
    for (int i = 0; i < num_desk_icons; i++) {
        if (i == skip_idx) continue;
        struct DesktopIcon* d = &desk_icons[i];
        if (d->kind == DESK_APP && d->app_id == APP_SETUP && !iso_boot_mode) continue;
        int dx = d->x - gx; if (dx < 0) dx = -dx;
        int dy = d->y - gy; if (dy < 0) dy = -dy;
        if (dx < DESK_GRID_DX / 2 && dy < DESK_GRID_DY / 2) return 1;
    }
    return 0;
}

static void desktop_snap_free_slot(int want_x, int want_y, int skip_idx, int* out_x, int* out_y) {
    int max_cols = (fw - DESK_GRID_X0 - 48) / DESK_GRID_DX + 1;
    int max_rows = (fh - TASKBAR_H - DESK_GRID_Y0 - 60) / DESK_GRID_DY + 1;
    if (max_cols < 1) max_cols = 1;
    if (max_rows < 1) max_rows = 1;

    int col = (want_x - DESK_GRID_X0 + DESK_GRID_DX / 2) / DESK_GRID_DX;
    int row = (want_y - DESK_GRID_Y0 + DESK_GRID_DY / 2) / DESK_GRID_DY;
    if (col < 0) col = 0;
    if (col >= max_cols) col = max_cols - 1;
    if (row < 0) row = 0;
    if (row >= max_rows) row = max_rows - 1;

    int best_x = DESK_GRID_X0 + col * DESK_GRID_DX;
    int best_y = DESK_GRID_Y0 + row * DESK_GRID_DY;
    if (!desktop_slot_occupied(best_x, best_y, skip_idx)) {
        *out_x = best_x;
        *out_y = best_y;
        return;
    }

    int best_dist = 0x7FFFFFFF;
    for (int c = 0; c < max_cols; c++) {
        for (int r = 0; r < max_rows; r++) {
            int gx = DESK_GRID_X0 + c * DESK_GRID_DX;
            int gy = DESK_GRID_Y0 + r * DESK_GRID_DY;
            if (desktop_slot_occupied(gx, gy, skip_idx)) continue;
            int dc = c - col; if (dc < 0) dc = -dc;
            int dr = r - row; if (dr < 0) dr = -dr;
            int dist = dc * dc + dr * dr;
            if (dist < best_dist) {
                best_dist = dist;
                best_x = gx;
                best_y = gy;
            }
        }
    }
    *out_x = best_x;
    *out_y = best_y;
}

static int desktop_add_icon(int x, int y, int kind, int app_id, const char* label, const char* target, int dir_clust) {
    if (num_desk_icons >= MAX_DESK_ICONS) return -1;
    int gx = x, gy = y;
    desktop_snap_free_slot(x, y, -1, &gx, &gy);
    struct DesktopIcon* d = &desk_icons[num_desk_icons];
    d->x = gx;
    d->y = gy;
    d->kind = kind;
    d->app_id = app_id;
    my_strcpy(d->label, label);
    my_strcpy(d->target, target ? target : "");
    d->dir_clust = dir_clust;
    d->locked = 0;
    return num_desk_icons++;
}

static void desktop_remove_icon_only(int idx) {
    if (idx < 0 || idx >= num_desk_icons) return;
    for (int i = idx; i < num_desk_icons - 1; i++) {
        desk_icons[i] = desk_icons[i + 1];
    }
    num_desk_icons--;
    if (desk_sel == idx) desk_sel = -1;
    else if (desk_sel > idx) desk_sel--;
}

static void desktop_delete_icon(int idx) {
    if (idx < 0 || idx >= num_desk_icons) return;
    struct DesktopIcon* d = &desk_icons[idx];
    if (d->locked) return;
    if ((d->kind == DESK_FILE || d->kind == DESK_FOLDER) && d->target[0]) {
        if (d->kind == DESK_FILE) {
            recycle_move_to_bin(d->dir_clust, d->target);
        } else {
            fat_delete_in(d->dir_clust, d->target);
        }
    }
    for (int i = idx; i < num_desk_icons - 1; i++) {
        desk_icons[i] = desk_icons[i + 1];
    }
    num_desk_icons--;
    if (desk_sel == idx) desk_sel = -1;
    else if (desk_sel > idx) desk_sel--;
}

static void desktop_open_icon(int idx) {
    if (idx < 0 || idx >= num_desk_icons) return;
    struct DesktopIcon* d = &desk_icons[idx];
    if (d->kind == DESK_FILE || (d->kind == DESK_SHORTCUT && d->target[0])) {
        if (d->app_id == APP_EXPLORER) {
            int cl = fat_find_dir_in(d->dir_clust, d->target);
            open_app(APP_EXPLORER);
            int ex = win_find(APP_EXPLORER);
            if (ex >= 0 && cl > 0) {
                wins[ex].app_state = 1;
                explorer_reset_root();
                explorer_enter_dir(cl, d->target);
            }
        } else if (is_ext_ci(d->target, "BMP")) {
            open_bmp_viewer_at(d->target, d->dir_clust);
        } else {
            open_file_in_notepad_at(d->target, d->dir_clust);
        }
    } else if (d->kind == DESK_FOLDER) {
        int cl = fat_find_dir_in(d->dir_clust, d->target);
        open_app(APP_EXPLORER);
        int ex = win_find(APP_EXPLORER);
        if (ex >= 0 && cl > 0) {
            wins[ex].app_state = 1;
            explorer_reset_root();
            explorer_enter_dir(cl, d->target);
        }
    } else {
        open_app(d->app_id);
    }
}

void desktop_add_file_icon(const char* name, int dir_clust) {
    if (!name || !name[0]) return;
    for (int i = 0; i < num_desk_icons; i++) {
        if ((desk_icons[i].kind == DESK_FILE || desk_icons[i].kind == DESK_SHORTCUT) &&
            desk_icons[i].dir_clust == dir_clust && my_strcmp(desk_icons[i].target, name) == 0) {
            return;
        }
    }
    int sx = 200 + (num_desk_icons % 5) * 86;
    int sy = 20 + (num_desk_icons / 5) * 85;
    int is_img = is_ext_ci(name, "BMP") || is_ext_ci(name, "PNG") || is_ext_ci(name, "JPG") || is_ext_ci(name, "JPEG");
    desktop_add_icon(sx, sy, DESK_FILE, is_img ? APP_BMPVIEW : APP_NOTEPAD, name, name, dir_clust);
}

static void desktop_start_rename(int idx) {
    if (idx < 0 || idx >= num_desk_icons) return;
    if (desk_icons[idx].locked) return;
    my_strcpy(desk_ren_buf, desk_icons[idx].label);
    desk_ren_len = (int)my_strlen(desk_ren_buf);
    desk_renaming = idx;
    desk_sel = idx;
}

static void desktop_commit_rename(void) {
    if (desk_renaming < 0 || desk_renaming >= num_desk_icons) { desk_renaming = -1; return; }
    struct DesktopIcon* d = &desk_icons[desk_renaming];
    if (desk_ren_buf[0]) {
        if (d->kind == DESK_FILE || d->kind == DESK_FOLDER) {
            if (fat_rename_in(d->dir_clust, d->target, desk_ren_buf) == 0) {
                my_strcpy(d->target, desk_ren_buf);
                my_strcpy(d->label, desk_ren_buf);
            }
        } else {
            my_strcpy(d->label, desk_ren_buf);
        }
    }
    desk_renaming = -1;
}

static void desktop_create_new_file(int x, int y) {
    int d_cl = 0;
    user_ensure_dirs(&d_cl, 0, 0);
    if (d_cl < 0) d_cl = 0;
    char nm[16];
    for (int n = 1; n <= 99; n++) {
        char nb[8]; itoa(nb, (u32)n);
        my_strcpy(nm, "NOTE"); my_strcat(nm, nb); my_strcat(nm, ".TXT");
        if (!fat_exists_in(d_cl, nm)) break;
    }
    const char* init_txt = "";
    if (fat_write_file_in(d_cl, nm, (const u8*)init_txt, 0) == 0) {
        fat_flush_to_hdd();
        int idx = desktop_add_icon(x, y, DESK_FILE, APP_NOTEPAD, nm, nm, d_cl);
        if (idx >= 0) desktop_start_rename(idx);
    }
}

static void desktop_create_new_folder(int x, int y) {
    int d_cl = 0;
    user_ensure_dirs(&d_cl, 0, 0);
    if (d_cl < 0) d_cl = 0;
    char nm[16];
    for (int n = 1; n <= 99; n++) {
        char nb[8]; itoa(nb, (u32)n);
        my_strcpy(nm, "DIR"); my_strcat(nm, nb);
        if (!fat_exists_in(d_cl, nm)) break;
    }
    if (fat_mkdir_in(d_cl, nm) > 0) {
        int idx = desktop_add_icon(x, y, DESK_FOLDER, APP_EXPLORER, nm, nm, d_cl);
        if (idx >= 0) desktop_start_rename(idx);
    }
}

static void desktop_create_new_shortcut(int x, int y) {
    static int sc_seq = 0;
    const int apps[4] = { APP_TERMINAL, APP_NOTEPAD, APP_CALC, APP_PAINT };
    const char* lbls[4] = { "Terminal Link", "Notepad Link", "Calc Link", "Paint Link" };
    int idx = sc_seq % 4;
    sc_seq++;
    int added = desktop_add_icon(x, y, DESK_SHORTCUT, apps[idx], lbls[idx], "", 0);
    if (added >= 0) desktop_start_rename(added);
}

void draw_desk_icons(void) {
    extern int iso_boot_mode;
    for (int i = 0; i < num_desk_icons; i++) {
        struct DesktopIcon* d = &desk_icons[i];

        /* Hide Setup icon when running from installed HDD (not Live CD) */
        if (d->kind == DESK_APP && d->app_id == APP_SETUP && !iso_boot_mode) continue;

        int x = d->x, y = d->y;

        if (d->kind == DESK_FILE || (d->kind == DESK_SHORTCUT && d->target[0] && d->app_id != APP_EXPLORER)) {
            if (is_ext_ci(d->target, "BMP") || is_ext_ci(d->target, "PNG") ||
                is_ext_ci(d->target, "JPG") || is_ext_ci(d->target, "JPEG")) draw_icon_desk_bmp(x, y);
            else if (is_ext_ci(d->target, "BIN")) draw_icon_desk_bin(x, y);
            else draw_icon_desk_file(x, y);
        } else if (d->kind == DESK_FOLDER) {
            draw_icon_desk_folder(x, y);
        } else if (d->app_id == APP_EXPLORER) {
            if (d->kind == DESK_SHORTCUT && d->target[0]) draw_icon_desk_folder(x, y);
            else draw_icon_my_computer(x, y);
        } else if (d->app_id == APP_CTRLPANEL) {
            draw_icon_ctrlpanel(x, y);
        } else if (d->app_id == APP_SETUP) {
            draw_icon_setup(x, y);
        } else if (d->app_id == APP_NOTEPAD) {
            draw_icon_notepad(x, y);
        } else if (d->app_id == APP_PAINT) {
            draw_icon_paint(x, y);
        } else if (d->app_id == APP_CALC) {
            draw_icon_calc(x, y);
        } else if (d->app_id == APP_TERMINAL) {
            draw_icon_terminal(x, y);
        } else if (d->app_id == APP_BRICKVER) {
            draw_icon_brickver(x, y);
        } else if (d->app_id == APP_RECYCLEBIN) {
            draw_icon_recyclebin(x, y);
        } else {
            draw_icon_welcome(x, y);
        }
        if (d->kind == DESK_SHORTCUT) {
            draw_shortcut_badge(x, y);
        }
        if (desk_renaming == i) {
            int rw = 76, rh = 16;
            int rx = x + 18 - rw / 2;
            if (rx < 2) rx = 2;
            if (rx + rw > fw - 2) rx = fw - rw - 2;
            int ry = y + 36;
            gui_rect(rx, ry, rw, rh, 0xFFFFFF);
            gui_hline(rx, ry, rw, 0x000000); gui_vline(rx, ry, rh, 0x000000);
            gui_hline(rx, ry + rh - 1, rw, 0x000000); gui_vline(rx + rw - 1, ry, rh, 0x000000);
            gui_print_clipped(desk_ren_buf, rx + 3, ry + 1, 0x000000, rx + rw - 3);
            if ((ticks / 35) & 1) {
                int cx_r = rx + 3 + gui_str_width(desk_ren_buf);
                if (cx_r < rx + rw - 2) gui_vline(cx_r, ry + 2, 12, 0x000000);
            }
        } else {
            draw_desk_label(d->label, x + 18, y + 36, desk_sel == i);
        }
    }
}

static int start_menu = 0;
static int vol_popup_open = 0;
static int alttab_open = 0;
static int alttab_idx = 0;
static int cal_popup_open = 0;
static int cal_view_month = 0;
static int cal_view_year = 0;

static int cal_is_leap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}
static int cal_days_in_month(int m, int y) {
    static const int dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m == 2 && cal_is_leap(y)) return 29;
    return (m >= 1 && m <= 12) ? dm[m - 1] : 30;
}
/* Sakamoto's algorithm: 0 = Sunday .. 6 = Saturday */
static int cal_day_of_week(int d, int m, int y) {
    static const int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m - 1] + d) % 7;
}
static const char* menu_items[] = {
    "Paint",
    "Notepad",
    "Calculator",
    "Task Manager",
    "Terminal",
    "My Computer",
    "Control Panel",
    "Media Player",
    "DOOM",
    "Recycle Bin",
    "Setup",
    "About BrickOS",
    "Run... (B+R)",
    "----------",
    "Log Off",
    "Restart",
    "Shut Down"
};
#define MENU_N 17
#define MENU_IH 18

void draw_taskbar(void) {
    int ty = fh - TASKBAR_H;
    gui_rect(0, ty, fw, TASKBAR_H, 0xC0C0C0);
    gui_hline(0, ty, fw, 0xFFFFFF);
    gui_hline(0, ty + 1, fw, 0xDFDFDF);
    gui_hline(0, fh - 1, fw, 0x808080);

    int sbp = (start_menu || (mouse_btn && mouse_x > 2 && mouse_x < 72 && mouse_y > ty + 2));
    gui_btn(2, ty + 2, 68, TASKBAR_H - 4, "Start", sbp);

    char rtc_time[10];
    get_rtc_time(rtc_time);
    int ul = gui_str_width(rtc_time);
    int tray_w = ul + 36;
    int tray_x = fw - tray_w - 4;
    gui_rect(tray_x, ty + 3, tray_w, TASKBAR_H - 6, 0xC0C0C0);
    gui_hline(tray_x, ty + 3, tray_w, 0x808080); gui_vline(tray_x, ty + 3, TASKBAR_H - 6, 0x808080);
    gui_hline(tray_x, ty + TASKBAR_H - 4, tray_w, 0xFFFFFF); gui_vline(fw - 5, ty + 3, TASKBAR_H - 6, 0xFFFFFF);

    /* Speaker icon in tray (16x16 area at tray_x + 4) */
    {
        int sx = tray_x + 5, sy = ty + 5;
        /* Speaker body + cone */
        gui_rect(sx + 1, sy + 5, 3, 6, 0x202020);
        gui_vline(sx + 4, sy + 4, 8, 0x202020);
        gui_vline(sx + 5, sy + 3, 10, 0x202020);
        gui_vline(sx + 6, sy + 2, 12, 0x202020);
        gui_vline(sx + 7, sy + 2, 12, 0x404040);
        if (!sound_is_available() || sound_is_muted()) {
            /* Red slash across speaker (no audio / muted) */
            for (int k = 0; k < 14; k++) {
                gui_pixel(sx + k, sy + 1 + k, 0xCC0000);
                gui_pixel(sx + k + 1, sy + 1 + k, 0xCC0000);
            }
        } else {
            /* Blue sound waves */
            gui_vline(sx + 9, sy + 5, 6, 0x0040C0);
            gui_pixel(sx + 11, sy + 4, 0x0040C0);
            gui_vline(sx + 12, sy + 5, 6, 0x0040C0);
            gui_pixel(sx + 11, sy + 11, 0x0040C0);
        }
    }

    gui_print(rtc_time, tray_x + 24, ty + 5, 0x000000);

    int bx = 74, btn_w = 115;
    for (int i = 0; i < nwins; i++) {
        if (bx + btn_w > fw - tray_w - 10) break;
        int foc = (i == nwins - 1);
        int is_min = wins[i].minimized;
        u32 bbg = is_min ? 0xA8A8A8 : (foc ? 0xA0A0A0 : 0xC0C0C0);
        gui_rect(bx, ty + 3, btn_w - 4, TASKBAR_H - 6, bbg);
        if (foc || is_min) {
            gui_hline(bx, ty + 3, btn_w - 4, 0x808080); gui_vline(bx, ty + 3, TASKBAR_H - 6, 0x808080);
            gui_hline(bx, ty + TASKBAR_H - 4, btn_w - 4, 0xFFFFFF); gui_vline(bx + btn_w - 5, ty + 3, TASKBAR_H - 6, 0xFFFFFF);
        } else {
            gui_hline(bx, ty + 3, btn_w - 4, 0xFFFFFF); gui_vline(bx, ty + 3, TASKBAR_H - 6, 0xFFFFFF);
            gui_hline(bx, ty + TASKBAR_H - 4, btn_w - 4, 0x808080); gui_vline(bx + btn_w - 5, ty + 3, TASKBAR_H - 6, 0x808080);
        }
        char tb[20];
        int tl = 0;
        while (wins[i].title[tl] && tl < 18) { tb[tl] = wins[i].title[tl]; tl++; }
        tb[tl] = 0;
        int max_tw = btn_w - 12;
        while (tl > 3 && gui_str_width(tb) > max_tw) { tb[--tl] = 0; }
        int tw = gui_str_width(tb);
        int tx_pos = bx + (btn_w - 4 - tw) / 2;
        int ty_pos = ty + 3 + (TASKBAR_H - 6 - ((font_loaded && sys_font) ? sys_font->height : 16)) / 2;
        gui_print(tb, tx_pos, ty_pos, 0x000000);
        bx += btn_w;
    }

    if (doom_is_running() && bx + btn_w <= fw - tray_w - 10) {
        gui_rect(bx, ty + 3, btn_w - 4, TASKBAR_H - 6, 0xC0C0C0);
        gui_hline(bx, ty + 3, btn_w - 4, 0xFFFFFF); gui_vline(bx, ty + 3, TASKBAR_H - 6, 0xFFFFFF);
        gui_hline(bx, ty + TASKBAR_H - 4, btn_w - 4, 0x808080); gui_vline(bx + btn_w - 5, ty + 3, TASKBAR_H - 6, 0x808080);
        int tw = gui_str_width("DOOM");
        int tx_pos = bx + (btn_w - 4 - tw) / 2;
        int ty_pos = ty + 3 + (TASKBAR_H - 6 - ((font_loaded && sys_font) ? sys_font->height : 16)) / 2;
        gui_print("DOOM", tx_pos, ty_pos, 0x800000);
        bx += btn_w;
    }

    if (start_menu) {
        int mh = MENU_N * MENU_IH + 6, mw = 146, mmx = 2, mmy = ty - mh;
        gui_rect(mmx, mmy, mw, mh, 0xC0C0C0);
        gui_hline(mmx, mmy, mw, 0xFFFFFF); gui_vline(mmx, mmy, mh, 0xFFFFFF);
        gui_vline(mmx + mw - 1, mmy, mh, 0x808080); gui_hline(mmx, mmy + mh - 1, mw, 0x808080);

        gui_rect(mmx + 2, mmy + 2, 18, mh - 4, 0x000080);

        for (int i = 0; i < MENU_N; i++) {
            int iy = mmy + 3 + i * MENU_IH;
            int hov = (mouse_x >= mmx + 20 && mouse_x < mmx + mw - 2 && mouse_y >= iy && mouse_y < iy + MENU_IH);
            if (hov && menu_items[i][0] != '-') {
                gui_rect(mmx + 20, iy, mw - 22, MENU_IH, 0x000080);
            }
            if (menu_items[i][0] == '-') {
                gui_hline(mmx + 20, iy + MENU_IH / 2, mw - 22, 0x808080);
            } else {
                gui_print(menu_items[i], mmx + 24, iy + 1, (hov ? 0xFFFFFF : 0x000000));
            }
        }
    }

    if (vol_popup_open) {
        int vw = 68, vh = 152;
        int vx = fw - vw - 6;
        int vy = ty - vh - 2;
        gui_rect(vx, vy, vw, vh, 0xC0C0C0);
        gui_hline(vx, vy, vw, 0xFFFFFF); gui_vline(vx, vy, vh, 0xFFFFFF);
        gui_hline(vx, vy + vh - 1, vw, 0x404040); gui_vline(vx + vw - 1, vy, vh, 0x404040);

        int vol = sound_get_volume();
        char vbuf[8];
        itoa(vbuf, (u32)vol);
        my_strcat(vbuf, "%");
        int tw = gui_str_width(vbuf);
        gui_print(vbuf, vx + (vw - tw) / 2, vy + 6, 0x000000);

        /* Vertical slider track: y = vy+26 .. vy+114 (height 88) */
        int tx = vx + vw / 2 - 2, ty0 = vy + 26, th = 88;
        gui_rect(tx, ty0, 4, th, 0x808080);
        gui_hline(tx, ty0, 4, 0x404040); gui_vline(tx, ty0, th, 0x404040);
        gui_hline(tx, ty0 + th - 1, 4, 0xFFFFFF); gui_vline(tx + 3, ty0, th, 0xFFFFFF);

        /* Filled blue level */
        int fill_h = (vol * th) / 100;
        if (fill_h > 0 && !sound_is_muted()) {
            gui_rect(tx + 1, ty0 + th - fill_h, 2, fill_h, 0x0000A0);
        }

        /* Slider thumb */
        int thumb_y = ty0 + th - fill_h - 4;
        if (thumb_y < ty0 - 2) thumb_y = ty0 - 2;
        if (thumb_y > ty0 + th - 6) thumb_y = ty0 + th - 6;
        gui_rect(vx + 20, thumb_y, 28, 8, 0xD4D0C8);
        gui_hline(vx + 20, thumb_y, 28, 0xFFFFFF); gui_vline(vx + 20, thumb_y, 8, 0xFFFFFF);
        gui_hline(vx + 20, thumb_y + 7, 28, 0x404040); gui_vline(vx + 47, thumb_y, 8, 0x404040);

        /* Mute / Unmute button */
        gui_btn(vx + 8, vy + 122, vw - 16, 22, sound_is_muted() ? "Unmute" : "Mute", 0);
    }

    if (cal_popup_open) {
        int cur_d = 1, cur_m = 1, cur_y = 2026;
        get_rtc_date(&cur_d, &cur_m, &cur_y);
        if (cal_view_month < 1 || cal_view_month > 12) {
            cal_view_month = cur_m;
            cal_view_year = cur_y;
        }

        int cw = 268, ch = 210;
        int cx = fw - cw - 6;
        int cy = ty - ch - 2;
        gui_rect(cx, cy, cw, ch, 0xFFFFFF);
        gui_hline(cx, cy, cw, 0x808080); gui_vline(cx, cy, ch, 0x808080);
        gui_hline(cx, cy + ch - 1, cw, 0x404040); gui_vline(cx + cw - 1, cy, ch, 0x404040);

        /* Blue header with full date & live clock */
        gui_rect(cx + 1, cy + 1, cw - 2, 42, 0x1A5296);
        static const char* dnames[7] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
        static const char* mnames[12] = {"January","February","March","April","May","June","July","August","September","October","November","December"};
        int dow_today = cal_day_of_week(cur_d, cur_m, cur_y);
        char hdr[48], dbuf[8], ybuf[8];
        my_strcpy(hdr, dnames[dow_today]);
        my_strcat(hdr, ", ");
        itoa(dbuf, (u32)cur_d);
        my_strcat(hdr, dbuf);
        my_strcat(hdr, " ");
        my_strcat(hdr, mnames[cur_m - 1]);
        my_strcat(hdr, " ");
        itoa(ybuf, (u32)cur_y);
        my_strcat(hdr, ybuf);
        gui_print(hdr, cx + 10, cy + 6, 0xFFFFFF);
        int rtw = gui_str_width(rtc_time);
        gui_print(rtc_time, cx + cw - rtw - 10, cy + 24, 0xFFFFFF);

        /* Month navigation bar */
        gui_rect(cx + 1, cy + 43, cw - 2, 24, 0xE8F0FA);
        gui_print("<", cx + 12, cy + 47, 0x000000);
        gui_print(">", cx + cw - 20, cy + 47, 0x000000);
        char my_str[32];
        my_strcpy(my_str, mnames[cal_view_month - 1]);
        my_strcat(my_str, " ");
        itoa(ybuf, (u32)cal_view_year);
        my_strcat(my_str, ybuf);
        int myw = gui_str_width(my_str);
        gui_print(my_str, cx + (cw - myw) / 2, cy + 47, 0x000000);

        /* Day-of-week headers */
        static const char* wdays[7] = {"Su","Mo","Tu","We","Th","Fr","Sa"};
        int gx = cx + 14, gy = cy + 72, col_w = 34, row_h = 20;
        for (int c = 0; c < 7; c++) {
            gui_print(wdays[c], gx + c * col_w + 4, gy, 0x707070);
        }

        /* Calendar days grid (clean numbers, no extra suffixes) */
        int first_dow = cal_day_of_week(1, cal_view_month, cal_view_year);
        int dim = cal_days_in_month(cal_view_month, cal_view_year);
        for (int d = 1; d <= dim; d++) {
            int cell = first_dow + (d - 1);
            int r = cell / 7;
            int c = cell % 7;
            int dx = gx + c * col_w;
            int dy = gy + 20 + r * row_h;
            int is_today = (d == cur_d && cal_view_month == cur_m && cal_view_year == cur_y);
            if (is_today) {
                gui_rect(dx, dy - 1, col_w - 4, row_h - 2, 0x1A5296);
            }
            itoa(dbuf, (u32)d);
            gui_print(dbuf, dx + 4, dy, is_today ? 0xFFFFFF : 0x000000);
        }
    }
}

static int emoji_picker_open = 0;
static int emoji_picker_x = 240, emoji_picker_y = 180;
#define EMOJI_COLS 6
#define EMOJI_CELL 32
#define EMOJI_PW (EMOJI_COLS * EMOJI_CELL + 12)
#define EMOJI_PH (20 + 4 * EMOJI_CELL + 24)

static void draw_emoji_picker(void) {
    if (!emoji_picker_open) return;
    int px = emoji_picker_x, py = emoji_picker_y;
    if (px + EMOJI_PW > fw) px = fw - EMOJI_PW - 4;
    if (py + EMOJI_PH > fh - TASKBAR_H) py = fh - TASKBAR_H - EMOJI_PH - 4;
    if (px < 4) px = 4;
    if (py < 4) py = 4;
    emoji_picker_x = px; emoji_picker_y = py;

    gui_rect(px, py, EMOJI_PW, EMOJI_PH, 0xC0C0C0);
    gui_hline(px, py, EMOJI_PW, 0xFFFFFF); gui_vline(px, py, EMOJI_PH, 0xFFFFFF);
    gui_hline(px, py + EMOJI_PH - 1, EMOJI_PW, 0x000000); gui_vline(px + EMOJI_PW - 1, py, EMOJI_PH, 0x000000);

    /* Titlebar */
    gui_rect(px + 2, py + 2, EMOJI_PW - 4, 18, 0x000080);
    gui_print("Emoji (Ctrl+.)", px + 6, py + 4, 0xFFFFFF);
    gui_btn(px + EMOJI_PW - 18, py + 4, 14, 14, "X", 0);

    /* Grid */
    int gx0 = px + 6, gy0 = py + 22;
    gui_rect(gx0 - 1, gy0 - 1, EMOJI_COLS * EMOJI_CELL + 2, 4 * EMOJI_CELL + 2, 0xFFFFFF);
    int cnt = gui_emoji_count();
    int hov = -1;
    for (int i = 0; i < cnt; i++) {
        int col = i % EMOJI_COLS;
        int row = i / EMOJI_COLS;
        int cx = gx0 + col * EMOJI_CELL;
        int cy = gy0 + row * EMOJI_CELL;
        if (mouse_x >= cx && mouse_x < cx + EMOJI_CELL && mouse_y >= cy && mouse_y < cy + EMOJI_CELL) {
            hov = i;
            gui_rect(cx, cy, EMOJI_CELL, EMOJI_CELL, 0xCCE8FF);
        }
        gui_draw_emoji24(i, cx + 4, cy + 4);
    }

    /* Footer with hovered emoji name */
    gui_rect(px + 4, py + EMOJI_PH - 20, EMOJI_PW - 8, 16, 0xD4D0C8);
    if (hov >= 0) {
        gui_print_clipped(gui_emoji_name(hov), px + 8, py + EMOJI_PH - 19, 0x000000, px + EMOJI_PW - 8);
    } else {
        gui_print("Click an emoji to insert", px + 8, py + EMOJI_PH - 19, 0x505050);
    }
}

void dispatch_key(char c) {
    if (c == KEY_EMOJI_PICKER) {
        emoji_picker_open = !emoji_picker_open;
        if (emoji_picker_open) {
            if (nwins > 0 && wins[nwins - 1].visible && !wins[nwins - 1].minimized) {
                emoji_picker_x = wins[nwins - 1].x + 20;
                emoji_picker_y = wins[nwins - 1].y + 40;
            } else {
                emoji_picker_x = (fw - EMOJI_PW) / 2;
                emoji_picker_y = (fh - EMOJI_PH) / 2;
            }
        }
        return;
    }
    if (emoji_picker_open && c == 27) {
        emoji_picker_open = 0;
        return;
    }

    /* Global shortcuts B+R (Run), B+T (Task Manager), B+C (Control Panel)
       Only active when no text input window is focused */
    int text_focused = 0;
    if (nwins > 0 && wins[nwins - 1].visible && !wins[nwins - 1].minimized) {
        int aid = wins[nwins - 1].app_id;
        if (aid == APP_RUN || aid == APP_NOTEPAD || aid == APP_TERMINAL || aid == APP_SETUP || aid == APP_SETUP_WARN || aid == APP_RES_CONFIRM || aid == APP_SAVEAS) {
            text_focused = 1;
        }
    }

    static char last_k = 0;
    if (!text_focused) {
        if ((last_k == 'b' || last_k == 'B') && (c == 'r' || c == 'R')) {
            open_app(APP_RUN);
            last_k = 0;
            return;
        }
        if ((last_k == 'b' || last_k == 'B') && (c == 't' || c == 'T')) {
            open_app(APP_TASKMGR);
            last_k = 0;
            return;
        }
        if ((last_k == 'b' || last_k == 'B') && (c == 'c' || c == 'C')) {
            open_app(APP_CTRLPANEL);
            last_k = 0;
            return;
        }
        last_k = c;
    } else {
        last_k = 0;
    }

    if (desk_renaming >= 0) {
        if (c == '\n') {
            desktop_commit_rename();
        } else if (c == 27) {
            desk_renaming = -1;
        } else if (c == '\b') {
            if (desk_ren_len > 0) desk_ren_buf[--desk_ren_len] = 0;
        } else if (is_brick_printable((u8)c)) {
            int max_l = (desk_icons[desk_renaming].kind == DESK_SHORTCUT && !desk_icons[desk_renaming].target[0]) ? 20 : 42;
            if (desk_ren_len < max_l) {
                desk_ren_buf[desk_ren_len++] = c;
                desk_ren_buf[desk_ren_len] = 0;
            }
        }
        return;
    }

    if ((c == 127 || c == 0x7F) && desk_sel >= 0) {
        desktop_delete_icon(desk_sel);
        return;
    }

    for (int i = nwins - 1; i >= 0; i--) {
        if (!wins[i].visible || wins[i].minimized) continue;
        switch (wins[i].app_id) {
            case APP_SETUP:     setup_key(c); return;
            case APP_SETUP_WARN: setup_warn_key(c); return;
            case APP_RES_CONFIRM: res_confirm_key(c); return;
            case APP_RUN:      run_key(c); return;
            case APP_SAVEAS:   saveas_key(c); return;
            case APP_NOTEPAD:  notepad_key(c, &wins[i]); note_active = 1; return;
            case APP_TERMINAL: terminal_key(c); term_active = 1; return;
            case APP_CALC:     calc_key(c); calc_active = 1; return;
            case APP_TASKMGR:  taskmgr_key(c); return;
            case APP_EXPLORER: explorer_key(c, &wins[i]); return;
            default: continue; /* no key handler — try next window below */
        }
    }
}

#define CTX_NONE     0
#define CTX_DESKTOP  1
#define CTX_ICON     2
#define CTX_FILE     3
#define CTX_NOTE     4

static int ctx_open = 0;
static int ctx_type = CTX_NONE;
static int ctx_x = 0, ctx_y = 0;
static int ctx_target = -1;
static char ctx_file[48] = "";
static int ctx_item_count = 0;
static char ctx_items[12][24];
static int ctx_file_idx = -1;

/* File clipboard */
static char clip_name[14] = "";
static int  clip_cut  = 0;
static int  clip_src_dir = 0;
static u8   clip_data[65536];
static u32  clip_size = 0;

void file_delete(const char* nm) {
    if (recycle_move_to_bin(expl_dir_clust, nm) != 0) {
        fat_delete_in(expl_dir_clust, nm);
    }
}

void clipboard_copy_file(const char* nm, int is_cut) {
    int sz = fat_read_file_in(expl_dir_clust, nm, clip_data, (int)sizeof(clip_data));
    if (sz > 0) {
        clip_size = (u32)sz;
        my_strcpy(clip_name, nm);
        clip_cut = is_cut;
        clip_src_dir = expl_dir_clust;
    }
}

int clipboard_paste_file(void) {
    if (!clip_name[0] || clip_size == 0) return 0;
    char target_name[16];
    my_strcpy(target_name, clip_name);

    if (!clip_cut && fat_exists_in(expl_dir_clust, target_name)) {
        /* Generate copy name like FOO_2.TXT */
        char base[8];
        char ext[4];
        int i = 0, bi = 0, ei = 0;
        while (clip_name[i] && clip_name[i] != '.' && bi < 5) base[bi++] = clip_name[i++];
        base[bi] = 0;
        while (clip_name[i] && clip_name[i] != '.') i++;
        if (clip_name[i] == '.') {
            i++;
            while (clip_name[i] && ei < 3) ext[ei++] = clip_name[i++];
        }
        ext[ei] = 0;
        my_strcpy(target_name, base);
        my_strcat(target_name, "_2");
        if (ext[0]) {
            my_strcat(target_name, ".");
            my_strcat(target_name, ext);
        }
    }

    int ret = fat_write_file_in(expl_dir_clust, target_name, clip_data, (int)clip_size);
    if (ret == 0) fat_flush_to_hdd();
    if (clip_cut) {
        fat_delete_in(clip_src_dir, clip_name);
        clip_cut = 0;
        clip_name[0] = 0;
        clip_size = 0;
    }
    return (ret >= 0);
}

int clipboard_has_file(void) {
    return (clip_name[0] != 0 && clip_size > 0);
}

const char* clipboard_get_name(void) {
    return clip_name;
}

int clipboard_is_cut(void) {
    return clip_cut;
}

static void draw_oobe(void) {
    gui_reset_clip();
    gui_rect(0, 0, fw, fh, 0x002040);
    gui_rect(0, 0, fw, 42, 0x001428);
    gui_print("BrickOS 3.0 - Initial Computer Setup (OOBE)", 20, 14, 0x00E0FF);

    int w = 460, h = 340;
    int x = (fw - w) / 2, y = (fh - h) / 2;
    gui_rect(x, y, w, h, 0xC0C0C0);
    gui_hline(x, y, w, 0xFFFFFF); gui_vline(x, y, h, 0xFFFFFF);
    gui_hline(x, y + h - 1, w, 0x000000); gui_vline(x + w - 1, y, h, 0x000000);

    draw_brickos_emblem(x + 16, y + 16);
    gui_print("Welcome to BrickOS 3.0!", x + 80, y + 16, 0x000080);
    gui_print("Configure your user profile before continuing:", x + 80, y + 32, 0x000000);

    gui_hline(x + 16, y + 64, w - 32, 0x808080);
    gui_hline(x + 16, y + 65, w - 32, 0xFFFFFF);

    /* Field 1: User name */
    gui_print("Your user name:", x + 24, y + 80, 0x000000);
    int b1_x = x + 24, b1_y = y + 96, b1_w = 260, b1_h = 22;
    gui_rect(b1_x, b1_y, b1_w, b1_h, 0xFFFFFF);
    gui_hline(b1_x, b1_y, b1_w, 0x808080); gui_vline(b1_x, b1_y, b1_h, 0x808080);
    gui_hline(b1_x, b1_y + b1_h - 1, b1_w, 0xFFFFFF); gui_vline(b1_x + b1_w - 1, b1_y, b1_h, 0xFFFFFF);
    gui_print(user_name, b1_x + 6, b1_y + 4, 0x000000);
    if (oobe_field == 0 && ((ticks / 35) & 1)) {
        gui_vline(b1_x + 6 + gui_str_width(user_name), b1_y + 3, b1_h - 6, 0x000000);
    }

    /* Field 2: Computer name */
    gui_print("Computer name on network:", x + 24, y + 128, 0x000000);
    int b2_x = x + 24, b2_y = y + 144, b2_w = 260, b2_h = 22;
    gui_rect(b2_x, b2_y, b2_w, b2_h, 0xFFFFFF);
    gui_hline(b2_x, b2_y, b2_w, 0x808080); gui_vline(b2_x, b2_y, b2_h, 0x808080);
    gui_hline(b2_x, b2_y + b2_h - 1, b2_w, 0xFFFFFF); gui_vline(b2_x + b2_w - 1, b2_y, b2_h, 0xFFFFFF);
    gui_print(computer_name, b2_x + 6, b2_y + 4, 0x000000);
    if (oobe_field == 1 && ((ticks / 35) & 1)) {
        gui_vline(b2_x + 6 + gui_str_width(computer_name), b2_y + 3, b2_h - 6, 0x000000);
    }

    /* Field 3: Password (optional) */
    gui_print("Password (optional):", x + 24, y + 176, 0x000000);
    int b3_x = x + 24, b3_y = y + 192, b3_w = 260, b3_h = 22;
    gui_rect(b3_x, b3_y, b3_w, b3_h, 0xFFFFFF);
    gui_hline(b3_x, b3_y, b3_w, 0x808080); gui_vline(b3_x, b3_y, b3_h, 0x808080);
    gui_hline(b3_x, b3_y + b3_h - 1, b3_w, 0xFFFFFF); gui_vline(b3_x + b3_w - 1, b3_y, b3_h, 0xFFFFFF);
    int pwd_len = 0; while (password[pwd_len]) pwd_len++;
    for (int k = 0; k < pwd_len; k++)
        gui_char('*', b3_x + 6 + k * 8, b3_y + 4, 0x000000, 0xFFFFFF);
    if (oobe_field == 2 && ((ticks / 35) & 1)) {
        gui_vline(b3_x + 6 + pwd_len * 8, b3_y + 3, b3_h - 6, 0x000000);
    }

    /* Theme color choices */
    gui_print("Desktop background:", x + 24, y + 224, 0x000000);
    gui_btn(x + 24, y + 244, 75, 22, "Teal", (desktop_color == 0x008080));
    gui_btn(x + 105, y + 244, 75, 22, "Navy", (desktop_color == 0x002040));
    gui_btn(x + 186, y + 244, 75, 22, "Gray", (desktop_color == 0x4A607A));

    /* Finish button */
    gui_btn(x + w - 210, y + h - 38, 190, 26, "Finish Setup >", 0);

    draw_cursor(mouse_x, mouse_y);
}

static void handle_oobe_input(char kc) {
    int w = 460, h = 340;
    int x = (fw - w) / 2, y = (fh - h) / 2;

    static int last_mbtn = 0;
    int click = (mouse_btn & 1) && !(last_mbtn & 1);
    last_mbtn = mouse_btn;

    if (click) {
        /* Field 1 click */
        if (mouse_x >= x + 24 && mouse_x < x + 284 && mouse_y >= y + 96 && mouse_y < y + 118) {
            oobe_field = 0;
        /* Field 2 click */
        } else if (mouse_x >= x + 24 && mouse_x < x + 284 && mouse_y >= y + 144 && mouse_y < y + 166) {
            oobe_field = 1;
        /* Field 3 click */
        } else if (mouse_x >= x + 24 && mouse_x < x + 284 && mouse_y >= y + 192 && mouse_y < y + 214) {
            oobe_field = 2;
        /* Color buttons */
        } else if (mouse_x >= x + 24 && mouse_x < x + 99 && mouse_y >= y + 244 && mouse_y < y + 266) {
            desktop_color = 0x008080;
        } else if (mouse_x >= x + 105 && mouse_x < x + 180 && mouse_y >= y + 244 && mouse_y < y + 266) {
            desktop_color = 0x002040;
        } else if (mouse_x >= x + 186 && mouse_x < x + 261 && mouse_y >= y + 244 && mouse_y < y + 266) {
            desktop_color = 0x4A607A;
        /* Finish button */
        } else if (mouse_x >= x + w - 210 && mouse_x < x + w - 20 && mouse_y >= y + h - 38 && mouse_y < y + h - 12) {
            oobe_done = 1;
            save_config_to_disk();
            return;
        }
    }

    if (kc) {
        if (kc == '\t') {
            oobe_field = (oobe_field + 1) % 3;
            return;
        }
        if (kc == '\n') {
            oobe_done = 1;
            save_config_to_disk();
            return;
        }

        char* target = 0;
        int max_len = 24;
        if (oobe_field == 0)      { target = user_name;     max_len = 24; }
        else if (oobe_field == 1) { target = computer_name; max_len = 24; }
        else                      { target = password;      max_len = 31; }

        int len = 0;
        while (target[len]) len++;

        if (kc == '\b') {
            if (len > 0) target[len - 1] = 0;
        } else if (is_brick_printable((u8)kc) && len < max_len) {
            target[len]     = kc;
            target[len + 1] = 0;
        }
    }
}

static void draw_login(void) {
    gui_reset_clip();
    gui_rect(0, 0, fw, fh, desktop_color);

    int w = 440, h = 230;
    int x = (fw - w) / 2, y = (fh - h) / 2;

    gui_rect(x, y, w, h, 0xC0C0C0);
    gui_hline(x, y, w, 0xFFFFFF); gui_vline(x, y, h, 0xFFFFFF);
    gui_hline(x, y + h - 1, w, 0x000000); gui_vline(x + w - 1, y, h, 0x000000);

    gui_rect(x + 2, y + 2, w - 4, 20, 0x000080);
    gui_print("Log on to BrickOS", x + 8, y + 5, 0xFFFFFF);

    int av_x = x + 18, av_y = y + 36;
    gui_rect(av_x, av_y, 44, 44, 0x000080);
    gui_rect(av_x + 14, av_y + 8, 16, 14, 0xFFFFFF);
    gui_rect(av_x + 8, av_y + 24, 28, 16, 0xFFFFFF);

    /* Label column: x+72, value column: x+200 */
    int lx = x + 72, vx = x + 200;
    int max_vx = x + w - 16;

    gui_print("Log on to:", lx, y + 36, 0x555555);
    gui_print_clipped(computer_name[0] ? computer_name : "BRICK-PC", vx, y + 36, 0x000080, max_vx);

    gui_print("User name:", lx, y + 57, 0x000000);
    gui_print_clipped(user_name[0] ? user_name : "User", vx, y + 57, 0x000000, max_vx);

    gui_print("Password:", lx, y + 82, 0x000000);

    int bx = vx, by = y + 78, bw = 160, bh = 22;
    gui_rect(bx, by, bw, bh, 0xFFFFFF);
    gui_hline(bx, by, bw, 0x808080); gui_vline(bx, by, bh, 0x808080);
    gui_hline(bx, by + bh - 1, bw, 0xFFFFFF); gui_vline(bx + bw - 1, by, bh, 0xFFFFFF);

    for (int k = 0; k < login_pwd_len; k++) {
        gui_char('*', bx + 6 + k * 8, by + 4, 0x000000, 0xFFFFFF);
    }
    if ((ticks / 35) & 1) {
        gui_vline(bx + 6 + login_pwd_len * 8, by + 3, bh - 6, 0x000000);
    }

    gui_btn(bx + bw + 8, by, 72, 22, "Log On", 0);

    /* Wrong password message */
    if (login_failed) {
        gui_rect(x + 16, y + 112, w - 32, 22, 0xFFE0E0);
        gui_hline(x + 16, y + 112, w - 32, 0xFF0000);
        gui_print_clipped("Incorrect password. Please try again.", x + 20, y + 117, 0xCC0000, x + w - 20);
    }

    gui_hline(x + 12, y + 175, w - 24, 0x808080);
    gui_hline(x + 12, y + 176, w - 24, 0xFFFFFF);

    gui_btn(x + 16, y + 188, 85, 24, "Restart", 0);
    gui_btn(x + 116, y + 188, 95, 24, "Shut Down", 0);

    draw_cursor(mouse_x, mouse_y);
}

static void handle_login_input(char kc) {
    int w = 440, h = 230;
    int x = (fw - w) / 2, y = (fh - h) / 2;

    static int last_mbtn = 0;
    int click = (mouse_btn & 1) && !(last_mbtn & 1);
    last_mbtn = mouse_btn;

    /* Check typed password against stored password.
       If no password was set (empty string), always accept. */
    #define try_login() do { \
        int pwd_set = (password[0] != 0); \
        int match = 1; \
        if (pwd_set) { \
            if (login_pwd_len != (int)my_strlen(password)) { match = 0; } \
            else { for (int _i = 0; _i < login_pwd_len; _i++) \
                       if (login_pwd_buf[_i] != password[_i]) { match = 0; break; } } \
        } \
        if (match) { user_logged_in = 1; login_failed = 0; login_pwd_len = 0; \
                     my_memset(login_pwd_buf, 0, 32); snd_queue(SOUND_STARTUP); open_app(APP_WELCOME); return; } \
        else        { login_failed = 1; login_pwd_len = 0; my_memset(login_pwd_buf, 0, 32); snd_queue(SOUND_ERROR); } \
    } while(0)

    if (click) {
        int vx = x + 200, by = y + 78, bw = 160;
        /* Log On button: starts at vx+bw+8, width 72 */
        int btn_x = vx + bw + 8;
        if (mouse_x >= btn_x && mouse_x < btn_x + 72 && mouse_y >= by && mouse_y < by + 22) {
            try_login();
            return;
        }
        /* Restart */
        if (mouse_x >= x + 16 && mouse_x < x + 101 && mouse_y >= y + 188 && mouse_y < y + 212) {
            initiate_graceful_restart();
            return;
        }
        /* Shut Down */
        if (mouse_x >= x + 116 && mouse_x < x + 211 && mouse_y >= y + 188 && mouse_y < y + 212) {
            initiate_graceful_shutdown();
            return;
        }
    }

    if (kc) {
        if (kc == '\n') {
            try_login();
            return;
        }
        if (kc == '\b') {
            if (login_pwd_len > 0) login_pwd_len--;
        } else if (is_brick_printable((u8)kc) && login_pwd_len < 31) {
            login_pwd_buf[login_pwd_len++] = kc;
        }
    }
    #undef try_login
}

void run_gui(void) {
    esc_pressed = 0;
    start_menu = 0;
    ctx_open = 0;
    nwins = 0;

    paint_init();
    note_init();
    term_init();
    calc_init();
    ctrlpanel_init();

    /* Restore persistent settings from HDD (oobe_done, user_name, etc.) */
    load_config_from_disk();

    /* Apply saved resolution if not Live-CD mode */
    {
        extern int iso_boot_mode;
        if (!iso_boot_mode) {
            int tw = 800, th = 600;
            if      (saved_resolution == 0) { tw = 1280; th = 960; }
            else if (saved_resolution == 1) { tw = 1024; th = 768; }
            else if (saved_resolution == 3) { tw = 640;  th = 480; }
            if (tw != fw || th != fh)
                drv_display_set_resolution(tw, th);
        }
        if (wallpaper_name[0]) {
            set_desktop_wallpaper(wallpaper_name, (int)wallpaper_dir);
        }
        /* Live CD: skip OOBE and login — boot straight to desktop */
        if (iso_boot_mode) {
            oobe_done      = 1;
            user_logged_in = 1;
        }
    }

    mouse_btn = 0;
    int last_btn = 0;

    while (!esc_pressed) {
        char kc = kbd_try();
        if (kc) {
            serial_print("[WM] loop kc: '");
            serial_putc(kc == '\n' ? 'N' : kc);
            serial_print("' oobe=");
            serial_print_dec(oobe_done);
            serial_print(" logged_in=");
            serial_print_dec(user_logged_in);
            serial_print("\n");
        }

        if (!oobe_done) {
            draw_oobe();
            handle_oobe_input(kc);
            gui_flip();
            last_btn = mouse_btn;
            __asm__ volatile("hlt");
            continue;
        }

        if (!user_logged_in) {
            draw_login();
            handle_login_input(kc);
            gui_flip();
            last_btn = mouse_btn;
            __asm__ volatile("hlt");
            continue;
        }

        if (kc) dispatch_key(kc);

        res_confirm_tick();
        if (wallpaper_loaded && wp_buf && wp_w > 0 && wp_h > 0) {
            int desk_h = fh - TASKBAR_H;
            if (wp_w == fw && wp_h == desk_h && fbpp == 32 && fpitch == fw * 4) {
                u32* dst32 = (u32*)backbuf;
                int count = fw * desk_h;
                for (int pi = 0; pi < count; pi++) dst32[pi] = wp_buf[pi];
            } else {
                for (int y = 0; y < desk_h; y++) {
                    int sy = (y * wp_h) / desk_h;
                    u32* row = wp_buf + sy * wp_w;
                    for (int x = 0; x < fw; x++) {
                        gui_pixel(x, y, row[(x * wp_w) / fw]);
                    }
                }
            }
        } else {
            gui_rect(0, 0, fw, fh - TASKBAR_H, desktop_color);
        }

        draw_desk_icons();

        for (int i = 0; i < nwins; i++) {
            if (!wins[i].visible || wins[i].minimized) continue;
            struct Window* w = &wins[i];
            int foc = (i == nwins - 1);
            draw_win_chrome(w, foc);

            gui_set_clip(win_client_x(w), win_client_y(w), win_client_w(w), win_client_h(w));
            switch (w->app_id) {
                case APP_SYSINFO:   draw_sysinfo(w); break;
                case APP_EXPLORER:  draw_explorer(w); break;
                case APP_WELCOME:   draw_welcome(w); break;
                case APP_PAINT:     draw_paint(w, mouse_x, mouse_y, mouse_btn); break;
                case APP_NOTEPAD:   draw_notepad(w); break;
                case APP_CALC:      draw_calc(w); break;
                case APP_TASKMGR:   draw_taskmgr(w); break;
                case APP_TERMINAL:  draw_terminal(w); break;
                case APP_CTRLPANEL: draw_ctrlpanel(w); break;
                case APP_FILEPROPS: draw_fileprops(w); break;
                case APP_BMPVIEW:   draw_bmpview(w); break;
                case APP_SAVEAS:    draw_saveas(w); break;
                case APP_BRICKVER:  draw_brickver(w); break;
                case APP_RUN:       draw_run(w); break;
                case APP_SETUP:     draw_setup(w); break;
                case APP_SETUP_WARN: draw_setup_warn(w); break;
                case APP_RES_CONFIRM: draw_res_confirm(w); break;
                case APP_MEDIAPLAYER: draw_mediaplayer(w, mouse_x, mouse_y, mouse_btn); break;
                case APP_RECYCLEBIN:  draw_recyclebin(w); break;
                case APP_IMGOPEN:     draw_imgopen(w); break;
            }
            gui_reset_clip();
            if (!w->maximized) {
                int rx = w->x + w->w - 11, ry = w->y + w->h - 11;
                gui_hline(rx + 6, ry + 8, 3, 0x808080);
                gui_hline(rx + 3, ry + 6, 6, 0x808080);
                gui_hline(rx + 0, ry + 4, 9, 0x808080);
            }

            if (w->app_state == 99) {
                int wdx = w->x + w->w / 2 - 125, wdy = w->y + w->h / 2 - 47;
                gui_rect(wdx, wdy, 250, 94, 0xC0C0C0);
                gui_hline(wdx, wdy, 250, 0xFFFFFF); gui_vline(wdx, wdy, 94, 0xFFFFFF);
                gui_hline(wdx, wdy + 93, 250, 0x000000); gui_vline(wdx + 249, wdy, 94, 0x000000);
                /* Yellow warning triangle icon with ! */
                int ix = wdx + 12, iy = wdy + 12;
                for (int r = 0; r < 24; r++) {
                    int hw = (r * 13) / 23;
                    if (hw < 1) hw = 1;
                    gui_hline(ix + 14 - hw, iy + r, hw * 2, 0xFFCC00);
                    gui_pixel(ix + 14 - hw, iy + r, 0x000000);
                    gui_pixel(ix + 14 + hw - 1, iy + r, 0x000000);
                }
                gui_hline(ix + 1, iy + 23, 26, 0x000000);
                gui_rect(ix + 13, iy + 7, 2, 9, 0x000000);
                gui_rect(ix + 13, iy + 18, 2, 3, 0x000000);

                gui_print("Unsaved changes!", wdx + 48, wdy + 12, 0x000000);
                gui_print("Save before closing?", wdx + 48, wdy + 28, 0x000000);
                gui_btn(wdx + 16, wdy + 58, 66, 24, "Save", 0);
                gui_btn(wdx + 92, wdy + 58, 66, 24, "Discard", 0);
                gui_btn(wdx + 168, wdy + 58, 66, 24, "Cancel", 0);
            }
        }

        draw_taskbar();

        if (ctx_open) {
            int mw = 140, mh = ctx_item_count * 20 + 4;
            int cx_pos = ctx_x, cy_pos = ctx_y;
            if (cx_pos + mw > fw) cx_pos = fw - mw - 2;
            if (cy_pos + mh > fh - TASKBAR_H) cy_pos = fh - TASKBAR_H - mh - 2;

            gui_rect(cx_pos, cy_pos, mw, mh, 0xC0C0C0);
            gui_hline(cx_pos, cy_pos, mw, 0xFFFFFF); gui_vline(cx_pos, cy_pos, mh, 0xFFFFFF);
            gui_hline(cx_pos, cy_pos + mh - 1, mw, 0x000000); gui_vline(cx_pos + mw - 1, cy_pos, mh, 0x000000);
            gui_hline(cx_pos + 1, cy_pos + 1, mw - 2, 0xDFDFDF); gui_vline(cx_pos + 1, cy_pos + 1, mh - 2, 0xDFDFDF);
            gui_hline(cx_pos + 1, cy_pos + 1, mh - 2, 0xDFDFDF);
            gui_hline(cx_pos + 1, cy_pos + mh - 2, mw - 2, 0x808080); gui_vline(cx_pos + mw - 2, cy_pos + 1, mh - 2, 0x808080);

            for (int it = 0; it < ctx_item_count; it++) {
                int iy = cy_pos + 2 + it * 20;
                int hovered = (mouse_x >= cx_pos + 2 && mouse_x < cx_pos + mw - 2 && mouse_y >= iy && mouse_y < iy + 20);
                if (hovered) {
                    gui_rect(cx_pos + 2, iy, mw - 4, 20, 0x000080);
                    gui_print(ctx_items[it], cx_pos + 8, iy + 2, 0xFFFFFF);
                } else {
                    gui_print(ctx_items[it], cx_pos + 8, iy + 2, 0x000000);
                }
            }
        }

        draw_emoji_picker();

        if (expl_drag_active && expl_drag_name[0]) {
            int gx = mouse_x + 12, gy = mouse_y + 12;
            int gw = gui_str_width(expl_drag_name) + 12;
            if (gw < 60) gw = 60;
            if (gx + gw > fw) gx = fw - gw - 2;
            if (gy + 20 > fh) gy = fh - 22;
            gui_rect(gx, gy, gw, 18, 0xFFFFE0);
            gui_hline(gx, gy, gw, 0x000000); gui_vline(gx, gy, 18, 0x000000);
            gui_hline(gx, gy + 17, gw, 0x000000); gui_vline(gx + gw - 1, gy, 18, 0x000000);
            gui_print(expl_drag_name, gx + 6, gy + 2, 0x000000);
        }

        if (ow_open) {
            int ox = fw / 2 - 140, oy = fh / 2 - 52;
            gui_rect(ox, oy, 280, 104, 0xC0C0C0);
            gui_hline(ox, oy, 280, 0xFFFFFF); gui_vline(ox, oy, 104, 0xFFFFFF);
            gui_hline(ox, oy + 103, 280, 0x000000); gui_vline(ox + 279, oy, 104, 0x000000);
            gui_rect(ox + 2, oy + 2, 276, 18, 0x000080);
            gui_print("Confirm File Replace", ox + 8, oy + 3, 0xFFFFFF);
            /* Blue question mark (?) icon */
            int qx = ox + 14, qy = oy + 30;
            gui_rect(qx + 4, qy, 16, 24, 0x0040B0);
            gui_rect(qx, qy + 4, 24, 16, 0x0040B0);
            gui_rect(qx + 2, qy + 2, 20, 20, 0x0060E0);
            gui_rect(qx + 8, qy + 5, 8, 2, 0xFFFFFF);
            gui_rect(qx + 7, qy + 7, 2, 3, 0xFFFFFF);
            gui_rect(qx + 15, qy + 7, 2, 4, 0xFFFFFF);
            gui_rect(qx + 11, qy + 11, 4, 2, 0xFFFFFF);
            gui_rect(qx + 11, qy + 13, 2, 3, 0xFFFFFF);
            gui_rect(qx + 11, qy + 18, 2, 2, 0xFFFFFF);
            gui_print_clipped(ow_name, ox + 48, oy + 28, 0x000080, ox + 270);
            gui_print("Overwrite existing file?", ox + 48, oy + 46, 0x000000);
            gui_btn(ox + 68, oy + 72, 66, 22, "Yes", 0);
            gui_btn(ox + 146, oy + 72, 66, 22, "No", 0);
        }

        int mx = mouse_x, my = mouse_y;
        int left_click = (mouse_btn & 1) && !(last_btn & 1);
        int right_click = (mouse_btn & 2) && !(last_btn & 2);
        if (left_click) {
            extern void serial_print(const char*);
            serial_print("[WM] LCLK t=");
            serial_print_dec(ticks);
            serial_print(" x=");
            serial_print_dec((u32)mx);
            serial_print(" y=");
            serial_print_dec((u32)my);
            serial_print("\n");
        }

        if (nwins > 0 && wins[nwins - 1].visible && !wins[nwins - 1].minimized && wins[nwins - 1].app_id == APP_PAINT) {
            paint_mouse_move(&wins[nwins - 1], mx, my, mouse_btn);
        }
        if (nwins > 0 && wins[nwins - 1].visible && !wins[nwins - 1].minimized && wins[nwins - 1].app_id == APP_NOTEPAD) {
            notepad_mouse_move(&wins[nwins - 1], mx, my, mouse_btn);
        }

        if (right_click) {
            ctx_open = 0;
            int handled = 0;
            for (int i = nwins - 1; i >= 0; i--) {
                if (!wins[i].visible || wins[i].minimized) continue;
                struct Window* w = &wins[i];
                if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
                    win_raise(i);
                    w = &wins[nwins - 1];
                    if (w->app_id == APP_EXPLORER && w->app_state == 1) {
                        int px = win_client_x(w), py0 = win_client_y(w);
                        int hy = py0 + 18;
                        if (my >= hy + 16) {
                            int f_idx = (my - (hy + 16)) / 16;
                            if (expl_drive > 0) {
                                char nm[32], ftype[24];
                                u32 fsz = 0;
                                int is_dir = 0;
                                if (explorer_get_cd_entry_info(f_idx, nm, &fsz, ftype, &is_dir)) {
                                    my_strcpy(ctx_file, nm);
                                    ctx_file_idx = f_idx;
                                    ctx_type = CTX_FILE; ctx_x = mx; ctx_y = my;
                                    int is_bin  = !is_dir && is_ext_ci(nm, "BIN");
                                    int is_bmp2 = !is_dir && is_ext_ci(nm, "BMP");
                                    if (is_dir) {
                                        ctx_item_count = 2;
                                        my_strcpy(ctx_items[0], "Open");
                                        my_strcpy(ctx_items[1], "Properties");
                                    } else if (is_bmp2) {
                                        ctx_item_count = 4;
                                        my_strcpy(ctx_items[0], "Open in Viewer");
                                        my_strcpy(ctx_items[1], "Open in Notepad");
                                        my_strcpy(ctx_items[2], "Send to Desktop");
                                        my_strcpy(ctx_items[3], "Properties");
                                    } else if (is_bin) {
                                        ctx_item_count = 2;
                                        my_strcpy(ctx_items[0], "Send to Desktop");
                                        my_strcpy(ctx_items[1], "Properties");
                                    } else {
                                        ctx_item_count = 3;
                                        my_strcpy(ctx_items[0], "Open in Notepad");
                                        my_strcpy(ctx_items[1], "Send to Desktop");
                                        my_strcpy(ctx_items[2], "Properties");
                                    }
                                    ctx_open = 1; handled = 1; break;
                                }
                            } else {
                                u8* e = 0;
                                char nm[48];
                                if (fat_get_entry_name_in(expl_dir_clust, f_idx, nm, 48, &e) && e) {
                                    my_strcpy(ctx_file, nm);
                                    ctx_file_idx = f_idx;
                                    ctx_type = CTX_FILE; ctx_x = mx; ctx_y = my;
                                    int is_dir  = (e[11] & 0x10) != 0;
                                    int is_bin  = !is_dir && (e[8] == 'B' && e[9] == 'I' && e[10] == 'N');
                                    int is_bmp2 = !is_dir && (e[8] == 'B' && e[9] == 'M' && e[10] == 'P');
                                    if (is_dir) {
                                        ctx_item_count = 5;
                                        my_strcpy(ctx_items[0], "Open");
                                        my_strcpy(ctx_items[1], "Rename");
                                        my_strcpy(ctx_items[2], "Delete");
                                        my_strcpy(ctx_items[3], "Send to Desktop");
                                        my_strcpy(ctx_items[4], "Properties");
                                    } else if (is_bin) {
                                        ctx_item_count = 8;
                                        my_strcpy(ctx_items[0], "Copy");
                                        my_strcpy(ctx_items[1], "Cut");
                                        my_strcpy(ctx_items[2], "Move");
                                        my_strcpy(ctx_items[3], "Paste");
                                        my_strcpy(ctx_items[4], "Rename");
                                        my_strcpy(ctx_items[5], "Delete");
                                        my_strcpy(ctx_items[6], "Send to Desktop");
                                        my_strcpy(ctx_items[7], "Properties");
                                    } else if (is_bmp2) {
                                        ctx_item_count = 11;
                                        my_strcpy(ctx_items[0], "Open in Viewer");
                                        my_strcpy(ctx_items[1], "Set as Wallpaper");
                                        my_strcpy(ctx_items[2], "Open in Notepad");
                                        my_strcpy(ctx_items[3], "Copy");
                                        my_strcpy(ctx_items[4], "Cut");
                                        my_strcpy(ctx_items[5], "Move");
                                        my_strcpy(ctx_items[6], "Paste");
                                        my_strcpy(ctx_items[7], "Rename");
                                        my_strcpy(ctx_items[8], "Delete");
                                        my_strcpy(ctx_items[9], "Send to Desktop");
                                        my_strcpy(ctx_items[10], "Properties");
                                    } else {
                                        ctx_item_count = 9;
                                        my_strcpy(ctx_items[0], "Open in Notepad");
                                        my_strcpy(ctx_items[1], "Copy");
                                        my_strcpy(ctx_items[2], "Cut");
                                        my_strcpy(ctx_items[3], "Move");
                                        my_strcpy(ctx_items[4], "Paste");
                                        my_strcpy(ctx_items[5], "Rename");
                                        my_strcpy(ctx_items[6], "Delete");
                                        my_strcpy(ctx_items[7], "Send to Desktop");
                                        my_strcpy(ctx_items[8], "Properties");
                                    }
                                    ctx_open = 1; handled = 1; break;
                                }
                            }
                        }
                    }
                    if (!handled && w->app_id == APP_NOTEPAD) {
                        ctx_type = CTX_NOTE; ctx_x = mx; ctx_y = my;
                        ctx_item_count = 4;
                        my_strcpy(ctx_items[0], "Select All");
                        my_strcpy(ctx_items[1], "Copy");
                        my_strcpy(ctx_items[2], "Cut");
                        my_strcpy(ctx_items[3], "Paste");
                        ctx_open = 1; handled = 1; break;
                    }
                    if (!handled && w->app_id == APP_EXPLORER && w->app_state == 1) {
                        /* Right clicked on empty space in Explorer */
                        ctx_file[0] = 0;
                        ctx_file_idx = -1;
                        ctx_type = CTX_FILE; ctx_x = mx; ctx_y = my;
                        if (expl_drive > 0) {
                            ctx_item_count = 1;
                            my_strcpy(ctx_items[0], "Refresh");
                        } else {
                            ctx_item_count = 5;
                            my_strcpy(ctx_items[0], "New Folder");
                            my_strcpy(ctx_items[1], "New Text File");
                            my_strcpy(ctx_items[2], "New Note");
                            my_strcpy(ctx_items[3], "Paste");
                            my_strcpy(ctx_items[4], "Refresh");
                        }
                        ctx_open = 1; handled = 1; break;
                    }
                    if (handled) break;
                    handled = 1; break;
                }
            }
            if (!handled && my < fh - TASKBAR_H) {
                for (int i = 0; i < num_desk_icons; i++) {
                    struct DesktopIcon* d = &desk_icons[i];
                    if (d->kind == DESK_APP && d->app_id == APP_SETUP && !iso_boot_mode) continue;
                    int cx_ = d->x + 18;
                    if (mx >= cx_ - 32 && mx < cx_ + 32 && my >= d->y && my < d->y + 70) {
                        ctx_type = CTX_ICON; ctx_target = i; ctx_x = mx; ctx_y = my;
                        my_strcpy(ctx_items[0], "Open");
                        if (!d->locked) {
                            int idx_c = 1;
                            if (d->kind == DESK_FILE && is_ext_ci(d->target, "BMP")) {
                                my_strcpy(ctx_items[idx_c++], "Set as Wallpaper");
                            }
                            my_strcpy(ctx_items[idx_c++], "Rename");
                            my_strcpy(ctx_items[idx_c++], "Delete");
                            my_strcpy(ctx_items[idx_c++], "Properties");
                            ctx_item_count = idx_c;
                        } else {
                            ctx_item_count = 2;
                            my_strcpy(ctx_items[1], "Properties");
                        }
                        ctx_open = 1; handled = 1; break;
                    }
                }
            }
            if (!handled && my < fh - TASKBAR_H) {
                ctx_type = CTX_DESKTOP; ctx_x = mx; ctx_y = my;
                ctx_item_count = 6;
                my_strcpy(ctx_items[0], "New Text File");
                my_strcpy(ctx_items[1], "New Folder");
                my_strcpy(ctx_items[2], "New Shortcut");
                my_strcpy(ctx_items[3], "Personalize");
                my_strcpy(ctx_items[4], "Terminal");
                my_strcpy(ctx_items[5], "Calculator");
                ctx_open = 1;
            }
            goto input_done;
        }

        if (emoji_picker_open && left_click) {
            int px = emoji_picker_x, py = emoji_picker_y;
            if (mx >= px && mx < px + EMOJI_PW && my >= py && my < py + EMOJI_PH) {
                if (mx >= px + EMOJI_PW - 18 && mx < px + EMOJI_PW - 4 && my >= py + 4 && my < py + 18) {
                    emoji_picker_open = 0;
                    goto input_done;
                }
                int gx0 = px + 6, gy0 = py + 22;
                if (mx >= gx0 && mx < gx0 + EMOJI_COLS * EMOJI_CELL && my >= gy0 && my < gy0 + 4 * EMOJI_CELL) {
                    int col = (mx - gx0) / EMOJI_CELL;
                    int row = (my - gy0) / EMOJI_CELL;
                    int idx = row * EMOJI_COLS + col;
                    if (idx >= 0 && idx < gui_emoji_count()) {
                        dispatch_key((char)(EMOJI_BASE_CHAR + idx));
                    }
                }
                goto input_done;
            }
            emoji_picker_open = 0;
        }

        if (ow_open && left_click) {
            int ox = fw / 2 - 140, oy = fh / 2 - 52;
            if (mx >= ox + 68 && mx < ox + 134 && my >= oy + 72 && my < oy + 94) {
                if (ow_cd_idx >= 0) {
                    explorer_copy_cd_to_dir(ow_cd_idx, ow_dst_clust);
                } else if (ow_delete_src) {
                    dnd_move_c_file(ow_src_clust, ow_name, ow_dst_clust);
                } else {
                    int sz = fat_read_file_in(ow_src_clust, ow_name, dnd_copy_buf, (int)sizeof(dnd_copy_buf));
                    if (sz >= 0 && fat_write_file_in(ow_dst_clust, ow_name, dnd_copy_buf, sz) == 0) {
                        fat_flush_to_hdd();
                    }
                }
                if (ow_remove_desk_idx >= 0 && ow_remove_desk_idx < num_desk_icons) {
                    desktop_remove_icon_only(ow_remove_desk_idx);
                }
                if (ow_add_desk_x >= 0) {
                    desktop_add_file_icon(ow_name, ow_dst_clust);
                }
                ow_open = 0;
            } else if (mx >= ox + 146 && mx < ox + 212 && my >= oy + 72 && my < oy + 94) {
                ow_open = 0;
            }
            goto input_done;
        }

        if (ctx_open && left_click) {
            int mw = 140, mh = ctx_item_count * 20 + 4;
            int cx_pos = ctx_x, cy_pos = ctx_y;
            if (cx_pos + mw > fw) cx_pos = fw - mw - 2;
            if (cy_pos + mh > fh - TASKBAR_H) cy_pos = fh - TASKBAR_H - mh - 2;

            if (mx >= cx_pos && mx < cx_pos + mw && my >= cy_pos && my < cy_pos + mh) {
                int item = (my - (cy_pos + 2)) / 20;
                if (item >= 0 && item < ctx_item_count) {
                    if (ctx_type == CTX_DESKTOP) {
                        if (item == 0) { desktop_create_new_file(ctx_x, ctx_y); }
                        else if (item == 1) { desktop_create_new_folder(ctx_x, ctx_y); }
                        else if (item == 2) { desktop_create_new_shortcut(ctx_x, ctx_y); }
                        else if (item == 3) { open_app(APP_CTRLPANEL); ctrlpanel_tab = 2; }
                        else if (item == 4) { open_app(APP_TERMINAL); }
                        else if (item == 5) { open_app(APP_CALC); }
                    } else if (ctx_type == CTX_ICON) {
                        const char* sel = ctx_items[item];
                        if (my_strcmp(sel, "Open") == 0) { desktop_open_icon(ctx_target); }
                        else if (my_strcmp(sel, "Set as Wallpaper") == 0) {
                            if (ctx_target >= 0 && ctx_target < num_desk_icons) {
                                set_desktop_wallpaper(desk_icons[ctx_target].target, desk_icons[ctx_target].dir_clust);
                            }
                        }
                        else if (my_strcmp(sel, "Rename") == 0) { desktop_start_rename(ctx_target); }
                        else if (my_strcmp(sel, "Delete") == 0) { desktop_delete_icon(ctx_target); }
                        else if (my_strcmp(sel, "Properties") == 0) { open_app(APP_CTRLPANEL); ctrlpanel_tab = 0; }
                    } else if (ctx_type == CTX_NOTE) {
                        const char* sel = ctx_items[item];
                        int np = win_find(APP_NOTEPAD);
                        struct Window* nw = (np >= 0) ? &wins[np] : 0;
                        if (my_strcmp(sel, "Select All") == 0) { notepad_select_all(); }
                        else if (my_strcmp(sel, "Copy") == 0) { notepad_copy(); }
                        else if (my_strcmp(sel, "Cut") == 0) { notepad_cut(nw); }
                        else if (my_strcmp(sel, "Paste") == 0) { notepad_paste(nw); }
                    } else if (ctx_type == CTX_FILE) {
                        const char* sel = ctx_items[item];
                        if (sel[0] == '-') { /* separator */ }
                        else if (my_strcmp(sel, "Open in Viewer") == 0) {
                            if (expl_drive > 0) explorer_open_cd_entry(ctx_file_idx);
                            else open_bmp_viewer(ctx_file);
                        }
                        else if (my_strcmp(sel, "Set as Wallpaper") == 0) {
                            if (expl_drive == 0) set_desktop_wallpaper(ctx_file, expl_dir_clust);
                        }
                        else if (my_strcmp(sel, "Open in Notepad") == 0) {
                            if (expl_drive > 0) explorer_open_cd_entry(ctx_file_idx);
                            else open_file_in_notepad(ctx_file);
                        }
                        else if (my_strcmp(sel, "Open") == 0) {
                            if (expl_drive > 0) {
                                explorer_open_cd_entry(ctx_file_idx);
                            } else {
                                int cl = fat_find_dir_in(expl_dir_clust, ctx_file);
                                if (cl > 0) explorer_enter_dir(cl, ctx_file);
                            }
                        }
                        else if (my_strcmp(sel, "Rename") == 0) {
                            if (expl_drive == 0 && ctx_file_idx >= 0) explorer_start_rename(ctx_file_idx);
                        }
                        else if (my_strcmp(sel, "Copy") == 0) {
                            if (expl_drive == 0) clipboard_copy_file(ctx_file, 0);
                        }
                        else if (my_strcmp(sel, "Cut") == 0 || my_strcmp(sel, "Move") == 0) {
                            if (expl_drive == 0) clipboard_copy_file(ctx_file, 1);
                        }
                        else if (my_strcmp(sel, "Paste") == 0) {
                            if (expl_drive == 0) clipboard_paste_file();
                        }
                        else if (my_strcmp(sel, "Delete") == 0) {
                            if (expl_drive == 0) file_delete(ctx_file);
                        }
                        else if (my_strcmp(sel, "Send to Desktop") == 0) {
                            int d_cl = 0;
                            user_ensure_dirs(&d_cl, 0, 0);
                            if (d_cl < 0) d_cl = 0;
                            if (expl_drive > 0) {
                                explorer_copy_cd_to_dir(ctx_file_idx, d_cl);
                                desktop_add_file_icon(ctx_file, d_cl);
                            } else {
                                int cl = fat_find_dir_in(expl_dir_clust, ctx_file);
                                if (cl > 0) {
                                    int sx = 200 + (num_desk_icons % 5) * 86;
                                    int sy = 20 + (num_desk_icons / 5) * 85;
                                    desktop_add_icon(sx, sy, DESK_SHORTCUT, APP_EXPLORER, ctx_file, ctx_file, expl_dir_clust);
                                } else {
                                    if (expl_dir_clust != d_cl) {
                                        static u8 send_desk_buf[128 * 1024];
                                        int sz = fat_read_file_in(expl_dir_clust, ctx_file, send_desk_buf, (int)sizeof(send_desk_buf));
                                        if (sz >= 0) {
                                            fat_write_file_in(d_cl, ctx_file, send_desk_buf, sz);
                                            fat_flush_to_hdd();
                                        }
                                    }
                                    desktop_add_file_icon(ctx_file, d_cl);
                                }
                            }
                        }
                        else if (my_strcmp(sel, "New Folder") == 0) {
                            char fnm[16];
                            for (int n = 1; n <= 99; n++) {
                                char nb[8]; itoa(nb, (u32)n);
                                my_strcpy(fnm, "DIR"); my_strcat(fnm, nb);
                                if (!fat_exists_in(expl_dir_clust, fnm)) break;
                            }
                            if (fat_mkdir_in(expl_dir_clust, fnm) > 0) {
                                explorer_start_rename_by_name(fnm);
                            }
                        }
                        else if (my_strcmp(sel, "New Text File") == 0) {
                            char fnm[16];
                            for (int n = 1; n <= 99; n++) {
                                char nb[8]; itoa(nb, (u32)n);
                                my_strcpy(fnm, "NOTE"); my_strcat(fnm, nb); my_strcat(fnm, ".TXT");
                                if (!fat_exists_in(expl_dir_clust, fnm)) break;
                            }
                            if (fat_write_file_in(expl_dir_clust, fnm, (const u8*)"", 0) == 0) {
                                fat_flush_to_hdd();
                                explorer_start_rename_by_name(fnm);
                            }
                        }
                        else if (my_strcmp(sel, "New Note") == 0) {
                            open_app(APP_NOTEPAD);
                        }
                        else if (my_strcmp(sel, "Refresh") == 0) {
                            /* automatic next frame */
                        }
                        else { /* Properties */
                            if (expl_drive > 0) {
                                char nm[32], ftype[24];
                                u32 fsz = 0;
                                int is_dir = 0;
                                if (explorer_get_cd_entry_info(ctx_file_idx, nm, &fsz, ftype, &is_dir)) {
                                    open_file_props(nm, fsz, ftype, 0);
                                }
                            } else {
                                for (int k = 0; ; k++) {
                                    u8* e = explorer_get_c_entry(expl_dir_clust, k);
                                    if (!e) break;
                                    char nm[14];
                                    explorer_format_83_name(e, nm);
                                    if (my_strcmp(nm, ctx_file) != 0) continue;
                                    u32 fsz = e[28] | (e[29] << 8) | (e[30] << 16) | (e[31] << 24);
                                    int fcl = e[26] | (e[27] << 8);
                                    int nclust = 0; int cl2 = fcl;
                                    int end_mark = is_fat16 ? 0xFFF8 : 0xFF8;
                                    while (cl2 >= 2 && cl2 < end_mark && nclust < 1000) { nclust++; cl2 = fat_get(cl2); }
                                    const char* fty = "Data File";
                                    if (e[11] & 0x10) fty = "Folder";
                                    else if (e[8] == 'T' && e[9] == 'X' && e[10] == 'T') fty = "Text File";
                                    else if (e[8] == 'I' && e[9] == 'N' && e[10] == 'F') fty = "INF Driver";
                                    else if (e[8] == 'B' && e[9] == 'I' && e[10] == 'N') fty = "Binary";
                                    else if (e[8] == 'B' && e[9] == 'M' && e[10] == 'P') fty = "Bitmap Image";
                                    open_file_props(ctx_file, fsz, fty, nclust);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            ctx_open = 0;
            goto input_done;
        }
        if (left_click) ctx_open = 0;

        if (left_click) {
            if (desk_renaming >= 0) desktop_commit_rename();
            int ty = fh - TASKBAR_H;

            if (vol_popup_open) {
                int vw = 68, vh = 152;
                int vx = fw - vw - 6;
                int vy = ty - vh - 2;
                if (mx >= vx && mx < vx + vw && my >= vy && my < vy + vh) {
                    /* Mute button */
                    if (mx >= vx + 8 && mx < vx + vw - 8 && my >= vy + 122 && my < vy + 144) {
                        if (sound_is_available()) sound_set_muted(!sound_is_muted());
                    } else if (my >= vy + 22 && my <= vy + 118) {
                        int ty0 = vy + 26, th = 88;
                        int pct = ((ty0 + th - my) * 100) / th;
                        if (pct < 0) pct = 0;
                        if (pct > 100) pct = 100;
                        sound_set_volume(pct);
                        if (pct > 0 && sound_is_available()) sound_set_muted(0);
                        snd_queue(SOUND_CLICK);
                    }
                    goto input_done;
                }
                vol_popup_open = 0;
            }

            if (cal_popup_open) {
                int cw = 268, ch = 210;
                int cx = fw - cw - 6;
                int cy = ty - ch - 2;
                if (mx >= cx && mx < cx + cw && my >= cy && my < cy + ch) {
                    if (my >= cy + 43 && my < cy + 67) {
                        if (mx < cx + 32) {
                            cal_view_month--;
                            if (cal_view_month < 1) { cal_view_month = 12; cal_view_year--; }
                        } else if (mx >= cx + cw - 32) {
                            cal_view_month++;
                            if (cal_view_month > 12) { cal_view_month = 1; cal_view_year++; }
                        }
                    }
                    goto input_done;
                }
                cal_popup_open = 0;
            }

            if (start_menu) {
                int mh = MENU_N * MENU_IH + 6, mw = 146, mmx = 2, mmy = ty - mh;
                if (mx >= mmx && mx < mmx + mw && my >= mmy && my < ty) {
                    int item = (my - mmy - 3) / MENU_IH;
                    start_menu = 0;
                    if (item >= 0 && item < MENU_N && menu_items[item][0] != '-') {
                        switch (item) {
                            case 0: open_app(APP_PAINT); break;
                            case 1: open_app(APP_NOTEPAD); break;
                            case 2: open_app(APP_CALC); break;
                            case 3: open_app(APP_TASKMGR); break;
                            case 4: open_app(APP_TERMINAL); break;
                            case 5: open_app(APP_EXPLORER); break;
                            case 6: open_app(APP_CTRLPANEL); break;
                            case 7: open_app(APP_MEDIAPLAYER); break;
                            case 8: open_app(APP_DOOM); break;
                            case 9: open_app(APP_RECYCLEBIN); break;
                            case 10: open_app(APP_SETUP); break;
                            case 11: open_app(APP_BRICKVER); break;
                            case 12: open_app(APP_RUN); break;
                            case 14: snd_queue(SOUND_LOGOUT); user_logged_in = 0; break; /* Wyloguj */
                            case 15: initiate_graceful_restart(); break;
                            case 16: initiate_graceful_shutdown(); break;
                        }
                    }
                } else {
                    start_menu = 0;
                }
                goto input_done;
            }

            if (mx >= 2 && mx < 70 && my > ty + 2) {
                start_menu = !start_menu;
                goto input_done;
            }

            /* Tray volume icon click -> toggle volume popup; clock click -> toggle calendar popup */
            {
                char rtc_tmp[10];
                get_rtc_time(rtc_tmp);
                int tray_w = gui_str_width(rtc_tmp) + 36;
                int tray_x = fw - tray_w - 4;
                if (mx >= tray_x && mx < tray_x + 22 && my > ty + 2) {
                    vol_popup_open = !vol_popup_open;
                    cal_popup_open = 0;
                    start_menu = 0;
                    goto input_done;
                }
                if (mx >= tray_x + 22 && mx < fw - 4 && my > ty + 2) {
                    cal_popup_open = !cal_popup_open;
                    if (cal_popup_open) get_rtc_date(0, &cal_view_month, &cal_view_year);
                    vol_popup_open = 0;
                    start_menu = 0;
                    goto input_done;
                }
            }

            {
                int bx = 74, btn_w = 115;
                for (int i = 0; i < nwins; i++) {
                    if (bx + btn_w > fw - 100) break;
                    if (mx >= bx && mx < bx + btn_w - 4 && my > ty + 3) {
                        if (wins[i].minimized) {
                            wins[i].minimized = 0;
                            win_raise(i);
                        } else if (i == nwins - 1) {
                            wins[i].minimized = 1;
                        } else {
                            win_raise(i);
                        }
                        goto input_done;
                    }
                    bx += btn_w;
                }
                if (doom_is_running() && bx + btn_w <= fw - 100) {
                    if (mx >= bx && mx < bx + btn_w - 4 && my > ty + 3) {
                        open_app(APP_DOOM);
                        goto input_done;
                    }
                }
            }

            {
                int over_win = 0;
                for (int wi = nwins - 1; wi >= 0; wi--) {
                    if (!wins[wi].visible || wins[wi].minimized) continue;
                    if (mx >= wins[wi].x && mx < wins[wi].x + wins[wi].w &&
                        my >= wins[wi].y && my < wins[wi].y + wins[wi].h) {
                        over_win = 1;
                        break;
                    }
                }
                int icon_hit = -1;
                if (!over_win) {
                    for (int i = 0; i < num_desk_icons; i++) {
                        struct DesktopIcon* d = &desk_icons[i];
                        if (d->kind == DESK_APP && d->app_id == APP_SETUP && !iso_boot_mode) continue;
                        int cx_ = d->x + 18;
                        if (mx >= cx_ - 32 && mx < cx_ + 32 && my >= d->y && my < d->y + 70) {
                            icon_hit = i;
                            break;
                        }
                    }
                }
                if (icon_hit >= 0) {
                    if (icon_hit == desk_last && (ticks - desk_last_t < 80)) {
                        extern void serial_print(const char*);
                        serial_print("[WM] dblclick gap=");
                        serial_print_dec((u32)(ticks - desk_last_t));
                        serial_print("\n");
                        desktop_open_icon(icon_hit);
                        desk_sel = -1;
                        drag_icon = -1;
                    } else {
                        extern void serial_print(const char*);
                        serial_print("[WM] icon click, prev=");
                        serial_print_dec((u32)desk_last);
                        serial_print(" gap=");
                        serial_print_dec((u32)(ticks - desk_last_t));
                        serial_print("\n");
                        desk_sel = icon_hit;
                        drag_icon = icon_hit;
                        drag_icon_ox = mx - desk_icons[icon_hit].x;
                        drag_icon_oy = my - desk_icons[icon_hit].y;
                        drag_icon_sx = mx;
                        drag_icon_sy = my;
                        drag_icon_moved = 0;
                    }
                    desk_last = icon_hit;
                    desk_last_t = ticks;
                    goto input_done;
                } else {
                    desk_sel = -1;
                }
            }

            for (int i = nwins - 1; i >= 0; i--) {
                if (!wins[i].visible || wins[i].minimized) continue;
                struct Window* w = &wins[i];
                if (mx < w->x || mx >= w->x + w->w || my < w->y || my >= w->y + w->h) continue;

                if (win_close_hit(w, mx, my)) {
                    int is_note = (w->app_id == APP_NOTEPAD);
                    int is_paint = (w->app_id == APP_PAINT);
                    int dirty_warn = (is_note && note_dirty) || (is_paint && paint_dirty);
                    if (dirty_warn && w->app_state != 99) {
                        w->app_state = 99;
                        snd_queue(SOUND_WARNING);
                        break;
                    }
                    win_close(i);
                    break;
                }

                if (w->app_state == 99) {
                    int wdx = w->x + w->w / 2 - 125, wdy = w->y + w->h / 2 - 47;
                    if (mx >= wdx + 16 && mx < wdx + 82 && my >= wdy + 58 && my < wdy + 82) {
                        if (w->app_id == APP_NOTEPAD) { note_save(); note_active = 0; note_dirty = 0; }
                        else if (w->app_id == APP_PAINT) { save_paint_bmp(); paint_dirty = 0; }
                        for (int j = i; j < nwins - 1; j++) wins[j] = wins[j + 1];
                        nwins--;
                        break;
                    }
                    if (mx >= wdx + 92 && mx < wdx + 158 && my >= wdy + 58 && my < wdy + 82) {
                        if (w->app_id == APP_NOTEPAD) { note_active = 0; note_dirty = 0; }
                        if (w->app_id == APP_PAINT) paint_dirty = 0;
                        for (int j = i; j < nwins - 1; j++) wins[j] = wins[j + 1];
                        nwins--;
                        break;
                    }
                    if (mx >= wdx + 168 && mx < wdx + 234 && my >= wdy + 58 && my < wdy + 82) {
                        w->app_state = 0;
                        break;
                    }
                    break;
                }

                if (win_max_hit(w, mx, my)) {
                    if (!w->maximized) {
                        w->prev_x = w->x; w->prev_y = w->y; w->prev_w = w->w; w->prev_h = w->h;
                        w->x = 0; w->y = 0; w->w = fw; w->h = fh - TASKBAR_H;
                        w->maximized = 1;
                    } else {
                        w->x = w->prev_x; w->y = w->prev_y; w->w = w->prev_w; w->h = w->prev_h;
                        w->maximized = 0;
                    }
                    win_raise(i);
                    break;
                }

                if (win_min_hit(w, mx, my)) {
                    w->minimized = 1;
                    if (w->app_id == APP_NOTEPAD) note_active = 0;
                    if (w->app_id == APP_TERMINAL) term_active = 0;
                    if (w->app_id == APP_CALC) calc_active = 0;
                    break;
                }

                if (!w->maximized && mx >= w->x + w->w - 16 && mx < w->x + w->w &&
                    my >= w->y + w->h - 16 && my < w->y + w->h) {
                    resize_ox = (w->x + w->w) - mx;
                    resize_oy = (w->y + w->h) - my;
                    win_raise(i);
                    resize_win = nwins - 1;
                    break;
                }

                if (my >= w->y + BORDER && my <= w->y + BORDER + TITLEBAR_H) {
                    drag_win = i;
                    drag_ox = mx - w->x;
                    drag_oy = my - w->y;
                    win_raise(i);
                    drag_win = nwins - 1;
                    if (wins[drag_win].app_id == APP_NOTEPAD) { note_active = 1; term_active = 0; calc_active = 0; }
                    if (wins[drag_win].app_id == APP_TERMINAL) { term_active = 1; note_active = 0; calc_active = 0; }
                    if (wins[drag_win].app_id == APP_CALC) { calc_active = 1; note_active = 0; term_active = 0; }
                    break;
                }

                win_raise(i);
                struct Window* wt = &wins[nwins - 1];
                if (wt->app_id == APP_PAINT) {
                    paint_click(wt, mx, my);
                } else if (wt->app_id == APP_NOTEPAD) {
                    note_active = 1; term_active = 0; calc_active = 0;
                    notepad_click(wt, mx, my);
                } else if (wt->app_id == APP_CALC) {
                    calc_active = 1; note_active = 0; term_active = 0;
                    calc_click(wt, mx, my);
                } else if (wt->app_id == APP_TERMINAL) {
                    term_active = 1; note_active = 0; calc_active = 0;
                } else if (wt->app_id == APP_CTRLPANEL) {
                    ctrlpanel_click(wt, mx, my);
                } else if (wt->app_id == APP_EXPLORER) {
                    explorer_click(wt, mx, my);
                    if (wt->app_state == 1) {
                        int hy = win_client_y(wt) + 22;
                        if (my >= hy + 16) {
                            int f_idx = (my - (hy + 16)) / 16;
                            if (expl_drive == 0) {
                                u8* e = 0;
                                char nm[48];
                                if (fat_get_entry_name_in(expl_dir_clust, f_idx, nm, 48, &e) && e) {
                                    expl_drag_pending = 1;
                                    expl_drag_active = 0;
                                    expl_drag_idx = f_idx;
                                    expl_drag_sx = mx;
                                    expl_drag_sy = my;
                                    my_strcpy(expl_drag_name, nm);
                                    expl_drag_is_dir = (e[11] & 0x10) != 0;
                                }
                            } else {
                                char nm[32], ftype[24];
                                u32 fsz = 0;
                                int is_dir = 0;
                                if (explorer_get_cd_entry_info(f_idx, nm, &fsz, ftype, &is_dir)) {
                                    expl_drag_pending = 1;
                                    expl_drag_active = 0;
                                    expl_drag_idx = f_idx;
                                    expl_drag_sx = mx;
                                    expl_drag_sy = my;
                                    my_strcpy(expl_drag_name, nm);
                                    expl_drag_is_dir = is_dir;
                                }
                            }
                        }
                    }
                } else if (wt->app_id == APP_FILEPROPS) {
                    if (fileprops_click(wt, mx, my)) nwins--;
                } else if (wt->app_id == APP_SAVEAS) {
                    saveas_click(wt, mx, my);
                } else if (wt->app_id == APP_BRICKVER) {
                    brickver_click(wt, mx, my);
                } else if (wt->app_id == APP_RUN) {
                    run_click(wt, mx, my);
                } else if (wt->app_id == APP_SETUP) {
                    setup_click(wt, mx, my);
                } else if (wt->app_id == APP_SETUP_WARN) {
                    setup_warn_click(wt, mx, my);
                } else if (wt->app_id == APP_RES_CONFIRM) {
                    res_confirm_click(wt, mx, my);
                } else if (wt->app_id == APP_TASKMGR) {
                    taskmgr_click(wt, mx, my);
                } else if (wt->app_id == APP_BMPVIEW) {
                    bmpview_click(wt, mx, my);
                    taskmgr_click(wt, mx, my);
                } else if (wt->app_id == APP_MEDIAPLAYER) {
                    mediaplayer_click(wt, mx, my);
                } else if (wt->app_id == APP_RECYCLEBIN) {
                    recyclebin_click(wt, mx, my);
                } else if (wt->app_id == APP_IMGOPEN) {
                    imgopen_click(wt, mx, my);
                }
                break;
            }
        }

        if (expl_drag_pending && (mouse_btn & 1)) {
            int ddx = mouse_x - expl_drag_sx; if (ddx < 0) ddx = -ddx;
            int ddy = mouse_y - expl_drag_sy; if (ddy < 0) ddy = -ddy;
            if (ddx > 6 || ddy > 6) expl_drag_active = 1;
        }

        if (!(mouse_btn & 1)) {
            drag_win = -1;
            resize_win = -1;

            if (expl_drag_active && expl_drag_name[0]) {
                struct Window* dw = win_at_point(mouse_x, mouse_y);
                if (!dw && mouse_y < fh - TASKBAR_H && !expl_drag_is_dir) {
                    /* Drop Explorer file onto Desktop */
                    int d_cl = 0;
                    user_ensure_dirs(&d_cl, 0, 0);
                    if (d_cl < 0) d_cl = 0;
                    if (expl_dir_clust != d_cl && fat_exists_in(d_cl, expl_drag_name)) {
                        my_strcpy(ow_name, expl_drag_name);
                        ow_src_clust = expl_dir_clust;
                        ow_dst_clust = d_cl;
                        ow_delete_src = (expl_drive == 0);
                        ow_remove_desk_idx = -1;
                        ow_cd_idx = (expl_drive > 0) ? expl_drag_idx : -1;
                        ow_add_desk_x = mouse_x - 18;
                        ow_add_desk_y = mouse_y - 18;
                        ow_open = 1;
                    } else {
                        int ok_added = 1;
                        if (expl_drive > 0) {
                            explorer_copy_cd_to_dir(expl_drag_idx, d_cl);
                            ok_added = fat_exists_in(d_cl, expl_drag_name);
                        } else if (expl_dir_clust != d_cl) {
                            ok_added = (dnd_move_c_file(expl_dir_clust, expl_drag_name, d_cl) == 0);
                        }
                        if (ok_added) {
                            int exists_icon = 0;
                            for (int k = 0; k < num_desk_icons; k++) {
                                if (desk_icons[k].kind == DESK_FILE && desk_icons[k].dir_clust == d_cl &&
                                    my_strcmp(desk_icons[k].target, expl_drag_name) == 0) {
                                    exists_icon = 1; break;
                                }
                            }
                            if (!exists_icon) {
                                desktop_add_icon(mouse_x - 18, mouse_y - 18, DESK_FILE,
                                    is_ext_ci(expl_drag_name, "BMP") ? APP_BMPVIEW : APP_NOTEPAD,
                                    expl_drag_name, expl_drag_name, d_cl);
                            }
                        }
                    }
                } else if (dw && dw->app_id == APP_NOTEPAD && !expl_drag_is_dir) {
                    if (expl_drive > 0) explorer_open_cd_entry(expl_drag_idx);
                    else open_file_in_notepad_at(expl_drag_name, expl_dir_clust);
                } else if (dw && dw->app_id == APP_BMPVIEW && !expl_drag_is_dir && is_ext_ci(expl_drag_name, "BMP")) {
                    if (expl_drive > 0) explorer_open_cd_entry(expl_drag_idx);
                    else open_bmp_viewer_at(expl_drag_name, expl_dir_clust);
                } else if (dw && dw->app_id == APP_EXPLORER && dw->app_state == 1 && expl_drive == 0 && !expl_drag_is_dir) {
                    int hy = win_client_y(dw) + 22;
                    if (mouse_y >= hy + 16) {
                        int target_idx = (mouse_y - (hy + 16)) / 16;
                        u8* te = explorer_get_c_entry(expl_dir_clust, target_idx);
                        if (te && (te[11] & 0x10)) {
                            int sub_cl = te[26] | (te[27] << 8);
                            if (sub_cl > 0 && sub_cl != expl_dir_clust) {
                                if (fat_exists_in(sub_cl, expl_drag_name)) {
                                    my_strcpy(ow_name, expl_drag_name);
                                    ow_src_clust = expl_dir_clust;
                                    ow_dst_clust = sub_cl;
                                    ow_delete_src = 1;
                                    ow_remove_desk_idx = -1;
                                    ow_cd_idx = -1;
                                    ow_add_desk_x = -1;
                                    ow_open = 1;
                                } else {
                                    dnd_move_c_file(expl_dir_clust, expl_drag_name, sub_cl);
                                }
                            }
                        }
                    }
                }
            }
            expl_drag_pending = 0;
            expl_drag_active = 0;

            if (drag_icon >= 0 && drag_icon_moved && drag_icon < num_desk_icons) {
                struct DesktopIcon* di = &desk_icons[drag_icon];
                struct Window* dw = win_at_point(mouse_x, mouse_y);
                int handled_drop = 0;
                if (dw && di->kind == DESK_FILE) {
                    if (dw->app_id == APP_NOTEPAD && !is_ext_ci(di->target, "BMP")) {
                        open_file_in_notepad_at(di->target, di->dir_clust);
                        handled_drop = 1;
                    } else if (dw->app_id == APP_BMPVIEW && is_ext_ci(di->target, "BMP")) {
                        open_bmp_viewer_at(di->target, di->dir_clust);
                        handled_drop = 1;
                    } else if (dw->app_id == APP_EXPLORER && dw->app_state == 1 && expl_drive == 0) {
                        if (di->dir_clust != expl_dir_clust) {
                            if (fat_exists_in(expl_dir_clust, di->target)) {
                                my_strcpy(ow_name, di->target);
                                ow_src_clust = di->dir_clust;
                                ow_dst_clust = expl_dir_clust;
                                ow_delete_src = 1;
                                ow_remove_desk_idx = drag_icon;
                                ow_cd_idx = -1;
                                ow_add_desk_x = -1;
                                ow_open = 1;
                                handled_drop = 1;
                            } else {
                                if (dnd_move_c_file(di->dir_clust, di->target, expl_dir_clust) == 0) {
                                    desktop_remove_icon_only(drag_icon);
                                    handled_drop = 2;
                                }
                            }
                        } else {
                            handled_drop = 1;
                        }
                    }
                }
                if (!handled_drop && !dw && di->kind == DESK_FILE) {
                    for (int k = 0; k < num_desk_icons; k++) {
                        if (k == drag_icon) continue;
                        struct DesktopIcon* df = &desk_icons[k];
                        if (df->kind == DESK_FOLDER || (df->kind == DESK_SHORTCUT && df->app_id == APP_EXPLORER && df->target[0])) {
                            if (mouse_x >= df->x - 10 && mouse_x < df->x + 54 && mouse_y >= df->y && mouse_y < df->y + 64) {
                                int f_cl = fat_find_dir_in(df->dir_clust, df->target);
                                if (f_cl > 0 && f_cl != di->dir_clust) {
                                    if (fat_exists_in(f_cl, di->target)) {
                                        my_strcpy(ow_name, di->target);
                                        ow_src_clust = di->dir_clust;
                                        ow_dst_clust = f_cl;
                                        ow_delete_src = 1;
                                        ow_remove_desk_idx = drag_icon;
                                        ow_cd_idx = -1;
                                        ow_add_desk_x = -1;
                                        ow_open = 1;
                                        handled_drop = 1;
                                    } else {
                                        if (dnd_move_c_file(di->dir_clust, di->target, f_cl) == 0) {
                                            desktop_remove_icon_only(drag_icon);
                                            handled_drop = 2;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                }
                if (handled_drop == 1) {
                    desktop_snap_free_slot(drag_icon_sx - drag_icon_ox, drag_icon_sy - drag_icon_oy, drag_icon, &di->x, &di->y);
                } else if (handled_drop == 0) {
                    int gx = di->x, gy = di->y;
                    desktop_snap_free_slot(gx, gy, drag_icon, &di->x, &di->y);
                }
                desk_last = -1; /* do not count drag release as double-click */
            }
            drag_icon = -1;
            drag_icon_moved = 0;
        }

        if (drag_icon >= 0 && drag_icon < num_desk_icons && (mouse_btn & 1)) {
            int ddx = mouse_x - drag_icon_sx;
            int ddy = mouse_y - drag_icon_sy;
            if (ddx < 0) ddx = -ddx;
            if (ddy < 0) ddy = -ddy;
            if (drag_icon_moved || ddx > 4 || ddy > 4) {
                drag_icon_moved = 1;
                int nx = mouse_x - drag_icon_ox;
                int ny = mouse_y - drag_icon_oy;
                if (nx < 4) nx = 4;
                if (nx > fw - 56) nx = fw - 56;
                if (ny < 4) ny = 4;
                if (ny > fh - TASKBAR_H - 60) ny = fh - TASKBAR_H - 60;
                desk_icons[drag_icon].x = nx;
                desk_icons[drag_icon].y = ny;
            }
        }

        if (resize_win >= 0 && resize_win < nwins && (mouse_btn & 1)) {
            int nw = (mouse_x - wins[resize_win].x) + resize_ox;
            int nh = (mouse_y - wins[resize_win].y) + resize_oy;
            if (nw < 160) nw = 160;
            if (nh < 100) nh = 100;
            if (wins[resize_win].x + nw > fw) nw = fw - wins[resize_win].x;
            if (wins[resize_win].y + nh > fh) nh = fh - wins[resize_win].y;
            wins[resize_win].w = nw;
            wins[resize_win].h = nh;
        }

        if (drag_win >= 0 && drag_win < nwins && (mouse_btn & 1)) {
            if (!wins[drag_win].maximized) {
                wins[drag_win].x = mouse_x - drag_ox;
                wins[drag_win].y = mouse_y - drag_oy;
                if (wins[drag_win].x < 0) wins[drag_win].x = 0;
                if (wins[drag_win].y < 0) wins[drag_win].y = 0;
                if (wins[drag_win].x + wins[drag_win].w > fw) wins[drag_win].x = fw - wins[drag_win].w;
                if (wins[drag_win].y > fh - 24) wins[drag_win].y = fh - 24;
            }
        }

    input_done:
        {
            int lmx = mouse_x, lmy = mouse_y;
            cursor_is_link = 0;
            int ty2 = fh - TASKBAR_H;

            if (lmy > ty2 && lmy < fh && lmx > 0 && lmx < fw) cursor_is_link = 1;

            if (!cursor_is_link && lmy < ty2) {
                for (int ci = 0; ci < num_desk_icons && !cursor_is_link; ci++) {
                    struct DesktopIcon* d = &desk_icons[ci];
                    int cx_ = d->x + 18;
                    if (lmx >= cx_ - 32 && lmx < cx_ + 32 && lmy >= d->y && lmy < d->y + 70) cursor_is_link = 1;
                }
            }

            if (!cursor_is_link && ctx_open) {
                int cmw = 140, cmh = ctx_item_count * 20 + 4;
                int cpx = ctx_x, cpy = ctx_y;
                if (cpx + cmw > fw) cpx = fw - cmw - 2;
                if (cpy + cmh > fh - TASKBAR_H) cpy = fh - TASKBAR_H - cmh - 2;
                if (lmx >= cpx && lmx < cpx + cmw && lmy >= cpy && lmy < cpy + cmh) cursor_is_link = 1;
            }

            if (!cursor_is_link) {
                for (int wi = 0; wi < nwins && !cursor_is_link; wi++) {
                    if (!wins[wi].visible || wins[wi].minimized) continue;
                    struct Window* ww = &wins[wi];
                    if (win_close_hit(ww, lmx, lmy) || win_max_hit(ww, lmx, lmy) || win_min_hit(ww, lmx, lmy)) cursor_is_link = 1;
                }
            }

            if (!cursor_is_link && nwins > 0) {
                struct Window* wt = &wins[nwins - 1];
                if (wt->visible && !wt->minimized) {
                    if (wt->app_state == 99) {
                        int wdx = wt->x + wt->w / 2 - 125, wdy = wt->y + wt->h / 2 - 47;
                        if (lmx >= wdx + 16 && lmx < wdx + 234 && lmy >= wdy + 58 && lmy < wdy + 82) cursor_is_link = 1;
                    } else if (wt->app_id == APP_PAINT) {
                        cursor_is_link = paint_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_NOTEPAD) {
                        cursor_is_link = notepad_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_CALC) {
                        cursor_is_link = calc_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_CTRLPANEL) {
                        cursor_is_link = ctrlpanel_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_EXPLORER) {
                        cursor_is_link = explorer_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_FILEPROPS) {
                        cursor_is_link = fileprops_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_SAVEAS) {
                        cursor_is_link = saveas_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_BRICKVER) {
                        cursor_is_link = brickver_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_RUN) {
                        cursor_is_link = run_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_SETUP) {
                        cursor_is_link = setup_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_SETUP_WARN) {
                        cursor_is_link = setup_warn_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_RES_CONFIRM) {
                        cursor_is_link = res_confirm_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_TASKMGR) {
                        cursor_is_link = taskmgr_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_RECYCLEBIN) {
                        cursor_is_link = recyclebin_is_hover_link(wt, lmx, lmy);
                    } else if (wt->app_id == APP_IMGOPEN) {
                        cursor_is_link = imgopen_is_hover_link(wt, lmx, lmy);
                    }
                }
            }

            if (!cursor_is_link && start_menu) {
                int ty3 = fh - TASKBAR_H;
                int smh = MENU_N * MENU_IH + 6, smw = 146, smx = 2, smy = ty3 - smh;
                if (lmx >= smx + 20 && lmx < smx + smw && lmy >= smy && lmy < ty3) cursor_is_link = 1;
            }
        }

        /* Alt+Tab Switcher logic */
        int at_total = nwins + (doom_is_running() ? 1 : 0);
        if (alt_tab_pending) {
            alt_tab_pending = 0;
            if (at_total > 0) {
                if (!alttab_open) {
                    alttab_open = 1;
                    alttab_idx = (at_total > 1) ? 1 : 0;
                } else {
                    alttab_idx = (alttab_idx + 1) % at_total;
                }
            }
        }
        if (alttab_open && !alt_held) {
            alttab_open = 0;
            if (at_total > 0) {
                int sel = alttab_idx % at_total;
                if (doom_is_running() && sel == nwins) {
                    open_app(APP_DOOM);
                } else if (sel >= 0 && sel < nwins) {
                    int target_idx = nwins - 1 - sel;
                    wins[target_idx].minimized = 0;
                    wins[target_idx].visible = 1;
                    win_raise(target_idx);
                }
            }
        }
        if (alttab_open && at_total > 0) {
            int item_w = 110, item_h = 44;
            int pw = at_total * item_w + 20;
            if (pw > fw - 40) pw = fw - 40;
            int ph = item_h + 34;
            int px = (fw - pw) / 2, py = (fh - ph) / 2;
            gui_rect(px, py, pw, ph, 0xC0C0C0);
            gui_hline(px, py, pw, 0xFFFFFF); gui_vline(px, py, ph, 0xFFFFFF);
            gui_hline(px, py + ph - 1, pw, 0x404040); gui_vline(px + pw - 1, py, ph, 0x404040);
            gui_print("Switch Task (Alt+Tab):", px + 10, py + 6, 0x000080);

            for (int k = 0; k < at_total; k++) {
                int ix = px + 10 + k * item_w;
                int iy = py + 24;
                if (ix + item_w > px + pw - 6) break;
                int sel = (k == (alttab_idx % at_total));
                gui_rect(ix, iy, item_w - 6, item_h, sel ? 0x000080 : 0xD4D0C8);
                const char* ttl = (doom_is_running() && k == nwins) ? "DOOM" : wins[nwins - 1 - k].title;
                gui_print_clipped(ttl, ix + 6, iy + 14, sel ? 0xFFFFFF : 0x000000, ix + item_w - 10);
            }
        }

        draw_cursor(mouse_x, mouse_y);
        gui_flip();
        last_btn = mouse_btn;
        drv_sound_tick();
        mediaplayer_tick();
        /* Play deferred sound AFTER flip so the UI is already visible */
        if (pending_sound >= 0) {
            int s = pending_sound;
            pending_sound = -1;
            sound_play(s);
        }
        __asm__ volatile("hlt");
    }
}
