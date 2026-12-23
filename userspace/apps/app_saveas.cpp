#include "../../kernel/core/string.h"
#include "../../kernel/drivers/fat.h"
#include "app_saveas.hpp"
#include "app_paint.hpp"
#include "app_notepad.hpp"

extern "C" void user_ensure_dirs(int* out_desk, int* out_docs, int* out_pics);
extern "C" void desktop_add_file_icon(const char* name, int dir_clust);
extern int note_dir_clust;

static char saveas_buf[48] = "FILE.TXT";
static int  saveas_target = 0; /* 0 = Notepad, 1 = Paint */
static int  saveas_first_key = 1;
static int  saveas_loc = 1;    /* 0 = Desktop, 1 = Documents, 2 = Pictures */
static int  saveas_confirm_ow = 0; /* 1 = asking overwrite confirmation */

void open_saveas_dialog(int for_paint) {
    int ex = win_find(APP_SAVEAS);
    if (ex >= 0) {
        win_raise(ex);
        return;
    }
    saveas_target = for_paint;
    saveas_first_key = 1;
    saveas_confirm_ow = 0;
    saveas_loc = for_paint ? 2 : 1; /* Default: Pictures for Paint, Documents for Notepad */
    if (for_paint) {
        my_strcpy(saveas_buf, paint_filename[0] ? paint_filename : "UNTITLED.BMP");
    } else {
        my_strcpy(saveas_buf, current_note_file[0] ? current_note_file : "NOTE.TXT");
    }
    int dw = 330, dh = 165;
    int dx = (fw - dw) / 2, dy = (fh - dh) / 2;
    win_new(APP_SAVEAS, dx, dy, dw, dh, for_paint ? "Save Image As..." : "Save Text As...");
}

void saveas_close(void) {
    for (int i = 0; i < nwins; i++) {
        if (wins[i].app_id == APP_SAVEAS) {
            for (int j = i; j < nwins - 1; j++) wins[j] = wins[j + 1];
            nwins--;
            break;
        }
    }
}

void saveas_confirm(void) {
    if (!saveas_buf[0]) return;

    int has_dot = 0;
    for (int i = 0; saveas_buf[i]; i++) {
        if (saveas_buf[i] == '.') { has_dot = 1; break; }
    }
    if (!has_dot) {
        int l = my_strlen(saveas_buf);
        if (saveas_target == 1 && l <= 42) {
            my_strcat(saveas_buf, ".BMP");
        } else if (saveas_target == 0 && l <= 42) {
            my_strcat(saveas_buf, ".TXT");
        }
    }

    int d_cl = 0, doc_cl = 0, pic_cl = 0;
    user_ensure_dirs(&d_cl, &doc_cl, &pic_cl);
    int target_cl = (saveas_loc == 0) ? d_cl : ((saveas_loc == 2) ? pic_cl : doc_cl);

    if (!saveas_confirm_ow && fat_exists_in(target_cl, saveas_buf)) {
        saveas_confirm_ow = 1;
        return;
    }
    saveas_confirm_ow = 0;

    if (saveas_target == 1) {
        paint_dir_clust = target_cl;
        my_strcpy(paint_filename, saveas_buf);
        save_paint_bmp();
        for (int i = 0; i < nwins; i++) {
            if (wins[i].app_id == APP_PAINT) {
                char nt[48] = "Paint - ";
                int ni = 8;
                for (int k = 0; paint_filename[k] && ni < 46; k++) nt[ni++] = paint_filename[k];
                nt[ni] = 0;
                my_strcpy(wins[i].title, nt);
                break;
            }
        }
    } else {
        note_dir_clust = target_cl;
        my_strcpy(current_note_file, saveas_buf);
        note_save();
        for (int i = 0; i < nwins; i++) {
            if (wins[i].app_id == APP_NOTEPAD) {
                char nt[48] = "Notepad - ";
                int ni = 10;
                for (int k = 0; current_note_file[k] && ni < 46; k++) nt[ni++] = current_note_file[k];
                nt[ni] = 0;
                my_strcpy(wins[i].title, nt);
                break;
            }
        }
    }

    if (saveas_loc == 0 && fat_exists_in(d_cl, saveas_buf)) {
        desktop_add_file_icon(saveas_buf, d_cl);
    }
    saveas_close();
}

