#include "../../kernel/core/string.h"
#include "../../kernel/drivers/fat.h"
#include "../../kernel/drivers/drv_sound.h"
#include "app_notepad.hpp"

extern "C" void user_ensure_dirs(int* out_desk, int* out_docs, int* out_pics);
extern "C" u32 total_ram_mb;

int note_active = 0;
int note_dirty = 0;
int note_dir_clust = 0;
char current_note_file[48] = "NOTE.TXT";
char text_clipboard[4096] = "";

static char (*note_buf)[NOTE_COLS + 1] = 0;
static int  note_max_lines = 4096;
static u8*  note_io_r = 0;
static char* note_io_w = 0;
static int  note_io_max = 256 * 1024;
static int  note_buf_ready = 0;

static void note_ensure_buf(void) {
    if (note_buf_ready) return;
    /* Place Notepad buffers safely at safe_mem_base + 4 MB (above backbuf, below Paint at +8 MB) */
    note_buf = (char (*)[NOTE_COLS + 1])(safe_mem_base + 0x400000u);
    note_max_lines = 4096;
    note_io_r = (u8*)(safe_mem_base + 0x600000u);
    note_io_w = (char*)(safe_mem_base + 0x680000u);
    note_io_max = 512 * 1024;
    note_buf[0][0] = 0;
    note_buf_ready = 1;
}
static int  note_num_lines = 1;
static int  note_cx = 0, note_cy = 0;
static int  note_scroll_x = 0, note_scroll_y = 0;
static int  note_auto_scroll = 1;
static u32  note_saved_t = 0;
static int  sel_active = 0;
static int  sel_ax = 0, sel_ay = 0;
static int  sel_bx = 0, sel_by = 0;
static int  note_dragging = 0;

static int note_sel_norm(int* sy, int* sx, int* ey, int* ex) {
    if (!sel_active) return 0;
    if (sel_ay < sel_by || (sel_ay == sel_by && sel_ax <= sel_bx)) {
        *sy = sel_ay; *sx = sel_ax; *ey = sel_by; *ex = sel_bx;
    } else {
        *sy = sel_by; *sx = sel_bx; *ey = sel_ay; *ex = sel_ax;
    }
    if (*sy == *ey && *sx == *ex) return 0;
    return 1;
}

static void note_copy_selection(void) {
    int sy, sx, ey, ex;
    if (!note_sel_norm(&sy, &sx, &ey, &ex)) return;
    int ci = 0;
    for (int l = sy; l <= ey && ci < (int)sizeof(text_clipboard) - 2; l++) {
        int start_c = (l == sy) ? sx : 0;
        int len = my_strlen(note_buf[l]);
        int end_c = (l == ey) ? ex : len;
        if (end_c > len) end_c = len;
        for (int c = start_c; c < end_c && ci < (int)sizeof(text_clipboard) - 2; c++) {
            text_clipboard[ci++] = note_buf[l][c];
        }
        if (l < ey && ci < (int)sizeof(text_clipboard) - 2) {
            text_clipboard[ci++] = '\n';
        }
    }
    text_clipboard[ci] = 0;
}

static void note_delete_selection(void) {
    int sy, sx, ey, ex;
    if (!note_sel_norm(&sy, &sx, &ey, &ex)) { sel_active = 0; return; }
    if (sy == ey) {
        int len = my_strlen(note_buf[sy]);
        int del = ex - sx;
        for (int i = sx; i + del <= len; i++) {
            note_buf[sy][i] = note_buf[sy][i + del];
        }
    } else {
        char tail[NOTE_COLS + 1];
        my_strcpy(tail, note_buf[ey] + ex);
        note_buf[sy][sx] = 0;
        int space = NOTE_COLS - sx;
        int ti = 0;
        while (tail[ti] && ti < space) {
            note_buf[sy][sx + ti] = tail[ti];
            ti++;
        }
        note_buf[sy][sx + ti] = 0;
        int rem_lines = ey - sy;
        for (int l = sy + 1; l + rem_lines < note_num_lines; l++) {
            my_strcpy(note_buf[l], note_buf[l + rem_lines]);
        }
        for (int l = note_num_lines - rem_lines; l < note_num_lines; l++) {
            note_buf[l][0] = 0;
        }
        note_num_lines -= rem_lines;
        if (note_num_lines < 1) note_num_lines = 1;
    }
    note_cy = sy;
    note_cx = sx;
    sel_active = 0;
    note_dirty = 1;
}

