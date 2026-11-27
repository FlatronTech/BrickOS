#include "../../kernel/core/string.h"
#include "app_fileprops.hpp"

static char fileprops_name[16] = "";
static u32  fileprops_size = 0;
static char fileprops_type[24] = "";
static int  fileprops_clusters = 0;

static void format_bytes_commas(char* out, u32 v) {
    char tmp[16];
    itoa(tmp, v);
    int len = my_strlen(tmp);
    int oi = 0;
    for (int i = 0; i < len; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[oi++] = ',';
        out[oi++] = tmp[i];
    }
    out[oi] = 0;
}

void open_file_props(const char* nm, u32 sz, const char* ty, int clust) {
    int i = 0;
    while (nm[i] && i < 15) {
        fileprops_name[i] = nm[i];
        i++;
    }
    fileprops_name[i] = 0;
    fileprops_size = sz;

    i = 0;
    while (ty[i] && i < 23) {
        fileprops_type[i] = ty[i];
        i++;
    }
    fileprops_type[i] = 0;
    fileprops_clusters = clust;

    char title[36];
    my_strcpy(title, fileprops_name);
    my_strcat(title, " Properties");

    int ex = win_find(APP_FILEPROPS);
    if (ex >= 0) {
        win_raise(ex);
        my_strcpy(wins[nwins - 1].title, title);
        wins[nwins - 1].minimized = 0;
        wins[nwins - 1].visible = 1;
        return;
    }
    win_new(APP_FILEPROPS, 200, 100, 340, 340, title);
}

static void draw_checkbox(int x, int y, const char* label, int checked) {
    gui_rect(x, y, 13, 13, 0xFFFFFF);
    gui_hline(x, y, 13, 0x808080); gui_vline(x, y, 13, 0x808080);
    gui_hline(x, y + 12, 13, 0xFFFFFF); gui_vline(x + 12, y, 13, 0xFFFFFF);
    if (checked) {
        gui_pixel(x + 3, y + 6, 0x000000);
        gui_pixel(x + 4, y + 7, 0x000000);
        gui_pixel(x + 5, y + 8, 0x000000);
        gui_pixel(x + 6, y + 7, 0x000000);
        gui_pixel(x + 7, y + 6, 0x000000);
        gui_pixel(x + 8, y + 5, 0x000000);
        gui_pixel(x + 9, y + 4, 0x000000);
        gui_pixel(x + 3, y + 7, 0x000000);
        gui_pixel(x + 4, y + 8, 0x000000);
        gui_pixel(x + 5, y + 9, 0x000000);
        gui_pixel(x + 6, y + 8, 0x000000);
        gui_pixel(x + 7, y + 7, 0x000000);
        gui_pixel(x + 8, y + 6, 0x000000);
        gui_pixel(x + 9, y + 5, 0x000000);
    }
    gui_print(label, x + 19, y - 1, 0x000000);
}

