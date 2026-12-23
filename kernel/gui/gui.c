#include "gui.h"
#include "emoji_data.h"

static int clip_enabled = 0;
static int clip_x1 = 0, clip_y1 = 0, clip_x2 = 800, clip_y2 = 600;
static struct LoadedFont* active_font = 0;

void gui_set_active_font(struct LoadedFont* f) {
    active_font = f;
}

static inline struct LoadedFont* cur_font(void) {
    if (active_font) return active_font;
    return (font_loaded && sys_font) ? sys_font : 0;
}

void gui_set_clip(int x, int y, int w, int h) {
    clip_enabled = 1;
    clip_x1 = x;
    clip_y1 = y;
    clip_x2 = x + w;
    clip_y2 = y + h;
    if (clip_x1 < 0) clip_x1 = 0;
    if (clip_y1 < 0) clip_y1 = 0;
    if (clip_x2 > fw) clip_x2 = fw;
    if (clip_y2 > fh) clip_y2 = fh;
}

void gui_reset_clip(void) {
    clip_enabled = 0;
}

void gui_pixel(int x, int y, u32 c) {
    if (!backbuf) return;
    if (clip_enabled) {
        if (x < clip_x1 || x >= clip_x2 || y < clip_y1 || y >= clip_y2) return;
    } else {
        if (x < 0 || x >= fw || y < 0 || y >= fh) return;
    }
    u8* p = backbuf + y * fpitch + x * (fbpp / 8);
    p[0] = c & 0xFF; p[1] = (c >> 8) & 0xFF; p[2] = (c >> 16) & 0xFF;
    if (fbpp == 32) p[3] = 0;
}

void gui_rect(int x, int y, int w, int h, u32 c) {
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) gui_pixel(x + i, y + j, c);
    }
}

void gui_hline(int x, int y, int w, u32 c) {
    for (int i = 0; i < w; i++) gui_pixel(x + i, y, c);
}

void gui_vline(int x, int y, int h, u32 c) {
    for (int j = 0; j < h; j++) gui_pixel(x, y + j, c);
}

static u32 gui_get_pixel(int x, int y) {
    if (!backbuf || x < 0 || x >= fw || y < 0 || y >= fh) return 0;
    u8* p = backbuf + y * fpitch + x * (fbpp / 8);
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16);
}

static void gui_blend_argb(int x, int y, u32 argb, u32 bg_override) {
    u32 a = (argb >> 24) & 0xFF;
    if (a == 0) return;
    if (a == 255) {
        gui_pixel(x, y, argb & 0xFFFFFF);
        return;
    }
    u32 dst = (bg_override != 0xFFFFFFFF) ? bg_override : gui_get_pixel(x, y);
    u32 sr = (argb >> 16) & 0xFF, sg = (argb >> 8) & 0xFF, sb = argb & 0xFF;
    u32 dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    u32 ia = 255 - a;
    u32 rr = (sr * a + dr * ia) / 255;
    u32 rg = (sg * a + dg * ia) / 255;
    u32 rb = (sb * a + db * ia) / 255;
    gui_pixel(x, y, (rr << 16) | (rg << 8) | rb);
}

void gui_draw_emoji16(int idx, int px, int py, u32 bg) {
    if (idx < 0 || idx >= EMOJI_COUNT) return;
    if (bg != 0xFFFFFFFF) gui_rect(px, py, 16, 16, bg);
    const u32* data = emoji_16[idx];
    for (int r = 0; r < 16; r++) {
        for (int c = 0; c < 16; c++) {
            gui_blend_argb(px + c, py + r, data[r * 16 + c], bg);
        }
    }
}

void gui_draw_emoji24(int idx, int px, int py) {
    if (idx < 0 || idx >= EMOJI_COUNT) return;
    const u32* data = emoji_24[idx];
    for (int r = 0; r < 24; r++) {
        for (int c = 0; c < 24; c++) {
            gui_blend_argb(px + c, py + r, data[r * 24 + c], 0xFFFFFFFF);
        }
    }
}