static void note_paste_clipboard(void) {
    if (!text_clipboard[0]) return;
    note_delete_selection();
    for (int p = 0; text_clipboard[p]; p++) {
        char ch = text_clipboard[p];
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (note_num_lines < note_max_lines) {
                char rest[NOTE_COLS + 1];
                int ri = 0;
                for (int i = note_cx; note_buf[note_cy][i]; i++) rest[ri++] = note_buf[note_cy][i];
                rest[ri] = 0;
                note_buf[note_cy][note_cx] = 0;
                for (int l = note_num_lines; l > note_cy + 1; l--) my_strcpy(note_buf[l], note_buf[l - 1]);
                my_strcpy(note_buf[note_cy + 1], rest);
                note_num_lines++;
                note_cy++;
                note_cx = 0;
                note_dirty = 1;
            }
        } else if (is_brick_printable((u8)ch)) {
            int len = my_strlen(note_buf[note_cy]);
            if (len < NOTE_COLS && note_cx < NOTE_COLS) {
                for (int i = len; i >= note_cx; i--) note_buf[note_cy][i + 1] = note_buf[note_cy][i];
                note_buf[note_cy][note_cx++] = ch;
                note_dirty = 1;
            }
        }
    }
}

static void note_metrics(struct Window* w, int* out_vis_lines, int* out_vis_cols, int* out_gutter) {
    int cw = w ? win_client_w(w) : 520;
    int ch = w ? win_client_h(w) : 360;
    int c_adv = font_loaded ? 9 : 8;
    int gutter = (note_num_lines >= 10000) ? 48 : (note_num_lines >= 1000) ? 40 : 34; /* room for line numbers */
    int ed_w = cw - 14 - gutter;
    int ed_h = ch - 24 - 14;
    int vis_lines = ed_h / 16;
    int vis_cols  = ed_w / c_adv;
    if (vis_lines < 1) vis_lines = 1;
    if (vis_cols  < 4) vis_cols  = 4;
    if (out_vis_lines) *out_vis_lines = vis_lines;
    if (out_vis_cols)  *out_vis_cols  = vis_cols;
    if (out_gutter)    *out_gutter    = gutter;
}

static void note_ensure_cursor_visible(int vis_lines, int vis_cols) {
    if (note_cy < note_scroll_y) note_scroll_y = note_cy;
    if (note_cy >= note_scroll_y + vis_lines) note_scroll_y = note_cy - vis_lines + 1;
    if (note_scroll_y < 0) note_scroll_y = 0;

    if (note_cx < note_scroll_x) note_scroll_x = note_cx;
    if (note_cx >= note_scroll_x + vis_cols) note_scroll_x = note_cx - vis_cols + 1;
    if (note_scroll_x < 0) note_scroll_x = 0;
}

static int note_max_line_len(void) {
    int ml = 0;
    for (int i = 0; i < note_num_lines; i++) {
        int l = my_strlen(note_buf[i]);
        if (l > ml) ml = l;
    }
    return ml;
}

void note_init(void) {
    note_clear();
    note_active = 0;
    note_dir_clust = 0;
    my_strcpy(current_note_file, "NOTE.TXT");
}

void note_clear(void) {
    note_ensure_buf();
    for (int i = 0; i < note_num_lines && i < note_max_lines; i++) {
        note_buf[i][0] = 0;
    }
    note_buf[0][0] = 0;
    note_num_lines = 1;
    note_cx = 0;
    note_cy = 0;
    note_scroll_x = 0;
    note_scroll_y = 0;
    note_auto_scroll = 1;
    note_saved_t = 0;
    note_dirty = 0;
}

