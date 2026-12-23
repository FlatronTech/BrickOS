/* app_imgopen.cpp — BrickOS classic-styled "Choose an image" file picker for Desktop Wallpaper */
#include "../../kernel/core/kernel.h"
#include "../../kernel/core/string.h"
#include "../../kernel/drivers/fat.h"
#include "app_imgopen.hpp"

extern "C" void user_ensure_dirs(int* out_desk, int* out_docs, int* out_pics);
extern "C" void set_desktop_wallpaper(const char* filename, int dir_clust);

#define IO_MAX_ITEMS 48
struct IoEntry {
    char name[48];
    int  is_dir;
    int  clust;
    u32  size;
};

static struct IoEntry io_items[IO_MAX_ITEMS];
static int  io_count = 0;
static int  io_sel = -1;
static int  io_dir_clust = 0;
static char io_path[64] = "C:\\";
static char io_filename[48] = "";
static int  io_side_sel = 3; /* 0=Desktop, 1=Documents, 2=Pictures, 3=C:\ */

static int io_is_bmp(const char* s) {
    int l = my_strlen(s);
    if (l >= 4 && s[l - 4] == '.') {
        char a = s[l-3], b = s[l-2], c = s[l-1];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (c >= 'a' && c <= 'z') c -= 32;
        if ((a == 'B' && b == 'M' && c == 'P') ||
            (a == 'P' && b == 'N' && c == 'G') ||
            (a == 'J' && b == 'P' && c == 'G')) return 1;
    }
    if (l >= 5 && s[l - 5] == '.') {
        char a = s[l-4], b = s[l-3], c = s[l-2], d = s[l-1];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (d >= 'a' && d <= 'z') d -= 32;
        if (a == 'J' && b == 'P' && c == 'E' && d == 'G') return 1;
    }
    return 0;
}

static void io_scan_dir(int dcl) {
    io_dir_clust = dcl;
    io_count = 0;
    io_sel = -1;
    char nm[48];
    for (int i = 0; i < 512 && io_count < IO_MAX_ITEMS; i++) {
        u8* e = 0;
        if (!fat_get_entry_name_in(dcl, i, nm, 48, &e) || !e) break;
        if (nm[0] == 0) break;
        if (nm[0] == (char)0xE5 || nm[0] == '.') continue;
        int is_dir = (e[11] & 0x10) != 0;
        if (!is_dir && !io_is_bmp(nm)) continue;

        my_strcpy(io_items[io_count].name, nm);
        io_items[io_count].is_dir = is_dir;
        io_items[io_count].clust = e[26] | (e[27] << 8);
        io_items[io_count].size = e[28] | (e[29] << 8) | (e[30] << 16) | (e[31] << 24);
        io_count++;
    }
}

static void io_goto_side(int idx) {
    io_side_sel = idx;
    io_filename[0] = 0;
    int d = 0, dc = 0, pc = 0;
    user_ensure_dirs(&d, &dc, &pc);
    if (idx == 0) {
        io_scan_dir(d > 0 ? d : 0);
        my_strcpy(io_path, "C:\\USR\\USER\\DESKTOP\\");
    } else if (idx == 1) {
        io_scan_dir(dc > 0 ? dc : 0);
        my_strcpy(io_path, "C:\\USR\\USER\\DOCUMENTS\\");
    } else if (idx == 2) {
        io_scan_dir(pc > 0 ? pc : 0);
        my_strcpy(io_path, "C:\\USR\\USER\\PICTURES\\");
    } else {
        io_scan_dir(0);
        my_strcpy(io_path, "C:\\");
    }
}

void imgopen_init(void) {
    int d = 0, dc = 0, pc = 0;
    user_ensure_dirs(&d, &dc, &pc);
    io_goto_side(pc > 0 ? 2 : 3);
}

static void io_close_win(struct Window* w) {
    for (int i = 0; i < nwins; i++) {
        if (&wins[i] == w) { win_close(i); return; }
    }
}