const char* gui_emoji_name(int idx) {
    if (idx < 0 || idx >= EMOJI_COUNT) return "";
    return emoji_names[idx];
}

int gui_emoji_count(void) {
    return EMOJI_COUNT;
}

int gui_char(char ch, int px, int py, u32 fg, u32 bg) {
    u8 uc = (u8)ch;
    if (uc >= EMOJI_CHAR_BASE && uc < EMOJI_CHAR_BASE + EMOJI_COUNT) {
        gui_draw_emoji16(uc - EMOJI_CHAR_BASE, px, py, bg);
        return 15;
    }
    struct LoadedFont* lf = cur_font();
    if (lf) {
        int w = lf->width[uc];
        if (w == 0) w = lf->def_width ? lf->def_width : 8;
        int h = lf->height;
        if (bg != 0xFFFFFFFF) gui_rect(px, py, w + 1, h, bg);
        for (int r = 0; r < h; r++) {
            u16 b = lf->bitmap[uc][r];
            for (int cbit = 0; cbit < w; cbit++) {
                if (b & (0x8000 >> cbit)) gui_pixel(px + cbit, py + r, fg);
            }
        }
        return w;
    } else if (bi_font) {
        const u8* f = (const u8*)(unsigned long)bi_font + uc * 16;
        if (bg != 0xFFFFFFFF) gui_rect(px, py, 9, 16, bg);
        for (int r = 0; r < 16; r++) {
            u8 b = f[r];
            for (int cbit = 0; cbit < 8; cbit++) {
                if (b & (0x80 >> cbit)) gui_pixel(px + cbit, py + r, fg);
            }
        }
        return 8;
    }
    return 8;
}

void gui_char_big(char ch, int px, int py, u32 fg, int sc) {
    u8 uc = (u8)ch;
    if (font_loaded && sys_font) {
        int w = sys_font->width[uc]; if (w == 0) w = 8;
        int h = sys_font->height;
        for (int r = 0; r < h; r++) {
            u16 b = sys_font->bitmap[uc][r];
            for (int c = 0; c < w; c++) {
                if (b & (0x8000 >> c)) gui_rect(px + c * sc, py + r * sc, sc, sc, fg);
            }
        }
    } else if (bi_font) {
        const u8* f = (const u8*)(unsigned long)bi_font + uc * 16;
        for (int r = 0; r < 16; r++) {
            u8 b = f[r];
            for (int c = 0; c < 8; c++) {
                if (b & (0x80 >> c)) gui_rect(px + c * sc, py + r * sc, sc, sc, fg);
            }
        }
    }
}

void gui_str_big(const char* s, int px, int py, u32 fg, int sc) {
    int cx = px;
    while (*s) {
        gui_char_big(*s, cx, py, fg, sc);
        int cw = 8;
        if (font_loaded && sys_font) {
            cw = sys_font->width[(u8)*s];
            if (cw == 0) cw = 8;
        }
        cx += (cw + 1) * sc;
        s++;
    }
}

int gui_str_width(const char* s) {
    int w = 0;
    struct LoadedFont* lf = cur_font();
    while (*s) {
        if (*s != '\n') {
            u8 uc = (u8)*s;
            int cw = 8;
            if (uc >= EMOJI_CHAR_BASE && uc < EMOJI_CHAR_BASE + EMOJI_COUNT) {
                cw = 16;
            } else if (lf) {
                cw = lf->width[uc];
                if (cw == 0) cw = lf->def_width ? lf->def_width : 8;
            }
            w += cw + 1;
        }
        s++;
    }
    return w;
}

void gui_print(const char* s, int px, int py, u32 fg) {
    int cx = px;
    struct LoadedFont* lf = cur_font();
    int lh = lf ? lf->height + 4 : 16;
    while (*s) {
        if (*s == '\n') {
            py += lh;
            cx = px;
        } else {
            int cw = gui_char(*s, cx, py, fg, 0xFFFFFFFF);
            cx += cw + 1;
        }
        s++;
    }
}

