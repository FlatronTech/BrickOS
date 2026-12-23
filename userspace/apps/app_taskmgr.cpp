#include "app_taskmgr.hpp"
#include "../../kernel/core/string.h"
#include "../../kernel/drivers/drv_ide.h"

extern "C" int  doom_is_running(void);
extern "C" void doom_quit_session(void);

static int taskmgr_tab = 0; /* 0 = Processes, 1 = Performance */
static int taskmgr_sel = -1;

void taskmgr_init(void) {
    taskmgr_tab = 0;
    taskmgr_sel = -1;
}

/* Helper to get approximate real memory for a window app */
static u32 get_app_memory_kb(int app_id) {
    switch (app_id) {
        case APP_NOTEPAD:   return 64;
        case APP_PAINT:     return 1920;
        case APP_CALC:      return 32;
        case APP_TERMINAL:  return 128;
        case APP_EXPLORER:  return 96;
        case APP_CTRLPANEL: return 64;
        case APP_SETUP:     return 256;
        case APP_BRICKVER:  return 32;
        case APP_SYSINFO:   return 32;
        case APP_TASKMGR:   return 48;
        case APP_FILEPROPS: return 24;
        case APP_BMPVIEW:   return 512;
        case APP_SAVEAS:    return 32;
        case APP_DOOM:      return 16384;
        case APP_MEDIAPLAYER: return 2048;
        case APP_RECYCLEBIN: return 512;
        default:            return 48;
    }
}

/* Helper to get process display name */
static const char* get_app_proc_name(int app_id) {
    switch (app_id) {
        case APP_NOTEPAD:   return "Notepad (notepad.exe)";
        case APP_PAINT:     return "Paint (paint.exe)";
        case APP_CALC:      return "Calculator (calc.exe)";
        case APP_TERMINAL:  return "Terminal (cmd.exe)";
        case APP_EXPLORER:  return "Explorer (explorer.exe)";
        case APP_CTRLPANEL: return "Control Panel (control.exe)";
        case APP_SETUP:     return "BrickOS Setup (setup.exe)";
        case APP_BRICKVER:  return "About BrickOS (brickver.exe)";
        case APP_SYSINFO:   return "System Info (sysinfo.exe)";
        case APP_TASKMGR:   return "Task Manager (taskmgr.exe)";
        case APP_FILEPROPS: return "Properties (fileprops.exe)";
        case APP_BMPVIEW:   return "Image Viewer (bmpview.exe)";
        case APP_SAVEAS:    return "Save Dialog (saveas.exe)";
        case APP_DOOM:      return "DOOM (doom.exe)";
        case APP_MEDIAPLAYER: return "Media Player (mplayer.exe)";
        case APP_RECYCLEBIN: return "Recycle Bin";
        default:            return "Application";
    }
}

/* Helper to draw a progress bar with segmented LED-style blocks */
static void draw_meter_bar(int bx, int by, int bw, int bh, int percent, u32 fill_color) {
    gui_rect(bx, by, bw, bh, 0x000000);
    gui_hline(bx, by, bw, 0x808080);
    gui_vline(bx, by, bh, 0x808080);
    gui_hline(bx, by + bh - 1, bw, 0xFFFFFF);
    gui_vline(bx + bw - 1, by, bh, 0xFFFFFF);

    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;

    int inner_x = bx + 2, inner_y = by + 2;
    int inner_w = bw - 4, inner_h = bh - 4;
    gui_rect(inner_x, inner_y, inner_w, inner_h, 0x002000); /* Dark green background */

    int fill_w = (inner_w * percent) / 100;
    int seg_w = 6, gap = 2;
    for (int sx = inner_x + 1; sx < inner_x + fill_w; sx += (seg_w + gap)) {
        int w = seg_w;
        if (sx + w > inner_x + inner_w) w = (inner_x + inner_w) - sx;
        if (w > 0) {
            gui_rect(sx, inner_y + 1, w, inner_h - 2, fill_color);
        }
    }
}