void draw_saveas(struct Window* w) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w);
    gui_rect(px, py, cw, win_client_h(w), 0xC0C0C0);

    if (saveas_confirm_ow) {
        /* Blue question mark (?) icon */
        int qx = px + 14, qy = py + 16;
        gui_rect(qx + 4, qy, 16, 24, 0x0040B0);
        gui_rect(qx, qy + 4, 24, 16, 0x0040B0);
        gui_rect(qx + 2, qy + 2, 20, 20, 0x0060E0);
        /* White '?' glyph */
        gui_rect(qx + 8, qy + 5, 8, 2, 0xFFFFFF);
        gui_rect(qx + 7, qy + 7, 2, 3, 0xFFFFFF);
        gui_rect(qx + 15, qy + 7, 2, 4, 0xFFFFFF);
        gui_rect(qx + 11, qy + 11, 4, 2, 0xFFFFFF);
        gui_rect(qx + 11, qy + 13, 2, 3, 0xFFFFFF);
        gui_rect(qx + 11, qy + 18, 2, 2, 0xFFFFFF);

        gui_print("File already exists!", px + 48, py + 16, 0x000000);
        gui_print("Overwrite existing file?", px + 48, py + 34, 0x000000);
        int by = py + 86;
        gui_btn(px + cw - 140, by, 60, 22, "Yes", 0);
        gui_btn(px + cw - 70, by, 60, 22, "No", 0);
        return;
    }

    gui_print("Save in:", px + 10, py + 8, 0x000000);
    const char* locs[3] = {"Desktop", "Documents", "Pictures"};
    for (int k = 0; k < 3; k++) {
        int bx = px + 68 + k * 82, by = py + 5;
        gui_btn(bx, by, 78, 20, locs[k], saveas_loc == k);
    }

    gui_print("Filename:", px + 10, py + 34, 0x000000);
    int ix = px + 10, iy = py + 52, iw = cw - 20, ih = 20;
    gui_rect(ix, iy, iw, ih, 0xFFFFFF);
    gui_hline(ix, iy, iw, 0x808080); gui_vline(ix, iy, ih, 0x808080);
    gui_hline(ix, iy + ih - 1, iw, 0xFFFFFF); gui_vline(ix + iw - 1, iy, ih, 0xFFFFFF);
    gui_print_clipped(saveas_buf, ix + 6, iy + 2, 0x000000, ix + iw - 6);

    if ((ticks / 40) & 1) {
        int sl = gui_str_width(saveas_buf);
        if (sl < iw - 10) gui_rect(ix + 6 + sl, iy + 3, 2, 14, 0x000000);
    }

    int by = py + 92;
    gui_btn(px + cw - 140, by, 60, 22, "Save", 0);
    gui_btn(px + cw - 70, by, 60, 22, "Cancel", 0);
}

void saveas_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w);
    if (saveas_confirm_ow) {
        int by = py + 86;
        if (mx >= px + cw - 140 && mx < px + cw - 80 && my >= by && my < by + 22) {
            saveas_confirm();
            return;
        }
        if (mx >= px + cw - 70 && mx < px + cw - 10 && my >= by && my < by + 22) {
            saveas_confirm_ow = 0;
            return;
        }
        return;
    }
    for (int k = 0; k < 3; k++) {
        int bx = px + 68 + k * 82, by = py + 5;
        if (mx >= bx && mx < bx + 78 && my >= by && my < by + 20) {
            saveas_loc = k;
            return;
        }
    }
    int by = py + 92;
    if (mx >= px + cw - 140 && mx < px + cw - 80 && my >= by && my < by + 22) {
        saveas_confirm();
        return;
    }
    if (mx >= px + cw - 70 && mx < px + cw - 10 && my >= by && my < by + 22) {
        saveas_close();
        return;
    }
}

void saveas_key(char c) {
    if (saveas_confirm_ow) {
        if (c == '\n' || c == 'y' || c == 'Y') { saveas_confirm(); return; }
        if (c == 27 || c == 'n' || c == 'N') { saveas_confirm_ow = 0; return; }
        return;
    }
    if (c == '\n') {
        saveas_confirm();
        return;
    }
    if (c == 27) {
        saveas_close();
        return;
    }
    if (c == '\b') {
        saveas_first_key = 0;
        int l = my_strlen(saveas_buf);
        if (l > 0) saveas_buf[l - 1] = 0;
        return;
    }
    if (is_brick_printable((u8)c)) {
        if (saveas_first_key) {
            saveas_buf[0] = 0;
            saveas_first_key = 0;
        }
        int l = my_strlen(saveas_buf);
        if (l < 42) {
            saveas_buf[l] = c;
            saveas_buf[l + 1] = 0;
        }
    }
}

int saveas_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w);
    if (saveas_confirm_ow) {
        int by = py + 86;
        if (my >= by && my < by + 22) {
            if (mx >= px + cw - 140 && mx < px + cw - 80) return 1;
            if (mx >= px + cw - 70 && mx < px + cw - 10) return 1;
        }
        return 0;
    }
    if (my >= py + 5 && my < py + 25 && mx >= px + 68 && mx < px + 68 + 3 * 82) return 1;
    int by = py + 92;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw - 140 && mx < px + cw - 80) return 1;
        if (mx >= px + cw - 70 && mx < px + cw - 10) return 1;
    }
    return 0;
}
