/* app_recyclebin.cpp — BrickOS Recycle Bin
 * Stores deleted files inside /RECYCLED on FAT and tracks original names/dirs
 * in /RECYCLED/RBINDEX.DAT. Supports Restore, Delete, and Empty Recycle Bin.
 */
#include "../../kernel/core/kernel.h"
#include "../../kernel/core/string.h"
#include "../../kernel/drivers/fat.h"
#include "app_recyclebin.hpp"

#define RB_MAX_ITEMS 32
#define RB_TMP_BUF   ((u8*)(safe_mem_base + 0x780000u))
#define RB_TMP_MAX   (512 * 1024)

struct RbEntry {
    int  used;
    int  orig_dir_clust;
    u32  size;
    char orig_name[48];
    char rec_name[16];
};

static struct RbEntry rb_items[RB_MAX_ITEMS];
static int  rb_loaded = 0;
static int  rb_dir_clust = -1;
static int  rb_selected = -1;
static int  rb_next_id = 1;
static char rb_status[64] = "Ready";

static int rb_ensure_dir(void) {
    if (rb_dir_clust > 0) return rb_dir_clust;
    int cl = fat_find_dir_in(0, "RECYCLED");
    if (cl <= 0) {
        if (fat_mkdir_in(0, "RECYCLED") == 0) {
            cl = fat_find_dir_in(0, "RECYCLED");
        }
    }
    rb_dir_clust = cl;
    return rb_dir_clust;
}

static void rb_save_index(void) {
    int d = rb_ensure_dir();
    if (d <= 0) return;
    fat_write_file_in(d, "RBINDEX.DAT", (const u8*)rb_items, (int)sizeof(rb_items));
    fat_flush_to_hdd();
}

static void rb_load_index(void) {
    if (rb_loaded) return;
    rb_loaded = 1;
    my_memset(rb_items, 0, sizeof(rb_items));
    int d = rb_ensure_dir();
    if (d > 0) {
        int r = fat_read_file_in(d, "RBINDEX.DAT", (u8*)rb_items, (int)sizeof(rb_items));
        if (r == (int)sizeof(rb_items)) {
            int max_id = 0;
            for (int i = 0; i < RB_MAX_ITEMS; i++) {
                if (rb_items[i].used) max_id = i + 1;
            }
            rb_next_id = max_id + 1;
        } else {
            my_memset(rb_items, 0, sizeof(rb_items));
        }
    }
}

int recycle_count(void) {
    if (!rb_loaded) rb_load_index();
    int cnt = 0;
    for (int i = 0; i < RB_MAX_ITEMS; i++) {
        if (rb_items[i].used) cnt++;
    }
    return cnt;
}

int recycle_move_to_bin(int src_dir_clust, const char* name) {
    if (!name || !name[0]) return -1;
    rb_load_index();
    int d = rb_ensure_dir();
    if (d <= 0) return -1;

    /* If deleting from inside RECYCLED, delete permanently */
    if (src_dir_clust == d) {
        fat_delete_in(src_dir_clust, name);
        fat_flush_to_hdd();
        return 0;
    }

    int slot = -1;
    for (int i = 0; i < RB_MAX_ITEMS; i++) {
        if (!rb_items[i].used) { slot = i; break; }
    }
    if (slot < 0) return -1;

    int sz = fat_read_file_in(src_dir_clust, name, RB_TMP_BUF, RB_TMP_MAX);
    if (sz < 0) return -1;

    /* Build unique 8.3 name RBxxxx.DAT */
    char rname[16];
    for (;;) {
        char nb[12];
        itoa(nb, (u32)rb_next_id++);
        my_strcpy(rname, "RB");
        my_strcat(rname, nb);
        my_strcat(rname, ".DAT");
        if (!fat_exists_in(d, rname)) break;
    }

    if (fat_write_file_in(d, rname, RB_TMP_BUF, sz) != 0) {
        return -1;
    }
    fat_delete_in(src_dir_clust, name);

    rb_items[slot].used = 1;
    rb_items[slot].orig_dir_clust = src_dir_clust;
    rb_items[slot].size = (u32)sz;
    int k = 0;
    while (name[k] && k < 47) { rb_items[slot].orig_name[k] = name[k]; k++; }
    rb_items[slot].orig_name[k] = 0;
    my_strcpy(rb_items[slot].rec_name, rname);

    rb_save_index();
    return 0;
}

static void rb_restore_item(int idx) {
    if (idx < 0 || idx >= RB_MAX_ITEMS || !rb_items[idx].used) return;
    int d = rb_ensure_dir();
    if (d <= 0) return;

    int sz = fat_read_file_in(d, rb_items[idx].rec_name, RB_TMP_BUF, RB_TMP_MAX);
    if (sz >= 0) {
        if (fat_write_file_in(rb_items[idx].orig_dir_clust, rb_items[idx].orig_name, RB_TMP_BUF, sz) == 0) {
            fat_delete_in(d, rb_items[idx].rec_name);
            rb_items[idx].used = 0;
            rb_save_index();
            my_strcpy(rb_status, "Restored: ");
            int sl = my_strlen(rb_status);
            int k = 0;
            while (rb_items[idx].orig_name[k] && sl < 62) rb_status[sl++] = rb_items[idx].orig_name[k++];
            rb_status[sl] = 0;
            rb_selected = -1;
            return;
        }
    }
    my_strcpy(rb_status, "Restore failed.");
}