void draw_taskmgr(struct Window* w) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Background */
    gui_rect(cx, cy, cw, ch, 0xC0C0C0);

    /* Tabs at top */
    const char* tabs[] = {"Processes", "Performance"};
    int tx = cx + 4;
    for (int i = 0; i < 2; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        int active = (taskmgr_tab == i);
        int ty = active ? cy + 2 : cy + 4;
        int th = active ? 22 : 20;

        gui_rect(tx, ty, tw, th, active ? 0xD4D0C8 : 0xC0C0C0);
        gui_hline(tx, ty, tw, 0xFFFFFF);
        gui_vline(tx, ty, th, 0xFFFFFF);
        gui_vline(tx + tw - 1, ty, th, 0x404040);
        if (!active) gui_hline(tx, ty + th - 1, tw, 0x808080);

        gui_print(tabs[i], tx + 10, ty + (active ? 4 : 3), active ? 0x000000 : 0x404040);
        tx += tw + 4;
    }
    gui_hline(cx, cy + 24, cw, 0xFFFFFF);

    /* Calculate dynamic memory usage */
    u32 fb_mem_kb = (u32)((fw * fh * 4) / 1024);
    u32 sys_mem_kb = 1024 + fb_mem_kb + 1440 + 32;
    u32 win_mem_kb = 0;
    for (int i = 0; i < nwins; i++) {
        win_mem_kb += get_app_memory_kb(wins[i].app_id);
    }
    if (doom_is_running()) win_mem_kb += 16384;
    u32 total_used_kb = sys_mem_kb + win_mem_kb;
    u32 total_used_mb = (total_used_kb + 1023) / 1024;
    u32 ram_total = total_ram_mb ? total_ram_mb : 128;
    u32 total_free_mb = ram_total > total_used_mb ? (ram_total - total_used_mb) : 0;
    int mem_percent = (int)((total_used_mb * 100) / ram_total);
    if (mem_percent > 100) mem_percent = 100;

    /* Dynamic CPU usage: 92-97% idle, active usage fluctuates realistically */
    u32 t_phase = (ticks / 50) % 5;
    int cpu_active = 2 + (int)t_phase + (doom_is_running() ? 12 : 0);
    if (nwins > 2) cpu_active += (nwins - 2);
    if (cpu_active > 35) cpu_active = 35;
    int cpu_idle = 100 - cpu_active;

    if (taskmgr_tab == 0) {
        /* ================= PROCESSES TAB ================= */
        int lx = cx + 6, ly = cy + 28, lw = cw - 12;

        /* Column Headers */
        gui_rect(lx, ly, lw, 18, 0xD4D0C8);
        gui_hline(lx, ly, lw, 0xFFFFFF);
        gui_vline(lx, ly, 18, 0xFFFFFF);
        gui_hline(lx, ly + 17, lw, 0x808080);
        gui_vline(lx + lw - 1, ly, 18, 0x808080);

        gui_print("Process Name", lx + 4, ly + 3, 0x000000);
        gui_vline(lx + 182, ly + 2, 14, 0x808080);
        gui_vline(lx + 183, ly + 2, 14, 0xFFFFFF);

        gui_print("PID", lx + 186, ly + 3, 0x000000);
        gui_vline(lx + 220, ly + 2, 14, 0x808080);
        gui_vline(lx + 221, ly + 2, 14, 0xFFFFFF);

        gui_print("CPU", lx + 224, ly + 3, 0x000000);
        gui_vline(lx + 264, ly + 2, 14, 0x808080);
        gui_vline(lx + 265, ly + 2, 14, 0xFFFFFF);

        gui_print("Memory", lx + 268, ly + 3, 0x000000);
        gui_vline(lx + 338, ly + 2, 14, 0x808080);
        gui_vline(lx + 339, ly + 2, 14, 0xFFFFFF);

        gui_print("Status", lx + 342, ly + 3, 0x000000);

        /* Process List View Frame */
        int vx = lx, vy = ly + 20, vw = lw, vh = 190;
        gui_rect(vx, vy, vw, vh, 0xFFFFFF);
        gui_hline(vx, vy, vw, 0x808080);
        gui_vline(vx, vy, vh, 0x808080);
        gui_hline(vx, vy + vh - 1, vw, 0xFFFFFF);
        gui_vline(vx + vw - 1, vy, vh, 0xFFFFFF);

        /* System processes info */
        struct {
            const char* name;
            int pid;
            int cpu;
            u32 mem_kb;
            const char* status;
        } sys_procs[5] = {
            {"System Idle Process",   0, 0,        16,         "Idle"},
            {"Kernel (brickos.elf)",  1, 1,        1024,       "Running"},
            {"GUI Compositor (wm.c)", 2, 2,        fb_mem_kb,  "Active"},
            {"IDE/FAT Subsystem",     3, 0,        1440,       "Ready"},
            {"PS/2 Input Driver",     4, 0,        32,         "Ready"}
        };

        int row_y = vy + 2;
        int has_doom = doom_is_running() ? 1 : 0;
        int total_rows = 5 + nwins + has_doom;

        /* Clip to list area */
        gui_set_clip(vx + 1, vy + 1, vw - 2, vh - 2);

        for (int r = 0; r < total_rows; r++) {
            if (row_y + 16 > vy + vh) break;

            int is_sel = (taskmgr_sel == r);
            u32 row_bg = is_sel ? 0x000080 : ((r & 1) ? 0xF4F6F8 : 0xFFFFFF);
            u32 text_c = is_sel ? 0xFFFFFF : 0x000000;
            u32 stat_c = is_sel ? 0x80FF80 : 0x008000;

            gui_rect(vx + 1, row_y, vw - 2, 16, row_bg);

            const char* pname = 0;
            char pid_buf[8];
            char cpu_buf[8];
            char mem_buf[16];
            const char* status_str = "Running";

            if (r < 5) {
                pname = sys_procs[r].name;
                itoa(pid_buf, (u32)sys_procs[r].pid);
                itoa(cpu_buf, (u32)sys_procs[r].cpu);
                itoa(mem_buf, sys_procs[r].mem_kb);
                status_str = sys_procs[r].status;
            } else if (r < 5 + nwins) {
                int wi = r - 5;
                pname = get_app_proc_name(wins[wi].app_id);
                itoa(pid_buf, (u32)(100 + wi));
                itoa(cpu_buf, (wi == nwins - 1) ? 2 : 0);
                itoa(mem_buf, get_app_memory_kb(wins[wi].app_id));
                if (wins[wi].minimized) {
                    status_str = "Minimized";
                    stat_c = is_sel ? 0xC0C0C0 : 0x808080;
                } else if (wi == nwins - 1) {
                    status_str = "Foreground";
                    stat_c = is_sel ? 0x80FF80 : 0x000080;
                } else {
                    status_str = "Running";
                }
            } else {
                pname = "DOOM (doom.exe)";
                itoa(pid_buf, (u32)(100 + nwins));
                itoa(cpu_buf, 12);
                itoa(mem_buf, 16384);
                status_str = "Suspended";
                stat_c = is_sel ? 0xFFFF80 : 0x804000;
            }

            int ri = my_strlen(cpu_buf);
            cpu_buf[ri++] = '%'; cpu_buf[ri] = 0;

            int mi = my_strlen(mem_buf);
            mem_buf[mi++] = ' '; mem_buf[mi++] = 'K'; mem_buf[mi++] = 'B'; mem_buf[mi] = 0;

            gui_print_clipped(pname, vx + 4, row_y + 2, text_c, vx + 180);
            gui_print(pid_buf, vx + 186, row_y + 2, text_c);
            gui_print(cpu_buf, vx + 224, row_y + 2, text_c);
            gui_print(mem_buf, vx + 268, row_y + 2, text_c);
            gui_print(status_str, vx + 342, row_y + 2, stat_c);

            row_y += 16;
        }

        gui_reset_clip();

        /* Bottom Action Buttons */
        int btn_y = vy + vh + 6;
        gui_btn(cx + cw - 180, btn_y, 80, 22, "Switch To", 0);
        gui_btn(cx + cw - 92,  btn_y, 84, 22, "End Task", 0);

        /* Bottom Status Bar */
        int sby = cy + ch - 20;
        gui_rect(cx, sby, cw, 20, 0xD4D0C8);
        gui_hline(cx, sby, cw, 0x808080);
        gui_hline(cx, sby + 1, cw, 0xFFFFFF);

        char pcount_buf[8];
        itoa(pcount_buf, (u32)total_rows);

        char cusage_buf[8];
        itoa(cusage_buf, (u32)cpu_active);
        int ci = my_strlen(cusage_buf);
        cusage_buf[ci++] = '%'; cusage_buf[ci] = 0;

        char musage_buf[12];
        itoa(musage_buf, total_used_mb);
        int mui = my_strlen(musage_buf);
        musage_buf[mui++] = ' '; musage_buf[mui++] = 'M'; musage_buf[mui++] = 'B'; musage_buf[mui] = 0;

        int sx = cx + 8;
        gui_print("Processes: ", sx, sby + 4, 0x000000);
        sx += gui_str_width("Processes: ");
        gui_print(pcount_buf, sx, sby + 4, 0x000080);
        sx += gui_str_width(pcount_buf) + 20;

        gui_print("CPU: ", sx, sby + 4, 0x000000);
        sx += gui_str_width("CPU: ");
        gui_print(cusage_buf, sx, sby + 4, 0x000080);
        sx += gui_str_width(cusage_buf) + 20;

        gui_print("RAM: ", sx, sby + 4, 0x000000);
        sx += gui_str_width("RAM: ");
        gui_print(musage_buf, sx, sby + 4, 0x000080);

    } else {
        /* ================= PERFORMANCE TAB ================= */
        int px0 = cx + 8, py0 = cy + 28, pw0 = cw - 16;

        /* --- Section 1: CPU Usage --- */
        gui_rect(px0, py0, pw0, 72, 0xD4D0C8);
        gui_hline(px0, py0, pw0, 0xFFFFFF);
        gui_vline(px0, py0, 72, 0xFFFFFF);
        gui_hline(px0, py0 + 71, pw0, 0x808080);
        gui_vline(px0 + pw0 - 1, py0, 72, 0x808080);

        gui_print("CPU Usage", px0 + 8, py0 + 4, 0x000080);

        char cpu_val[12];
        itoa(cpu_val, (u32)cpu_active);
        int cvi = my_strlen(cpu_val);
        cpu_val[cvi++] = '%'; cpu_val[cvi] = 0;
        gui_print(cpu_val, px0 + pw0 - 45, py0 + 4, 0x006000);

        draw_meter_bar(px0 + 8, py0 + 20, pw0 - 16, 18, cpu_active, 0x00E000);

        char cpu_name[48];
        get_cpu_brand(cpu_name, 44);
        int cx1 = px0 + 8;
        gui_print("Processor: ", cx1, py0 + 44, 0x000000);
        cx1 += gui_str_width("Processor: ");
        gui_print_clipped(cpu_name[0] ? cpu_name : "x86 Compatible", cx1, py0 + 44, 0x404040, px0 + pw0 - 8);

        char up_str[24];
        u32 total_sec = ticks / 100;
        u32 hrs = total_sec / 3600;
        u32 mins = (total_sec % 3600) / 60;
        u32 secs = total_sec % 60;
        itoa(up_str, hrs);
        int ui = my_strlen(up_str);
        up_str[ui++] = 'h'; up_str[ui++] = ' ';
        itoa(up_str + ui, mins);
        ui = my_strlen(up_str);
        up_str[ui++] = 'm'; up_str[ui++] = ' ';
        itoa(up_str + ui, secs);
        ui = my_strlen(up_str);
        up_str[ui++] = 's'; up_str[ui] = 0;
        int cx2 = px0 + 8;
        gui_print("Uptime: ", cx2, py0 + 56, 0x000000);
        cx2 += gui_str_width("Uptime: ");
        gui_print(up_str, cx2, py0 + 56, 0x000080);

        /* --- Section 2: Physical Memory (RAM) --- */
        int my0 = py0 + 78;
        gui_rect(px0, my0, pw0, 92, 0xD4D0C8);
        gui_hline(px0, my0, pw0, 0xFFFFFF);
        gui_vline(px0, my0, 92, 0xFFFFFF);
        gui_hline(px0, my0 + 91, pw0, 0x808080);
        gui_vline(px0 + pw0 - 1, my0, 92, 0x808080);

        gui_print("Physical Memory (RAM)", px0 + 8, my0 + 4, 0x000080);

        char mem_stat[32];
        itoa(mem_stat, total_used_mb);
        int msi = my_strlen(mem_stat);
        mem_stat[msi++] = ' '; mem_stat[msi++] = '/'; mem_stat[msi++] = ' ';
        itoa(mem_stat + msi, ram_total);
        msi = my_strlen(mem_stat);
        mem_stat[msi++] = ' '; mem_stat[msi++] = 'M'; mem_stat[msi++] = 'B'; mem_stat[msi] = 0;
        gui_print(mem_stat, px0 + pw0 - 110, my0 + 4, 0x006000);

        draw_meter_bar(px0 + 8, my0 + 20, pw0 - 16, 18, mem_percent, 0x00E060);

        /* Breakdown items */
        char k_buf[28];
        itoa(k_buf, total_used_mb);
        int ki = my_strlen(k_buf);
        k_buf[ki++] = ' '; k_buf[ki++] = 'M'; k_buf[ki++] = 'B'; k_buf[ki] = 0;
        int mx1 = px0 + 8;
        gui_print("In Use: ", mx1, my0 + 44, 0x000000);
        mx1 += gui_str_width("In Use: ");
        gui_print(k_buf, mx1, my0 + 44, 0x000080);

        char f_buf[28];
        itoa(f_buf, total_free_mb);
        int fi = my_strlen(f_buf);
        f_buf[fi++] = ' '; f_buf[fi++] = 'M'; f_buf[fi++] = 'B'; f_buf[fi] = 0;
        int mx2 = px0 + 170;
        gui_print("Available: ", mx2, my0 + 44, 0x000000);
        mx2 += gui_str_width("Available: ");
        gui_print(f_buf, mx2, my0 + 44, 0x008000);

        char fb_str[24];
        itoa(fb_str, fb_mem_kb);
        int fbi = my_strlen(fb_str);
        fb_str[fbi++] = ' '; fb_str[fbi++] = 'K'; fb_str[fbi++] = 'B'; fb_str[fbi] = 0;
        int mx3 = px0 + 8;
        gui_print("Kernel: 1024 KB  |  Backbuffer: ", mx3, my0 + 60, 0x505050);
        mx3 += gui_str_width("Kernel: 1024 KB  |  Backbuffer: ");
        gui_print(fb_str, mx3, my0 + 60, 0x505050);

        char rd_str[36];
        itoa(rd_str, win_mem_kb);
        int rdi = my_strlen(rd_str);
        rd_str[rdi++] = ' '; rd_str[rdi++] = 'K'; rd_str[rdi++] = 'B'; rd_str[rdi] = 0;
        int mx4 = px0 + 8;
        gui_print("Ramdisk: 1440 KB  |  Windows: ", mx4, my0 + 74, 0x505050);
        mx4 += gui_str_width("Ramdisk: 1440 KB  |  Windows: ");
        gui_print(rd_str, mx4, my0 + 74, 0x505050);

        /* --- Section 3: Disk I/O Activity --- */
        int dy0 = my0 + 98;
        gui_rect(px0, dy0, pw0, 78, 0xD4D0C8);
        gui_hline(px0, dy0, pw0, 0xFFFFFF);
        gui_vline(px0, dy0, 78, 0xFFFFFF);
        gui_hline(px0, dy0 + 77, pw0, 0x808080);
        gui_vline(px0 + pw0 - 1, dy0, 78, 0x808080);

        gui_print("Disk Activity (IDE Controller)", px0 + 8, dy0 + 4, 0x000080);

        struct IdeDrive* drv = ide_get_drive(0);
        if (drv && drv->present) {
            char dinfo[64];
            my_memcpy(dinfo, drv->model, 40);
            dinfo[40] = 0;
            int dx1 = px0 + 8;
            gui_print("Primary Drive: ", dx1, dy0 + 20, 0x000000);
            dx1 += gui_str_width("Primary Drive: ");
            gui_print(dinfo, dx1, dy0 + 20, 0x000080);

            char dsz[20];
            itoa(dsz, drv->size_mb);
            int dzi = my_strlen(dsz);
            dsz[dzi++] = ' '; dsz[dzi++] = 'M'; dsz[dzi++] = 'B'; dsz[dzi] = 0;
            int dx2 = px0 + 8;
            gui_print("Capacity: ", dx2, dy0 + 36, 0x000000);
            dx2 += gui_str_width("Capacity: ");
            gui_print(dsz, dx2, dy0 + 36, 0x000080);
        } else {
            gui_print("No IDE Primary drive detected.", px0 + 8, dy0 + 20, 0x606060);
        }

        /* I/O Counters */
        char io_read[28];
        u32 read_kb = (ide_sectors_read * 512) / 1024;
        itoa(io_read, read_kb);
        int ori = my_strlen(io_read);
        io_read[ori++] = ' '; io_read[ori++] = 'K'; io_read[ori++] = 'B'; io_read[ori] = 0;
        int dx3 = px0 + 8;
        gui_print("Read: ", dx3, dy0 + 54, 0x000000);
        dx3 += gui_str_width("Read: ");
        gui_print(io_read, dx3, dy0 + 54, 0x006000);

        char io_write[28];
        u32 write_kb = (ide_sectors_written * 512) / 1024;
        itoa(io_write, write_kb);
        int owi = my_strlen(io_write);
        io_write[owi++] = ' '; io_write[owi++] = 'K'; io_write[owi++] = 'B'; io_write[owi] = 0;
        int dx4 = px0 + 130;
        gui_print("Written: ", dx4, dy0 + 54, 0x000000);
        dx4 += gui_str_width("Written: ");
        gui_print(io_write, dx4, dy0 + 54, 0x000080);

        gui_print("Status: Active", px0 + 270, dy0 + 54, 0x008000);
    }
}

