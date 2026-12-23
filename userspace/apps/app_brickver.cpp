#include "app_brickver.hpp"
#include "../../kernel/core/string.h"
#include "../../kernel/drivers/drv_ide.h"

static void draw_logo_small(int fx, int fy) {
    /* Brick wall — 5 rows x 3 cols, 8x5 bricks, 1px mortar */
    const int BW = 8, BH = 5, M = 1;
    const int COLS = 3, ROWS = 5;
    const int TW = COLS * (BW + M) + M;
    const int TH = ROWS * (BH + M) + M;

    gui_rect(fx, fy, TW, TH, 0xA09080); /* mortar */

    for (int row = 0; row < ROWS; row++) {
        int offset = (row & 1) ? (BW + M) / 2 : 0;
        int py = fy + M + row * (BH + M);
        for (int col = -1; col <= COLS; col++) {
            int px = fx + M + col * (BW + M) + offset;
            int x0 = px, x1 = px + BW - 1;
            int y0 = py, y1 = py + BH - 1;
            if (x1 < fx || x0 >= fx + TW) continue;
            if (x0 < fx)     x0 = fx;
            if (x1 >= fx+TW) x1 = fx + TW - 1;
            for (int cy = y0; cy <= y1; cy++) {
                for (int cx = x0; cx <= x1; cx++) {
                    u32 c;
                    if      (cy == y0) c = 0xE89060;
                    else if (cx == x0) c = 0xD07840;
                    else if (cy == y1) c = 0x904028;
                    else if (cx == x1) c = 0xA04830;
                    else               c = 0xC05830;
                    gui_pixel(cx, cy, c);
                }
            }
        }
    }
}

void draw_brickver(struct Window* w) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Background */
    gui_rect(cx, cy, cw, ch, 0xC0C0C0);

    /* Logo */
    draw_logo_small(cx + 16, cy + 14);

    /* Title banner */
    gui_print("BrickOS", cx + 64, cy + 14, 0x000080);
    gui_print("Version 3.0 \"Prism\" (Build 20261223)", cx + 64, cy + 30, 0x000000);


    /* Divider */
    gui_hline(cx + 12, cy + 68, cw - 24, 0x808080);
    gui_hline(cx + 12, cy + 69, cw - 24, 0xFFFFFF);

    /* License info */
    gui_print("This OS belongs to:", cx + 16, cy + 78, 0x000000);
    gui_print(user_name[0] ? user_name : "User", cx + 32, cy + 96, 0x000080);
    gui_print(computer_name[0] ? computer_name : "BRICK-PC", cx + 32, cy + 112, 0x555555);

    /* Divider */
    gui_hline(cx + 12, cy + 132, cw - 24, 0x808080);
    gui_hline(cx + 12, cy + 133, cw - 24, 0xFFFFFF);

    /* Specs info */
    char brand[48];
    get_cpu_brand(brand, 46);
    int lx = cx + 20;
    int vx = cx + 165;
    int max_vx = cx + cw - 16;

    gui_print("Processor:", lx, cy + 142, 0x000000);
    gui_print_clipped(brand[0] ? brand : "Intel/AMD x86 Compatible", lx, cy + 158, 0x222222, max_vx);

    char ram_info[36];
    itoa(ram_info, total_ram_mb ? total_ram_mb : 128);
    my_strcat(ram_info, " MB physical memory");
    gui_print("Installed RAM:", lx, cy + 182, 0x000000);
    gui_print_clipped(ram_info, lx, cy + 198, 0x222222, max_vx);

    int drives = ide_get_drive_count();
    char drv_info[48];
    my_strcpy(drv_info, "Detected ");
    char dcnt[8];
    itoa(dcnt, drives);
    my_strcat(drv_info, dcnt);
    my_strcat(drv_info, " IDE drive(s)");
    gui_print("IDE Storage:", lx, cy + 222, 0x000000);
    gui_print_clipped(drv_info, lx, cy + 238, 0x222222, max_vx);

    /* OK button centered at bottom */
    int btn_w = 75, btn_h = 24;
    int bx = cx + (cw - btn_w) / 2;
    int by = cy + ch - 34;
    gui_btn(bx, by, btn_w, btn_h, "OK", 0);
}

void brickver_click(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int btn_w = 75, btn_h = 24;
    int bx = cx + (cw - btn_w) / 2;
    int by = cy + ch - 34;

    if (mx >= bx && mx < bx + btn_w && my >= by && my < by + btn_h) {
        int idx = -1;
        for (int i = 0; i < nwins; i++) {
            if (&wins[i] == w) { idx = i; break; }
        }
        if (idx >= 0) {
            for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
            nwins--;
        }
    }
}

int brickver_is_hover_link(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int btn_w = 75, btn_h = 24;
    int bx = cx + (cw - btn_w) / 2;
    int by = cy + ch - 34;

    if (mx >= bx && mx < bx + btn_w && my >= by && my < by + btn_h) return 1;
    return 0;
}