void note_load_file(const char* filename) {
    note_clear();
    int fi = 0;
    while (filename[fi] && fi < 15) {
        current_note_file[fi] = filename[fi];
        fi++;
    }
    current_note_file[fi] = 0;

    note_ensure_buf();
    u8* temp_buf = note_io_r;
    int n = fat_read_file_in(note_dir_clust, filename, temp_buf, note_io_max - 1);
    if (n <= 0) { sound_play(SOUND_ERROR); return; }
    {
        temp_buf[n] = 0;
        int line = 0, col = 0;
        for (int i = 0; i < n && line < note_max_lines; i++) {
            char ch = (char)temp_buf[i];
            if (ch == '\r') continue;
            if (ch == '\n') {
                note_buf[line][col] = 0;
                line++;
                col = 0;
            } else {
                if (col < NOTE_COLS) {
                    note_buf[line][col++] = ch;
                }
            }
        }
        if (line < note_max_lines) {
            note_buf[line][col] = 0;
            note_num_lines = line + 1;
        } else {
            note_num_lines = note_max_lines;
        }
    }
}

void note_save(void) {
    note_ensure_buf();
    char* fbuf = note_io_w;
    int fi = 0;
    for (int i = 0; i < note_num_lines && fi < note_io_max - 2; i++) {
        int len = my_strlen(note_buf[i]);
        for (int j = 0; j < len && fi < note_io_max - 2; j++) {
            fbuf[fi++] = note_buf[i][j];
        }
        if (i < note_num_lines - 1 && fi < note_io_max - 2) {
            fbuf[fi++] = '\n';
        }
    }
    if (note_dir_clust <= 0) {
        int d = 0, dc = 0, pc = 0;
        user_ensure_dirs(&d, &dc, &pc);
        if (dc > 0) note_dir_clust = dc;
    }
    int res = fat_write_file_in(note_dir_clust, current_note_file[0] ? current_note_file : "NOTE.TXT", (u8*)fbuf, fi);
    if (res == 0) {
        fat_flush_to_hdd();
        note_saved_t = ticks + 200;
        note_dirty = 0;
    }
}

static void draw_sb_btn(int x, int y, int w, int h, const char* sym) {
    gui_rect(x, y, w, h, 0xC0C0C0);
    gui_hline(x, y, w, 0xFFFFFF); gui_vline(x, y, h, 0xFFFFFF);
    gui_hline(x, y + h - 1, w, 0x404040); gui_vline(x + w - 1, y, h, 0x404040);
    gui_print(sym, x + 3, y, 0x000000);
}