void draw_fileprops(struct Window* w) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Classic Windows gray dialog background */
    gui_rect(px, py, cw, ch, 0xC0C0C0);

    /* Tab header: "General" */
    int tx = px + 8, ty = py + 8, tw = 60, th = 20;
    int pan_x = px + 8, pan_y = ty + th - 1, pan_w = cw - 16, pan_h = ch - 52;

    /* Main tab page panel (3D raised) */
    gui_rect(pan_x, pan_y, pan_w, pan_h, 0xC0C0C0);
    gui_hline(pan_x, pan_y, pan_w, 0xFFFFFF);
    gui_vline(pan_x, pan_y, pan_h, 0xFFFFFF);
    gui_hline(pan_x, pan_y + pan_h - 1, pan_w, 0x404040);
    gui_vline(pan_x + pan_w - 1, pan_y, pan_h, 0x404040);
    gui_hline(pan_x + 1, pan_y + pan_h - 2, pan_w - 2, 0x808080);
    gui_vline(pan_x + pan_w - 2, pan_y + 1, pan_h - 2, 0x808080);

    /* Active tab overlaps top border */
    gui_rect(tx, ty, tw, th + 1, 0xC0C0C0);
    gui_hline(tx + 1, ty, tw - 2, 0xFFFFFF);
    gui_vline(tx, ty + 1, th, 0xFFFFFF);
    gui_vline(tx + tw - 1, ty + 1, th, 0x404040);
    gui_vline(tx + tw - 2, ty + 2, th - 1, 0x808080);
    gui_print("General", tx + 10, ty + 3, 0x000000);

    /* Icon + Name box inside General tab */
    int ix = pan_x + 16, iy = pan_y + 14;
    int is_dir = (my_strcmp(fileprops_type, "Folder") == 0);
    if (is_dir) {
        gui_rect(ix + 2, iy + 4, 12, 4, 0xD0A000);
        gui_hline(ix + 2, iy + 4, 12, 0xFFE880);
        gui_rect(ix + 1, iy + 8, 30, 20, 0xFFD040);
        gui_hline(ix + 1, iy + 8, 30, 0xFFF0A0);
        gui_vline(ix + 1, iy + 8, 20, 0xFFF0A0);
        gui_hline(ix + 1, iy + 27, 30, 0x805800);
        gui_vline(ix + 30, iy + 8, 20, 0x805800);
    } else {
        gui_rect(ix + 2, iy, 26, 30, 0xFFFFFF);
        gui_hline(ix + 2, iy, 20, 0x808080); gui_vline(ix + 2, iy, 30, 0x808080);
        gui_hline(ix + 2, iy + 29, 26, 0x404040); gui_vline(ix + 27, iy + 6, 24, 0x404040);
        gui_rect(ix + 22, iy, 6, 6, 0xC0C0C0);
        gui_hline(ix + 22, iy + 5, 6, 0x404040); gui_vline(ix + 22, iy, 6, 0x404040);
        gui_hline(ix + 6, iy + 12, 16, 0x000080);
        gui_hline(ix + 6, iy + 16, 17, 0x606060);
        gui_hline(ix + 6, iy + 20, 14, 0x606060);
        gui_hline(ix + 6, iy + 24, 16, 0x606060);
    }

    /* Name textbox */
    int nbx = ix + 44, nby = iy + 6, nbw = pan_w - 76, nbh = 20;
    gui_rect(nbx, nby, nbw, nbh, 0xFFFFFF);
    gui_hline(nbx, nby, nbw, 0x808080); gui_vline(nbx, nby, nbh, 0x808080);
    gui_hline(nbx, nby + nbh - 1, nbw, 0xFFFFFF); gui_vline(nbx + nbw - 1, nby, nbh, 0xFFFFFF);
    gui_print_clipped(fileprops_name, nbx + 5, nby + 3, 0x000000, nbx + nbw - 4);

    /* Divider 1 */
    int d1y = iy + 40;
    gui_hline(pan_x + 12, d1y, pan_w - 24, 0x808080);
    gui_hline(pan_x + 12, d1y + 1, pan_w - 24, 0xFFFFFF);

    /* Metadata rows */
    int lx = pan_x + 16;
    int vx = pan_x + 102;
    int max_vx = pan_x + pan_w - 12;
    int ry = d1y + 12;

    gui_print("Type:", lx, ry, 0x000000);
    gui_print_clipped(fileprops_type, vx, ry, 0x000000, max_vx);
    ry += 22;

    gui_print("Location:", lx, ry, 0x000000);
    gui_print("C:\\", vx, ry, 0x000000);
    ry += 22;

    /* Size in Windows style: e.g. "25 bytes" or "1.41 KB (1,440 bytes)" */
    char sz_str[40];
    char b_commas[16];
    format_bytes_commas(b_commas, fileprops_size);
    if (fileprops_size >= 1024) {
        format_size(sz_str, fileprops_size);
        my_strcat(sz_str, " (");
        my_strcat(sz_str, b_commas);
        my_strcat(sz_str, " bytes)");
    } else {
        my_strcpy(sz_str, b_commas);
        my_strcat(sz_str, " bytes");
    }
    gui_print("Size:", lx, ry, 0x000000);
    gui_print_clipped(is_dir ? "0 bytes" : sz_str, vx, ry, 0x000000, max_vx);
    ry += 22;

    /* Size on disk in bytes/KB (never "clusters") */
    u32 disk_bytes = (fileprops_clusters > 0) ? (u32)fileprops_clusters * 512 : ((fileprops_size + 511) / 512) * 512;
    if (disk_bytes == 0 && !is_dir && fileprops_size > 0) disk_bytes = 512;
    char dsk_str[40];
    char d_commas[16];
    format_bytes_commas(d_commas, disk_bytes);
    if (disk_bytes >= 1024) {
        format_size(dsk_str, disk_bytes);
        my_strcat(dsk_str, " (");
        my_strcat(dsk_str, d_commas);
        my_strcat(dsk_str, " bytes)");
    } else {
        my_strcpy(dsk_str, d_commas);
        my_strcat(dsk_str, " bytes");
    }
    gui_print("Size on disk:", lx, ry, 0x000000);
    gui_print_clipped(dsk_str, vx, ry, 0x000000, max_vx);
    ry += 26;

    /* Divider 2 */
    gui_hline(pan_x + 12, ry, pan_w - 24, 0x808080);
    gui_hline(pan_x + 12, ry + 1, pan_w - 24, 0xFFFFFF);
    ry += 12;

    /* Attributes checkboxes */
    gui_print("Attributes:", lx, ry, 0x000000);
    draw_checkbox(vx, ry + 1, "Read-only", 0);
    draw_checkbox(vx + 90, ry + 1, "Hidden", 0);
    draw_checkbox(vx, ry + 21, "Archive", is_dir ? 0 : 1);

    /* Bottom buttons (OK, Cancel) aligned right */
    int by = py + ch - 28;
    gui_btn(px + cw - 156, by, 70, 22, "OK", 0);
    gui_btn(px + cw - 78,  by, 70, 22, "Cancel", 0);
}

int fileprops_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int by = py + ch - 28;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw - 156 && mx < px + cw - 86) return 1;
        if (mx >= px + cw - 78  && mx < px + cw - 8)  return 1;
    }
    return 0;
}

int fileprops_is_hover_link(struct Window* w, int mx, int my) {
    return fileprops_click(w, mx, my);
}