void draw_imgopen(struct Window* w) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Classic BrickOS 3D dialog background */
    gui_rect(px, py, cw, ch, 0xC0C0C0);

    /* Top Look-in bar */
    gui_print("Look in:", px + 8, py + 8, 0x000000);
    int path_x = px + 60, path_w = cw - 96;
    if (path_w < 60) path_w = 60;
    gui_rect(path_x, py + 5, path_w, 20, 0xFFFFFF);
    gui_hline(path_x, py + 5, path_w, 0x808080); gui_vline(path_x, py + 5, 20, 0x808080);
    gui_hline(path_x, py + 24, path_w, 0xFFFFFF); gui_vline(path_x + path_w - 1, py + 5, 20, 0xFFFFFF);
    gui_print_clipped(io_path, path_x + 4, py + 7, 0x000000, path_x + path_w - 4);
    gui_btn(px + cw - 30, py + 5, 22, 20, "^", 0);

    /* Left sidebar (Places) */
    int side_w = 104;
    int body_y = py + 32;
    int body_h = ch - 32 - 42;
    if (body_h < 40) body_h = 40;

    gui_rect(px + 8, body_y, side_w - 8, body_h, 0xD4D0C8);
    gui_hline(px + 8, body_y, side_w - 8, 0x808080); gui_vline(px + 8, body_y, body_h, 0x808080);
    gui_hline(px + 8, body_y + body_h - 1, side_w - 8, 0xFFFFFF); gui_vline(px + side_w - 1, body_y, body_h, 0xFFFFFF);

    static const char* side_names[4] = {"Desktop", "Documents", "Pictures", "C:\\"};
    for (int i = 0; i < 4; i++) {
        int sy = body_y + 6 + i * 24;
        if (sy + 22 > body_y + body_h) break;
        int sel = (io_side_sel == i);
        if (sel) gui_rect(px + 10, sy, side_w - 12, 22, 0x000080);
        gui_rect(px + 14, sy + 6, 10, 9, (i == 2) ? 0x3080E0 : 0xE0B030);
        gui_print_clipped(side_names[i], px + 28, sy + 3, sel ? 0xFFFFFF : 0x000000, px + side_w - 4);
    }

    /* Right grid of folders & BMP images */
    int rx = px + side_w + 6, rw = cw - side_w - 14;
    gui_rect(rx, body_y, rw, body_h, 0xFFFFFF);
    gui_hline(rx, body_y, rw, 0x808080); gui_vline(rx, body_y, body_h, 0x808080);
    gui_hline(rx, body_y + body_h - 1, rw, 0xFFFFFF); gui_vline(rx + rw - 1, body_y, body_h, 0xFFFFFF);

    int cell_w = 88, cell_h = 66;
    int cols = rw / cell_w;
    if (cols < 1) cols = 1;

    for (int i = 0; i < io_count; i++) {
        int c = i % cols;
        int r = i / cols;
        int ix = rx + 6 + c * cell_w;
        int iy = body_y + 6 + r * cell_h;
        if (iy + cell_h > body_y + body_h) break;

        int sel = (io_sel == i);
        if (sel) gui_rect(ix, iy, cell_w - 4, cell_h - 4, 0x000080);

        if (io_items[i].is_dir) {
            gui_rect(ix + 24, iy + 8, 14, 4, 0xE0B040);
            gui_rect(ix + 24, iy + 12, 34, 24, 0xF0C850);
            gui_hline(ix + 24, iy + 12, 34, 0xFFE890);
        } else {
            gui_rect(ix + 20, iy + 6, 42, 30, 0xE8F0F8);
            gui_hline(ix + 20, iy + 6, 42, 0x808080);
            gui_hline(ix + 20, iy + 35, 42, 0x808080);
            gui_rect(ix + 24, iy + 20, 34, 12, 0x309050);
            gui_rect(ix + 46, iy + 10, 8, 8, 0xFFD040);
        }
        gui_print_clipped(io_items[i].name, ix + 4, iy + 40, sel ? 0xFFFFFF : 0x000000, ix + cell_w - 6);
    }
    if (io_count == 0) {
        gui_print("No .BMP images in this folder.", rx + 12, body_y + 16, 0x808080);
    }

    /* Bottom bar: File name + Choose image / Cancel */
    int bot_y = py + ch - 36;
    gui_print("File name:", px + 8, bot_y + 6, 0x000000);
    int box_x = px + 76;
    int box_w = cw - 266;
    if (box_w < 60) box_w = 60;
    gui_rect(box_x, bot_y + 3, box_w, 20, 0xFFFFFF);
    gui_hline(box_x, bot_y + 3, box_w, 0x808080); gui_vline(box_x, bot_y + 3, 20, 0x808080);
    gui_hline(box_x, bot_y + 22, box_w, 0xFFFFFF); gui_vline(box_x + box_w - 1, bot_y + 3, 20, 0xFFFFFF);
    gui_print_clipped(io_filename, box_x + 4, bot_y + 5, 0x000000, box_x + box_w - 4);

    gui_btn(px + cw - 182, bot_y + 2, 96, 22, "Choose image", 0);
    gui_btn(px + cw - 80,  bot_y + 2, 72, 22, "Cancel", 0);
}

