#include "../../kernel/core/string.h"
#include "../../kernel/drivers/drv_display.h"
#include "../../kernel/gui/wm.h"
#include "app_ctrlpanel.hpp"

int ctrlpanel_tab = 0;
/* desktop_color and saved_resolution defined in kernel/gui/wm.c */
extern u32 desktop_color;
extern u32 saved_resolution;
extern int mouse_x, mouse_y;
int pending_res = 2; /* 0=1280x960 1=1024x768 2=800x600 3=640x480 */

static int ctrlpanel_switched = 0;    /* 1 = success, 2 = error */
static u32 ctrlpanel_switch_tick = 0; /* ticks when confirmation expires */
static int res_dropdown_open = 0;
static const char* res_labels[4] = {"1280 x 960", "1024 x 768", "800 x 600", "640 x 480"};
static int prev_res = 2;
static u32 res_confirm_deadline = 0;

static void res_to_wh(int r, int* ow, int* oh) {
    if (r == 0) { *ow = 1280; *oh = 960; }
    else if (r == 1) { *ow = 1024; *oh = 768; }
    else if (r == 2) { *ow = 800; *oh = 600; }
    else { *ow = 640; *oh = 480; }
}

static void close_res_confirm(void) {
    int idx = win_find(APP_RES_CONFIRM);
    if (idx >= 0) {
        for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
        nwins--;
    }
}

static void revert_resolution(void) {
    int pw, ph;
    res_to_wh(prev_res, &pw, &ph);
    drv_display_set_resolution(pw, ph);
    pending_res = prev_res;
    saved_resolution = (u32)prev_res;
    close_res_confirm();
}

static const u32 desk_pal[] = {
    0x1F5C8B, 0x004080, 0x205020, 0x602020,
    0x402060, 0x104060, 0x505050, 0x204840
};
#define N_DESK_PAL 8

void ctrlpanel_init(void) {
    ctrlpanel_tab = 0;
    ctrlpanel_switched = 0;
    ctrlpanel_switch_tick = 0;
    res_dropdown_open = 0;
    pending_res = (int)saved_resolution;
}

static int get_display_buttons_y(int py0) {
    return py0 + 125;
}