void taskmgr_click(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Tab clicks */
    const char* tabs[] = {"Processes", "Performance"};
    int tx = cx + 4;
    for (int i = 0; i < 2; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        if (mx >= tx && mx < tx + tw && my >= cy + 2 && my < cy + 24) {
            taskmgr_tab = i;
            return;
        }
        tx += tw + 4;
    }

    if (taskmgr_tab == 0) {
        int vx = cx + 6, vy = cy + 48, vw = cw - 12, vh = 190;

        /* Click inside process list */
        if (mx >= vx && mx < vx + vw && my >= vy && my < vy + vh) {
            int row = (my - vy) / 16;
            int total_rows = 5 + nwins;
            if (row >= 0 && row < total_rows) {
                taskmgr_sel = row;
            } else {
                taskmgr_sel = -1;
            }
            return;
        }

        /* Action Buttons */
        int btn_y = vy + vh + 6;

        /* Switch To Button */
        if (mx >= cx + cw - 180 && mx < cx + cw - 100 && my >= btn_y && my < btn_y + 22) {
            if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) {
                int win_idx = taskmgr_sel - 5;
                wins[win_idx].minimized = 0;
                wins[win_idx].visible = 1;
                win_raise(win_idx);
            } else if (doom_is_running() && taskmgr_sel == 5 + nwins) {
                open_app(APP_DOOM);
            }
            return;
        }

        /* End Task Button */
        if (mx >= cx + cw - 92 && mx < cx + cw - 8 && my >= btn_y && my < btn_y + 22) {
            if (taskmgr_sel >= 0 && taskmgr_sel < 5) {
                /* Killing a critical system process triggers BSOD */
                kernel_bsod("CRITICAL_PROCESS_DIED", 0x000000EFu, (u32)taskmgr_sel, 0);
            } else if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) {
                int win_idx = taskmgr_sel - 5;
                win_close(win_idx);
                taskmgr_sel = -1;
            } else if (doom_is_running() && taskmgr_sel == 5 + nwins) {
                doom_quit_session();
                taskmgr_sel = -1;
            }
            return;
        }

        /* Switch To Button */
        if (mx >= cx + cw - 180 && mx < cx + cw - 100 && my >= btn_y && my < btn_y + 22) {
            if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) {
                int win_idx = taskmgr_sel - 5;
                win_raise(win_idx);
            }
            return;
        }
    }
}