static void rb_delete_perm(int idx) {
    if (idx < 0 || idx >= RB_MAX_ITEMS || !rb_items[idx].used) return;
    int d = rb_ensure_dir();
    if (d > 0) fat_delete_in(d, rb_items[idx].rec_name);
    rb_items[idx].used = 0;
    rb_save_index();
    my_strcpy(rb_status, "File permanently deleted.");
    rb_selected = -1;
}

static void rb_empty_all(void) {
    int d = rb_ensure_dir();
    for (int i = 0; i < RB_MAX_ITEMS; i++) {
        if (rb_items[i].used) {
            if (d > 0) fat_delete_in(d, rb_items[i].rec_name);
            rb_items[i].used = 0;
        }
    }
    rb_save_index();
    rb_selected = -1;
    my_strcpy(rb_status, "Recycle Bin emptied.");
}

void recyclebin_init(void) {
    rb_load_index();
    rb_selected = -1;
    int cnt = recycle_count();
    if (cnt == 0) my_strcpy(rb_status, "Recycle Bin is empty.");
    else my_strcpy(rb_status, "Select a file to Restore or Delete.");
}

#define RB_ROW_H 18
#define RB_ROWS  9

void draw_recyclebin(struct Window* w) {
    rb_load_index();
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    gui_rect(px, py, cw, ch, 0xC0C0C0);

    /* Toolbar buttons */
    gui_btn(px + 8,   py + 6, 80,  22, "Restore", 0);
    gui_btn(px + 94,  py + 6, 80,  22, "Delete",  0);
    gui_btn(px + 180, py + 6, 130, 22, "Empty Recycle Bin", 0);

    /* List box */
    int lx = px + 8, ly = py + 34, lw = cw - 16, lh = RB_ROWS * RB_ROW_H + 2;
    gui_rect(lx, ly, lw, lh, 0xFFFFFF);
    gui_hline(lx, ly, lw, 0x808080); gui_vline(lx, ly, lh, 0x808080);
    gui_hline(lx, ly + lh - 1, lw, 0xFFFFFF); gui_vline(lx + lw - 1, ly, lh, 0xFFFFFF);

    int row = 0;
    for (int i = 0; i < RB_MAX_ITEMS && row < RB_ROWS; i++) {
        if (!rb_items[i].used) continue;
        int ry = ly + 1 + row * RB_ROW_H;
        int sel = (i == rb_selected);
        if (sel) gui_rect(lx + 1, ry, lw - 2, RB_ROW_H, 0x000080);
        u32 tc = sel ? 0xFFFFFF : 0x000000;
        gui_print_clipped(rb_items[i].orig_name, lx + 6, ry + 2, tc, lx + lw - 80);

        char szb[16];
        itoa(szb, rb_items[i].size);
        my_strcat(szb, " B");
        gui_print(szb, lx + lw - 72, ry + 2, tc);
        row++;
    }
    if (row == 0) {
        gui_print("Recycle Bin is empty.", lx + 8, ly + 8, 0x808080);
    }

    /* Status bar */
    int sy = ly + lh + 6;
    gui_rect(px + 8, sy, cw - 16, 18, 0xDDDDDD);
    gui_hline(px + 8, sy, cw - 16, 0x808080); gui_vline(px + 8, sy, 18, 0x808080);
    gui_hline(px + 8, sy + 17, cw - 16, 0xFFFFFF); gui_vline(px + cw - 9, sy, 18, 0xFFFFFF);
    gui_print_clipped(rb_status, px + 12, sy + 2, 0x000000, px + cw - 12);
}

void recyclebin_click(struct Window* w, int mx, int my) {
    rb_load_index();
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w);

    /* Buttons */
    if (my >= py + 6 && my < py + 28) {
        if (mx >= px + 8 && mx < px + 88) { rb_restore_item(rb_selected); return; }
        if (mx >= px + 94 && mx < px + 174) { rb_delete_perm(rb_selected); return; }
        if (mx >= px + 180 && mx < px + 310) { rb_empty_all(); return; }
    }

    /* List click */
    int lx = px + 8, ly = py + 34, lw = cw - 16, lh = RB_ROWS * RB_ROW_H + 2;
    if (mx >= lx && mx < lx + lw && my >= ly && my < ly + lh) {
        int click_row = (my - ly - 1) / RB_ROW_H;
        int row = 0;
        rb_selected = -1;
        for (int i = 0; i < RB_MAX_ITEMS; i++) {
            if (!rb_items[i].used) continue;
            if (row == click_row) {
                rb_selected = i;
                my_strcpy(rb_status, "Selected: ");
                int sl = my_strlen(rb_status);
                int k = 0;
                while (rb_items[i].orig_name[k] && sl < 62) rb_status[sl++] = rb_items[i].orig_name[k++];
                rb_status[sl] = 0;
                break;
            }
            row++;
        }
    }
}

int recyclebin_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w);
    if (my >= py + 6 && my < py + 28) {
        if ((mx >= px + 8 && mx < px + 88) ||
            (mx >= px + 94 && mx < px + 174) ||
            (mx >= px + 180 && mx < px + 310)) return 1;
    }
    return 0;
}