void draw_ctrlpanel(struct Window* w) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);

    /* Background */
    gui_rect(px, py0, cw, ch, 0xC0C0C0);

    /* Tabs */
    const char* tabs[] = {"System", "Display", "Personalize"};
    int tx = px + 4;
    for (int i = 0; i < 3; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        u32 tbg = (ctrlpanel_tab == i) ? 0xE0E0E0 : 0xB0B0B0;
        gui_rect(tx, py0 + 2, tw, 20, tbg);
        gui_hline(tx, py0 + 2, tw, 0xFFFFFF);
        gui_vline(tx, py0 + 2, 20, 0xFFFFFF);
        gui_vline(tx + tw - 1, py0 + 2, 20, 0x808080);
        if (ctrlpanel_tab != i) {
            gui_hline(tx, py0 + 21, tw, 0x808080);
        }
        gui_print(tabs[i], tx + 10, py0 + 4, (ctrlpanel_tab == i) ? 0x000080 : 0x000000);
        tx += tw + 4;
    }

    /* Content Area Frame */
    int cy0 = py0 + 22;
    int c_w = cw - 8, c_h = ch - 26;
    gui_rect(px + 4, cy0, c_w, c_h, 0xFFFFFF);
    gui_hline(px + 4, cy0, c_w, 0x808080);
    gui_vline(px + 4, cy0, c_h, 0x808080);
    gui_hline(px + 4, cy0 + c_h - 1, c_w, 0xFFFFFF);
    gui_vline(px + 4 + c_w - 1, cy0, c_h, 0xFFFFFF);

    int content_x = px + 14;
    int cy2 = cy0 + 10;
    int lx = content_x + 130;

    if (ctrlpanel_tab == 0) {
        gui_print("BrickOS System Information", content_x, cy2, 0x000080); cy2 += 22;
        gui_print("OS Version:", content_x, cy2, 0x000000); gui_print("BrickOS 3.0", lx, cy2, 0x000080); cy2 += 18;
        gui_print("Architecture:", content_x, cy2, 0x000000); gui_print("x86 32-bit", lx, cy2, 0x000080); cy2 += 18;
        gui_print("Vendor:", content_x, cy2, 0x000000); gui_print("FlatronTech", lx, cy2, 0x000080); cy2 += 18;
        gui_print("Build:", content_x, cy2, 0x000000); gui_print("202610181", lx, cy2, 0x000080); cy2 += 18;

        char cpubrand[50];
        get_cpu_brand(cpubrand, 50);
        gui_print("CPU Model:", content_x, cy2, 0x000000); cy2 += 18;
        gui_print(cpubrand, content_x + 12, cy2, 0x000080); cy2 += 22;

        char mb[12];
        itoa(mb, total_ram_mb);
        gui_print("RAM Memory:", content_x, cy2, 0x000000);
        gui_print(mb, lx, cy2, 0x000080);
        gui_print(" MB", lx + gui_str_width(mb), cy2, 0x000080); cy2 += 18;

        char rtc[10];
        get_rtc_time(rtc);
        gui_print("System Time:", content_x, cy2, 0x000000);
        gui_print(rtc, lx, cy2, 0x000080);

    } else if (ctrlpanel_tab == 1) {
        gui_print("Display Settings", content_x, cy2, 0x000080); cy2 += 22;

        char resb[24];
        itoa(resb, (u32)fw);
        int ri = my_strlen(resb);
        resb[ri++] = ' '; resb[ri++] = 'x'; resb[ri++] = ' ';
        itoa(resb + ri, (u32)fh);
        gui_print("Current Mode:", content_x, cy2, 0x000000);
        gui_print(resb, lx, cy2, 0x000080); cy2 += 18;

        gui_print("Video Driver:", content_x, cy2, 0x000000);
        gui_print(drv_display_get_hw_name(), lx, cy2, 0x000080); cy2 += 18;

        gui_print("Refresh Rate:", content_x, cy2, 0x000000);
        gui_print("60 Hz", lx, cy2, 0x000080); cy2 += 22;

        gui_print("Select Resolution:", content_x, cy2, 0x000000); cy2 += 20;

        int by = get_display_buttons_y(py0) + 8;
        int cur_idx = (pending_res >= 0 && pending_res < 4) ? pending_res : 2;

        /* Resolution dropdown (combo box) */
        int dw = 180, dh = 22;
        gui_rect(content_x, by, dw, dh, 0xFFFFFF);
        gui_hline(content_x, by, dw, 0x808080); gui_vline(content_x, by, dh, 0x808080);
        gui_hline(content_x, by + dh - 1, dw, 0xFFFFFF); gui_vline(content_x + dw - 1, by, dh, 0xFFFFFF);
        gui_print(res_labels[cur_idx], content_x + 6, by + 3, 0x000000);

        /* Dropdown arrow button */
        int abx = content_x + dw - 20, aby = by + 1, abw = 19, abh = dh - 2;
        gui_btn(abx, aby, abw, abh, "", res_dropdown_open);
        for (int r = 0; r < 5; r++) {
            gui_hline(abx + 5 + r, aby + 7 + r, 9 - r * 2, 0x000000);
        }

        /* Live Apply button beside dropdown */
        gui_btn(content_x + dw + 10, by, 76, 22, "Apply", 0);

        /* Show error feedback only if VM does not support switch */
        if (ctrlpanel_switched == 2 && ticks < ctrlpanel_switch_tick) {
            gui_print("Switch not supported by VM!", content_x, by + 34, 0x800000);
        }

        /* Draw open dropdown list on top */
        if (res_dropdown_open) {
            int lx0 = content_x, ly0 = by + dh, lh = 4 * 20 + 2;
            gui_rect(lx0, ly0, dw, lh, 0xFFFFFF);
            gui_hline(lx0, ly0, dw, 0x000000); gui_vline(lx0, ly0, lh, 0x000000);
            gui_hline(lx0, ly0 + lh - 1, dw, 0x000000); gui_vline(lx0 + dw - 1, ly0, lh, 0x000000);
            for (int k = 0; k < 4; k++) {
                int iy = ly0 + 1 + k * 20;
                int hov = (mouse_x >= lx0 + 1 && mouse_x < lx0 + dw - 1 && mouse_y >= iy && mouse_y < iy + 20);
                if (hov || k == cur_idx) {
                    gui_rect(lx0 + 1, iy, dw - 2, 20, hov ? 0x000080 : 0xD0D8E8);
                    gui_print(res_labels[k], lx0 + 6, iy + 2, hov ? 0xFFFFFF : 0x000000);
                } else {
                    gui_print(res_labels[k], lx0 + 6, iy + 2, 0x000000);
                }
            }
        }

    } else {
        gui_print("Desktop Appearance", content_x, cy2, 0x000080); cy2 += 22;
        gui_print("Select Desktop Color:", content_x, cy2, 0x000000); cy2 += 20;

        for (int i = 0; i < N_DESK_PAL; i++) {
            int sw = 42, sh = 28;
            int bx = content_x + (i % 4) * (sw + 12);
            int by2 = cy2 + (i / 4) * (sh + 12);

            gui_rect(bx, by2, sw, sh, desk_pal[i]);
            gui_hline(bx, by2, sw, 0x808080); gui_vline(bx, by2, sh, 0x808080);
            gui_hline(bx, by2 + sh - 1, sw, 0x808080); gui_vline(bx + sw - 1, by2, sh, 0x808080);

            if (desk_pal[i] == desktop_color) {
                gui_hline(bx - 2, by2 - 2, sw + 4, 0x000080);
                gui_hline(bx - 2, by2 + sh + 1, sw + 4, 0x000080);
                gui_vline(bx - 2, by2 - 2, sh + 4, 0x000080);
                gui_vline(bx + sw + 1, by2 - 2, sh + 4, 0x000080);
            }
        }

        int wby = cy2 + 2 * (28 + 12) + 8;
        gui_print("Desktop Wallpaper:", content_x, wby, 0x000000);
        gui_btn(content_x, wby + 20, 150, 24, "Choose an image...", 0);
    }
}