int taskmgr_is_hover_link(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w);

    /* Tabs hover */
    const char* tabs[] = {"Processes", "Performance"};
    int tx = cx + 4;
    for (int i = 0; i < 2; i++) {
        int tw = gui_str_width(tabs[i]) + 20;
        if (mx >= tx && mx < tx + tw && my >= cy + 2 && my < cy + 24) return 1;
        tx += tw + 4;
    }

    if (taskmgr_tab == 0) {
        int vx = cx + 6, vy = cy + 48, vh = 190;
        int btn_y = vy + vh + 6;

        /* End Task Button hover */
        if (mx >= cx + cw - 92 && mx < cx + cw - 8 && my >= btn_y && my < btn_y + 22) {
            if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) return 1;
        }

        /* Switch To Button hover */
        if (mx >= cx + cw - 180 && mx < cx + cw - 100 && my >= btn_y && my < btn_y + 22) {
            if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) return 1;
        }
    }

    return 0;
}

void taskmgr_key(char c) {
    if (c == '\t' || c == KEY_LEFT || c == KEY_RIGHT) {
        taskmgr_tab = !taskmgr_tab;
        return;
    }

    if (taskmgr_tab == 0) {
        int total_rows = 5 + nwins;
        if (c == KEY_UP) {
            if (taskmgr_sel > 0) taskmgr_sel--;
            else taskmgr_sel = total_rows - 1;
        } else if (c == KEY_DOWN) {
            if (taskmgr_sel < total_rows - 1) taskmgr_sel++;
            else taskmgr_sel = 0;
        } else if (c == '\n') {
            /* Switch to window if selected */
            if (taskmgr_sel >= 5 && taskmgr_sel < 5 + nwins) {
                win_raise(taskmgr_sel - 5);
            }
        } else if (c == 27) { /* Esc */
            taskmgr_sel = -1;
        }
    }
}