void draw_notepad(struct Window* w) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);

    /* Toolbar */
    gui_rect(px, py0, cw, 22, 0xC0C0C0);
    const char* note_title = note_dirty ? "[*] Notepad" : w->title;
    gui_print_clipped(note_title, px + 6, py0 + 4, 0x000000, px + cw - 140);

    int sbx = px + cw - 120, sby = py0 + 2;
    gui_btn(sbx, sby, 54, 18, note_dirty ? "*Save" : "Save", 0);
    int sabx = px + cw - 62, saby = py0 + 2;
    gui_btn(sabx, saby, 58, 18, "Save As", 0);

    if (note_saved_t && ticks < note_saved_t) {
        gui_print("Saved!", px + cw - 180, py0 + 4, 0x008000);
    }

    int vis_lines, vis_cols, gutter;
    note_metrics(w, &vis_lines, &vis_cols, &gutter);
    if (note_auto_scroll) {
        note_ensure_cursor_visible(vis_lines, vis_cols);
    }

    int ta_x = px, ta_y = py0 + 24;
    int ed_w = cw - 14;
    int ed_h = ch - 24 - 14;
    int c_adv = font_loaded ? 9 : 8;

    /* Editor background + line number gutter */
    gui_rect(ta_x, ta_y, ed_w, ed_h, 0x1E1E1E);
    gui_rect(ta_x, ta_y, gutter - 2, ed_h, 0x252526);
    gui_vline(ta_x + gutter - 2, ta_y, ed_h, 0x383838);

    int sy_sel = 0, sx_sel = 0, ey_sel = 0, ex_sel = 0;
    int has_sel = note_sel_norm(&sy_sel, &sx_sel, &ey_sel, &ex_sel);

    for (int row = 0; row < vis_lines; row++) {
        int abs_line = note_scroll_y + row;
        if (abs_line >= note_num_lines) break;

        int ly = ta_y + 2 + row * 16;

        /* Line number shown only for existing lines (grows on Enter) */
        char ln[8];
        itoa(ln, (u32)(abs_line + 1));
        gui_print_bg(ln, ta_x + 4, ly, (abs_line == note_cy) ? 0xCCCCCC : 0x707070, 0x252526);

        /* Text content shifted by horizontal scroll */
        int tx = ta_x + gutter;
        int len = my_strlen(note_buf[abs_line]);
        /* cx_px accumulates the actual pixel X for variable-width / emoji chars */
        int cx_px = tx;
        for (int col = 0; col < vis_cols; col++) {
            int abs_col = note_scroll_x + col;
            if (abs_col >= len) break;
            int in_sel = 0;
            if (has_sel && abs_line >= sy_sel && abs_line <= ey_sel) {
                if (sy_sel == ey_sel) in_sel = (abs_col >= sx_sel && abs_col < ex_sel);
                else if (abs_line == sy_sel) in_sel = (abs_col >= sx_sel);
                else if (abs_line == ey_sel) in_sel = (abs_col < ex_sel);
                else in_sel = 1;
            }
            u32 fg = in_sel ? 0xFFFFFF : 0xD4D4D4;
            u32 bg = in_sel ? 0x264F78 : 0x1E1E1E;
            int cw_drawn = gui_char(note_buf[abs_line][abs_col], cx_px, ly, fg, bg);
            cx_px += cw_drawn;
            if (cx_px >= tx + ed_w - gutter) break; /* clip to editor width */
        }

        /* Blinking cursor — position based on accumulated pixel offset */
        if (note_active && abs_line == note_cy && ((ticks / 40) & 1)) {
            /* Recompute cursor pixel X by walking chars up to note_cx */
            int cur_px = tx;
            int from = note_scroll_x;
            int to   = (note_cx < from) ? from : note_cx;
            for (int ci = from; ci < to; ci++) {
                u8 uc = (u8)note_buf[abs_line][ci];
                int cw_c = c_adv;
                if (uc >= EMOJI_BASE_CHAR && uc < (u8)(EMOJI_BASE_CHAR + EMOJI_MAX_COUNT)) {
                    cw_c = 15;
                } else if (font_loaded && sys_font) {
                    int w_g = sys_font->width[uc];
                    if (w_g <= 0) w_g = sys_font->def_width ? sys_font->def_width : 8;
                    cw_c = w_g + 1;
                }
                cur_px += cw_c;
            }
            if (cur_px - tx >= 0 && cur_px - tx <= ed_w - gutter) {
                gui_rect(cur_px, ly, 2, 14, 0xFFFFFF);
            }
        }
    }

    /* ---- Vertical Scrollbar (right side) ---- */
    int vsx = px + cw - 14, vsy = ta_y, vsh = ed_h;
    gui_rect(vsx, vsy, 14, vsh, 0xD8D8D8);
    draw_sb_btn(vsx, vsy, 14, 14, "^");
    draw_sb_btn(vsx, vsy + vsh - 14, 14, 14, "v");
    int vtrack_y = vsy + 14, vtrack_h = vsh - 28;
    if (vtrack_h > 4) {
        int max_sy = (note_num_lines > vis_lines) ? (note_num_lines - vis_lines) : 0;
        int thumb_h = (note_num_lines > vis_lines) ? (vtrack_h * vis_lines / note_num_lines) : vtrack_h;
        if (thumb_h < 14) thumb_h = 14;
        if (thumb_h > vtrack_h) thumb_h = vtrack_h;
        int thumb_y = vtrack_y;
        if (max_sy > 0 && vtrack_h > thumb_h) {
            thumb_y = vtrack_y + (note_scroll_y * (vtrack_h - thumb_h)) / max_sy;
        }
        gui_rect(vsx + 1, thumb_y, 12, thumb_h, 0xC0C0C0);
        gui_hline(vsx + 1, thumb_y, 12, 0xFFFFFF); gui_vline(vsx + 1, thumb_y, thumb_h, 0xFFFFFF);
        gui_hline(vsx + 1, thumb_y + thumb_h - 1, 12, 0x404040); gui_vline(vsx + 12, thumb_y, thumb_h, 0x404040);
    }

    /* ---- Horizontal Scrollbar (bottom) ---- */
    int hsx = px, hsy = ta_y + ed_h, hsw = ed_w;
    gui_rect(hsx, hsy, hsw, 14, 0xD8D8D8);
    draw_sb_btn(hsx, hsy, 14, 14, "<");
    draw_sb_btn(hsx + hsw - 14, hsy, 14, 14, ">");
    int htrack_x = hsx + 14, htrack_w = hsw - 28;
    if (htrack_w > 4) {
        int max_line_c = note_max_line_len() + 1;
        if (note_cx + 1 > max_line_c) max_line_c = note_cx + 1;
        int max_sx = (max_line_c > vis_cols) ? (max_line_c - vis_cols) : 0;
        int thumb_w = (max_line_c > vis_cols) ? (htrack_w * vis_cols / max_line_c) : htrack_w;
        if (thumb_w < 14) thumb_w = 14;
        if (thumb_w > htrack_w) thumb_w = htrack_w;
        int thumb_x = htrack_x;
        if (max_sx > 0 && htrack_w > thumb_w) {
            thumb_x = htrack_x + (note_scroll_x * (htrack_w - thumb_w)) / max_sx;
        }
        gui_rect(thumb_x, hsy + 1, thumb_w, 12, 0xC0C0C0);
        gui_hline(thumb_x, hsy + 1, thumb_w, 0xFFFFFF); gui_vline(thumb_x, hsy + 1, 12, 0xFFFFFF);
        gui_hline(thumb_x, hsy + 12, thumb_w, 0x404040); gui_vline(thumb_x + thumb_w - 1, hsy + 1, 12, 0x404040);
    }

    /* Bottom-right corner square */
    gui_rect(px + cw - 14, hsy, 14, 14, 0xC0C0C0);
}