void imgopen_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Up button */
    if (mx >= px + cw - 30 && mx < px + cw - 8 && my >= py + 5 && my < py + 25) {
        io_goto_side(3);
        return;
    }

    /* Sidebar */
    int side_w = 104;
    int body_y = py + 32;
    int body_h = ch - 32 - 42;
    if (mx >= px + 8 && mx < px + side_w && my >= body_y && my < body_y + body_h) {
        int idx = (my - (body_y + 6)) / 24;
        if (idx >= 0 && idx < 4) io_goto_side(idx);
        return;
    }

    /* Grid items */
    int rx = px + side_w + 6, rw = cw - side_w - 14;
    if (mx >= rx && mx < rx + rw && my >= body_y && my < body_y + body_h) {
        int cell_w = 88, cell_h = 66;
        int cols = rw / cell_w;
        if (cols < 1) cols = 1;
        int c = (mx - (rx + 6)) / cell_w;
        int r = (my - (body_y + 6)) / cell_h;
        int idx = r * cols + c;
        if (c >= 0 && c < cols && r >= 0 && idx >= 0 && idx < io_count) {
            if (io_items[idx].is_dir) {
                io_scan_dir(io_items[idx].clust);
                my_strcpy(io_path, io_items[idx].name);
                io_filename[0] = 0;
            } else {
                if (io_sel == idx) {
                    set_desktop_wallpaper(io_items[idx].name, io_dir_clust);
                    io_close_win(w);
                    return;
                }
                io_sel = idx;
                my_strcpy(io_filename, io_items[idx].name);
            }
        }
        return;
    }

    /* Bottom buttons */
    int bot_y = py + ch - 36;
    if (my >= bot_y + 2 && my < bot_y + 24) {
        if (mx >= px + cw - 182 && mx < px + cw - 86) {
            if (io_sel >= 0 && io_sel < io_count && !io_items[io_sel].is_dir) {
                set_desktop_wallpaper(io_items[io_sel].name, io_dir_clust);
                io_close_win(w);
            }
            return;
        }
        if (mx >= px + cw - 80 && mx < px + cw - 8) {
            io_close_win(w);
            return;
        }
    }
}

int imgopen_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int bot_y = py + ch - 36;
    if (my >= bot_y + 2 && my < bot_y + 24) {
        if ((mx >= px + cw - 182 && mx < px + cw - 86) ||
            (mx >= px + cw - 80 && mx < px + cw - 8)) return 1;
    }
    return 0;
}