void ctrlpanel_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py0 = win_client_y(w);

    /* Tabs click */
    const char* tabs[] = {"System", "Display", "Personalize"};
    int tx = px + 4;
    for (int i = 0; i < 3; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        if (mx >= tx && mx < tx + tw && my >= py0 + 2 && my < py0 + 22) {
            ctrlpanel_tab = i;
            return;
        }
        tx += tw + 4;
    }

    int content_x = px + 14;

    if (ctrlpanel_tab == 1) {
        int by = get_display_buttons_y(py0) + 8;
        int dw = 180, dh = 22;

        if (res_dropdown_open) {
            int ly0 = by + dh;
            if (mx >= content_x && mx < content_x + dw && my >= ly0 && my < ly0 + 4 * 20 + 2) {
                int item = (my - ly0 - 1) / 20;
                if (item >= 0 && item < 4) pending_res = item;
                res_dropdown_open = 0;
                return;
            }
            res_dropdown_open = 0;
        }

        /* Combo box click toggles dropdown */
        if (mx >= content_x && mx < content_x + dw && my >= by && my < by + dh) {
            res_dropdown_open = !res_dropdown_open;
            return;
        }
        /* Apply — LIVE mode switch, zero reboots */
        if (mx >= content_x + dw + 10 && mx < content_x + dw + 86 && my >= by && my < by + 22) {
            int cur_r = (fw == 1280) ? 0 : ((fw == 1024) ? 1 : ((fw == 640) ? 3 : 2));
            if (pending_res == cur_r) {
                saved_resolution = (u32)pending_res;
                save_config_to_disk();
                ctrlpanel_switched = 1;
                ctrlpanel_switch_tick = ticks + 300;
                return;
            }
            prev_res = cur_r;
            int tw, th;
            res_to_wh(pending_res, &tw, &th);

            int ok = drv_display_set_resolution(tw, th);
            if (ok) {
                res_confirm_deadline = ticks + 1500; /* 15 seconds at 100 Hz */
                int ex = win_find(APP_RES_CONFIRM);
                if (ex >= 0) {
                    win_raise(ex);
                } else {
                    int cw_d = 320, ch_d = 135;
                    win_new(APP_RES_CONFIRM, (fw - cw_d) / 2, (fh - ch_d) / 2, cw_d, ch_d, "Display Settings");
                }
            } else {
                ctrlpanel_switched = 2;
                ctrlpanel_switch_tick = ticks + 300;
            }
            return;
        }

    } else if (ctrlpanel_tab == 2) {
        int cy0 = py0 + 22;
        int cy2 = cy0 + 10 + 22 + 20;
        for (int i = 0; i < N_DESK_PAL; i++) {
            int sw = 42, sh = 28;
            int bx = content_x + (i % 4) * (sw + 12);
            int by2 = cy2 + (i / 4) * (sh + 12);
            if (mx >= bx && mx < bx + sw && my >= by2 && my < by2 + sh) {
                desktop_color = desk_pal[i];
                clear_desktop_wallpaper();
                save_config_to_disk();
                return;
            }
        }
        int wby = cy2 + 2 * (28 + 12) + 8;
        if (mx >= content_x && mx < content_x + 150 && my >= wby + 20 && my < wby + 44) {
            open_app(APP_IMGOPEN);
            return;
        }
    }
}