void notepad_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int sbx = px + cw - 120, sby = py0 + 2;
    int sabx = px + cw - 62, saby = py0 + 2;

    /* Toolbar buttons */
    if (mx >= sbx && mx < sbx + 54 && my >= sby && my < sby + 18) {
        note_save();
        return;
    }
    if (mx >= sabx && mx < sabx + 58 && my >= saby && my < saby + 18) {
        open_saveas_dialog(0);
        return;
    }

    int vis_lines, vis_cols, gutter;
    note_metrics(w, &vis_lines, &vis_cols, &gutter);
    int ta_x = px, ta_y = py0 + 24;
    int ed_w = cw - 14, ed_h = ch - 24 - 14;
    int c_adv = font_loaded ? 9 : 8;

    /* Vertical scrollbar click */
    int vsx = px + cw - 14;
    if (mx >= vsx && mx < px + cw && my >= ta_y && my < ta_y + ed_h) {
        note_auto_scroll = 0;
        int max_sy = (note_num_lines > vis_lines) ? (note_num_lines - vis_lines) : 0;
        if (my < ta_y + 14) {
            if (note_scroll_y > 0) note_scroll_y--;
        } else if (my >= ta_y + ed_h - 14) {
            if (note_scroll_y < max_sy) note_scroll_y++;
        } else {
            int mid = ta_y + ed_h / 2;
            if (my < mid) note_scroll_y -= vis_lines / 2;
            else          note_scroll_y += vis_lines / 2;
            if (note_scroll_y < 0) note_scroll_y = 0;
            if (note_scroll_y > max_sy) note_scroll_y = max_sy;
        }
        return;
    }

    /* Horizontal scrollbar click */
    int hsy = ta_y + ed_h;
    if (my >= hsy && my < hsy + 14 && mx >= px && mx < px + ed_w) {
        note_auto_scroll = 0;
        int max_c = note_max_line_len() + 1;
        int max_sx = (max_c > vis_cols) ? (max_c - vis_cols) : 0;
        if (mx < px + 14) {
            note_scroll_x -= 4;
            if (note_scroll_x < 0) note_scroll_x = 0;
        } else if (mx >= px + ed_w - 14) {
            note_scroll_x += 4;
            if (note_scroll_x > max_sx) note_scroll_x = max_sx;
        } else {
            int mid = px + ed_w / 2;
            if (mx < mid) note_scroll_x -= vis_cols / 2;
            else          note_scroll_x += vis_cols / 2;
            if (note_scroll_x < 0) note_scroll_x = 0;
            if (note_scroll_x > max_sx) note_scroll_x = max_sx;
        }
        return;
    }

    /* Text area click -> position cursor */
    if (mx >= ta_x + gutter && mx < px + ed_w && my >= ta_y + 2 && my < ta_y + ed_h) {
        int target_line = note_scroll_y + (my - (ta_y + 2)) / 16;
        int target_col  = note_scroll_x + (mx - (ta_x + gutter)) / c_adv;

        if (target_line < 0) target_line = 0;
        if (target_line >= note_num_lines) target_line = note_num_lines - 1;

        note_cy = target_line;
        int line_len = my_strlen(note_buf[note_cy]);
        if (target_col < 0) target_col = 0;
        if (target_col > line_len) target_col = line_len;
        if (target_col > NOTE_COLS) target_col = NOTE_COLS;
        note_cx = target_col;
        sel_ax = note_cx; sel_ay = note_cy;
        sel_bx = note_cx; sel_by = note_cy;
        sel_active = 1;
        note_dragging = 1;
        note_active = 1;
        note_auto_scroll = 1;
    }
}