void gui_print_bg(const char* s, int px, int py, u32 fg, u32 bg) {
    int cx = px;
    struct LoadedFont* lf = cur_font();
    int lh = lf ? lf->height + 4 : 16;
    while (*s) {
        if (*s == '\n') {
            py += lh;
            cx = px;
        } else {
            int cw = gui_char(*s, cx, py, fg, bg);
            cx += cw + 1;
        }
        s++;
    }
}

void gui_print_clipped(const char* s, int px, int py, u32 fg, int max_x) {
    int cx = px;
    struct LoadedFont* lf = cur_font();
    while (*s) {
        int cw = 8;
        if (lf) {
            cw = lf->width[(u8)*s];
            if (cw == 0) cw = lf->def_width ? lf->def_width : 8;
        }
        if (cx + cw > max_x) break;
        gui_char(*s, cx, py, fg, 0xFFFFFFFF);
        cx += cw + 1;
        s++;
    }
}

void gui_btn(int x, int y, int w, int h, const char* label, int pressed) {
    gui_rect(x, y, w, h, 0xC0C0C0);
    if (pressed) {
        gui_hline(x, y, w, 0x808080); gui_vline(x, y, h, 0x808080);
        gui_hline(x, y + h - 1, w, 0xFFFFFF); gui_vline(x + w - 1, y, h, 0xFFFFFF);
    } else {
        gui_hline(x, y, w, 0xFFFFFF); gui_vline(x, y, h, 0xFFFFFF);
        gui_hline(x, y + h - 1, w, 0x808080); gui_vline(x + w - 1, y, h, 0x808080);
    }
    int ll = gui_str_width(label);
    int fh_b = (font_loaded && sys_font) ? sys_font->height : 16;
    gui_print(label, x + (w - ll) / 2 + (pressed ? 1 : 0), y + (h - fh_b) / 2 + (pressed ? 1 : 0), 0x000000);
}

/*
 * gui_char_adv: returns the pixel advance width of a single char
 * (accounting for emoji = 16, normal font = 8 or 9).
 */
static int gui_char_adv(u8 uc) {
    if (uc >= EMOJI_CHAR_BASE && uc < (u8)(EMOJI_CHAR_BASE + EMOJI_COUNT))
        return 16;
    struct LoadedFont* lf = cur_font();
    if (lf) {
        int w = lf->width[uc];
        return (w > 0) ? w : (lf->def_width ? lf->def_width : 8);
    }
    return 8;
}

/*
 * gui_input_draw: render a text-input string inside a box starting at (bx,by),
 * clipped to max_px wide. Draws each char with correct advance (emoji=16px).
 * Returns the pixel X of the cursor after `cursor_at` chars (-1 to skip cursor).
 */
int gui_input_draw(const char* text, int bx, int by, int max_px, u32 fg, u32 bg, int cursor_at) {
    int cx = bx;
    int len = 0;
    while (text[len]) len++;
    int cursor_x = bx;
    for (int i = 0; i < len; i++) {
        int adv = gui_char_adv((u8)text[i]);
        if (cx + adv > bx + max_px) break;
        if (i == cursor_at) cursor_x = cx;
        gui_char(text[i], cx, by, fg, bg);
        cx += adv;
    }
    if (cursor_at >= len) cursor_x = cx;
    return cursor_x;
}

/*
 * gui_input_px_offset: return the pixel X offset of char index `idx` in `text`.
 */
int gui_input_px_offset(const char* text, int idx) {
    int px = 0;
    for (int i = 0; i < idx && text[i]; i++)
        px += gui_char_adv((u8)text[i]);
    return px;
}

void gui_flip(void) {
    if (!fb || !backbuf) return;
    u32* s = (u32*)backbuf;
    u32* d = (u32*)fb;
    if (fbpp == 32 && fpitch == fw * 4) {
        int n = fw * fh;
        for (int i = 0; i < n; i++) d[i] = s[i];
    } else {
        for (int y = 0; y < fh; y++) {
            u8* src = backbuf + y * fpitch;
            u8* dst = fb + y * fpitch;
            for (int x = 0; x < fw * (fbpp / 8); x++) dst[x] = src[x];
        }
    }
}