int ctrlpanel_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py0 = win_client_y(w);

    /* Tabs hover */
    const char* tabs[] = {"System", "Display", "Personalize"};
    int tx = px + 4;
    for (int i = 0; i < 3; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        if (mx >= tx && mx < tx + tw && my >= py0 + 2 && my < py0 + 22) return 1;
        tx += tw + 4;
    }

    int content_x = px + 14;

    if (ctrlpanel_tab == 1) {
        int by = get_display_buttons_y(py0) + 8;
        int dw = 180, dh = 22;
        if (mx >= content_x && mx < content_x + dw && my >= by && my < by + dh) return 1;
        if (mx >= content_x + dw + 10 && mx < content_x + dw + 86 && my >= by && my < by + 22) return 1;
        if (res_dropdown_open && mx >= content_x && mx < content_x + dw && my >= by + dh && my < by + dh + 82) return 1;
    } else if (ctrlpanel_tab == 2) {
        int cy0 = py0 + 22;
        int cy2 = cy0 + 10 + 22 + 20;
        for (int i = 0; i < N_DESK_PAL; i++) {
            int sw = 42, sh = 28;
            int bx = content_x + (i % 4) * (sw + 12);
            int by2 = cy2 + (i / 4) * (sh + 12);
            if (mx >= bx && mx < bx + sw && my >= by2 && my < by2 + sh) return 1;
        }
    }
    return 0;
}

void res_confirm_tick(void) {
    if (win_find(APP_RES_CONFIRM) >= 0 && ticks >= res_confirm_deadline) {
        revert_resolution();
    }
}

void draw_res_confirm(struct Window* w) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    gui_rect(px, py, cw, ch, 0xC0C0C0);

    /* Blue question mark (?) icon */
    int qx = px + 14, qy = py + 14;
    gui_rect(qx + 4, qy, 16, 24, 0x0040B0);
    gui_rect(qx, qy + 4, 24, 16, 0x0040B0);
    gui_rect(qx + 2, qy + 2, 20, 20, 0x0060E0);
    gui_rect(qx + 8, qy + 5, 8, 2, 0xFFFFFF);
    gui_rect(qx + 7, qy + 7, 2, 3, 0xFFFFFF);
    gui_rect(qx + 15, qy + 7, 2, 4, 0xFFFFFF);
    gui_rect(qx + 11, qy + 11, 4, 2, 0xFFFFFF);
    gui_rect(qx + 11, qy + 13, 2, 3, 0xFFFFFF);
    gui_rect(qx + 11, qy + 18, 2, 2, 0xFFFFFF);

    gui_print("Keep these display settings?", px + 48, py + 14, 0x000000);
    int rem = (res_confirm_deadline > ticks) ? (int)((res_confirm_deadline - ticks + 99) / 100) : 0;
    char msg[48];
    my_strcpy(msg, "Reverting in ");
    char nb[8]; itoa(nb, (u32)rem); my_strcat(msg, nb);
    my_strcat(msg, " seconds...");
    gui_print(msg, px + 48, py + 34, 0x000080);

    int by = py + ch - 34;
    gui_btn(px + cw / 2 - 76, by, 68, 22, "Yes", 0);
    gui_btn(px + cw / 2 + 8, by, 68, 22, "No", 0);
}

void res_confirm_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int by = py + ch - 34;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw / 2 - 76 && mx < px + cw / 2 - 8) {
            saved_resolution = (u32)pending_res;
            save_config_to_disk();
            ctrlpanel_switched = 1;
            ctrlpanel_switch_tick = ticks + 300;
            close_res_confirm();
        } else if (mx >= px + cw / 2 + 8 && mx < px + cw / 2 + 76) {
            revert_resolution();
        }
    }
}

void res_confirm_key(char c) {
    if (c == '\r' || c == '\n' || c == 'y' || c == 'Y') {
        saved_resolution = (u32)pending_res;
        save_config_to_disk();
        ctrlpanel_switched = 1;
        ctrlpanel_switch_tick = ticks + 300;
        close_res_confirm();
    } else if (c == 27 || c == 'n' || c == 'N') {
        revert_resolution();
    }
}

int res_confirm_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int by = py + ch - 34;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw / 2 - 76 && mx < px + cw / 2 - 8) return 1;
        if (mx >= px + cw / 2 + 8 && mx < px + cw / 2 + 76) return 1;
    }
    return 0;
}