void notepad_mouse_move(struct Window* w, int mx, int my, int btn) {
    if (!(btn & 1)) { note_dragging = 0; return; }
    if (!note_dragging) return;
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int vis_lines, vis_cols, gutter;
    note_metrics(w, &vis_lines, &vis_cols, &gutter);
    int ta_x = px, ta_y = py0 + 24;
    int ed_w = cw - 14, ed_h = ch - 24 - 14;
    int c_adv = font_loaded ? 9 : 8;
    if (mx >= ta_x + gutter && mx < px + ed_w && my >= ta_y && my < ta_y + ed_h) {
        int tl = note_scroll_y + (my - (ta_y + 2)) / 16;
        int tc = note_scroll_x + (mx - (ta_x + gutter)) / c_adv;
        if (tl < 0) tl = 0;
        if (tl >= note_num_lines) tl = note_num_lines - 1;
        int line_len = my_strlen(note_buf[tl]);
        if (tc < 0) tc = 0;
        if (tc > line_len) tc = line_len;
        if (tc > NOTE_COLS) tc = NOTE_COLS;
        note_cy = tl;
        note_cx = tc;
        sel_by = tl;
        sel_bx = tc;
        sel_active = 1;
    }
}

void notepad_key(char c, struct Window* w) {
    if (!note_active) return;

    int vis_lines, vis_cols, gutter;
    note_metrics(w, &vis_lines, &vis_cols, &gutter);
    note_auto_scroll = 1;

    /* Ctrl+A (1): Select All */
    if (c == 1) {
        sel_ay = 0; sel_ax = 0;
        sel_by = note_num_lines - 1;
        sel_bx = my_strlen(note_buf[sel_by]);
        note_cy = sel_by; note_cx = sel_bx;
        sel_active = 1;
        return;
    }
    /* Ctrl+C (3): Copy */
    if (c == 3) {
        note_copy_selection();
        return;
    }
    /* Ctrl+X (24): Cut */
    if (c == 24) {
        note_copy_selection();
        note_delete_selection();
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    /* Ctrl+V (22): Paste */
    if (c == 22) {
        note_paste_clipboard();
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }

    /* Navigation keys */
    if (c == KEY_UP) {
        sel_active = 0;
        if (note_cy > 0) {
            note_cy--;
            int len = my_strlen(note_buf[note_cy]);
            if (note_cx > len) note_cx = len;
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    if (c == KEY_DOWN) { sel_active = 0;
        if (note_cy < note_num_lines - 1) {
            note_cy++;
            int len = my_strlen(note_buf[note_cy]);
            if (note_cx > len) note_cx = len;
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    if (c == KEY_LEFT) { sel_active = 0;
        if (note_cx > 0) {
            note_cx--;
        } else if (note_cy > 0) {
            note_cy--;
            note_cx = my_strlen(note_buf[note_cy]);
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    if (c == KEY_RIGHT) { sel_active = 0;
        int len = my_strlen(note_buf[note_cy]);
        if (note_cx < len) {
            note_cx++;
        } else if (note_cy < note_num_lines - 1) {
            note_cy++;
            note_cx = 0;
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    if (c == KEY_HOME) { sel_active = 0;
        note_cx = 0;
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }
    if (c == KEY_END) { sel_active = 0;
        note_cx = my_strlen(note_buf[note_cy]);
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }

    /* Text editing keys */
    if (c == '\n') {
        int sy, sx, ey, ex;
        if (note_sel_norm(&sy, &sx, &ey, &ex)) note_delete_selection();
        if (note_num_lines < note_max_lines) {
            /* Move remaining characters on current line to next line */
            char rest[NOTE_COLS + 1];
            int ri = 0;
            for (int i = note_cx; note_buf[note_cy][i]; i++) {
                rest[ri++] = note_buf[note_cy][i];
            }
            rest[ri] = 0;
            note_buf[note_cy][note_cx] = 0;

            /* Shift lines down */
            for (int l = note_num_lines; l > note_cy + 1; l--) {
                my_strcpy(note_buf[l], note_buf[l - 1]);
            }
            my_strcpy(note_buf[note_cy + 1], rest);
            note_num_lines++;
            note_cy++;
            note_cx = 0;
            note_dirty = 1;
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }

    if (c == '\b') {
        int sy, sx, ey, ex;
        if (note_sel_norm(&sy, &sx, &ey, &ex)) {
            note_delete_selection();
            note_ensure_cursor_visible(vis_lines, vis_cols);
            return;
        }
        if (note_cx > 0) {
            int len = my_strlen(note_buf[note_cy]);
            for (int i = note_cx - 1; i < len; i++) {
                note_buf[note_cy][i] = note_buf[note_cy][i + 1];
            }
            note_cx--;
            note_dirty = 1;
        } else if (note_cy > 0) {
            /* Join with previous line if it fits */
            int prev_len = my_strlen(note_buf[note_cy - 1]);
            int cur_len = my_strlen(note_buf[note_cy]);
            if (prev_len + cur_len <= NOTE_COLS) {
                my_strcat(note_buf[note_cy - 1], note_buf[note_cy]);
                for (int l = note_cy; l < note_num_lines - 1; l++) {
                    my_strcpy(note_buf[l], note_buf[l + 1]);
                }
                note_buf[note_num_lines - 1][0] = 0;
                note_num_lines--;
                note_cy--;
                note_cx = prev_len;
                note_dirty = 1;
            }
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }

    if (c == '\t') {
        for (int s = 0; s < 2; s++) {
            int len = my_strlen(note_buf[note_cy]);
            if (len < NOTE_COLS) {
                for (int i = len; i >= note_cx; i--) {
                    note_buf[note_cy][i + 1] = note_buf[note_cy][i];
                }
                note_buf[note_cy][note_cx++] = ' ';
                note_dirty = 1;
            }
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
        return;
    }

    /* Regular printable character (no forced wrap, horizontal scrollbar handles long lines) */
    if (is_brick_printable((u8)c)) {
        int sy, sx, ey, ex;
        if (note_sel_norm(&sy, &sx, &ey, &ex)) note_delete_selection();
        int len = my_strlen(note_buf[note_cy]);
        if (len < NOTE_COLS && note_cx < NOTE_COLS) {
            for (int i = len; i >= note_cx; i--) {
                note_buf[note_cy][i + 1] = note_buf[note_cy][i];
            }
            note_buf[note_cy][note_cx++] = c;
            note_dirty = 1;
        }
        note_ensure_cursor_visible(vis_lines, vis_cols);
    }
}

int notepad_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w);
    int sbx = px + cw - 120, sby = py0 + 2;
    int sabx = px + cw - 62, saby = py0 + 2;

    if (mx >= sbx && mx < sbx + 54 && my >= sby && my < sby + 18) return 1;
    if (mx >= sabx && mx < sabx + 58 && my >= saby && my < saby + 18) return 1;
    return 0;
}

void notepad_select_all(void) {
    sel_ay = 0; sel_ax = 0;
    sel_by = note_num_lines - 1;
    sel_bx = my_strlen(note_buf[sel_by]);
    note_cy = sel_by; note_cx = sel_bx;
    sel_active = 1;
}

void notepad_copy(void) {
    note_copy_selection();
}

void notepad_cut(struct Window* w) {
    note_copy_selection();
    note_delete_selection();
    if (w) {
        int vl, vc, gt;
        note_metrics(w, &vl, &vc, &gt);
        note_ensure_cursor_visible(vl, vc);
    }
}

void notepad_paste(struct Window* w) {
    note_paste_clipboard();
    if (w) {
        int vl, vc, gt;
        note_metrics(w, &vl, &vc, &gt);
        note_ensure_cursor_visible(vl, vc);
    }
}
