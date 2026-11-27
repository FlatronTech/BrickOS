#include "app_setup.hpp"
#include "../../kernel/core/string.h"
#include "../../kernel/drivers/drv_ide.h"

enum SetupStep {
    SETUP_WELCOME = 0,
    SETUP_PARTITION = 1,
    SETUP_INSTALLING = 2,
    SETUP_COMPLETE = 3
};

static void open_setup_warn_dialog(void) {
    int ex = win_find(APP_SETUP_WARN);
    if (ex >= 0) {
        win_raise(ex);
        return;
    }
    int dw = 320, dh = 140;
    win_new(APP_SETUP_WARN, (fw - dw) / 2, (fh - dh) / 2, dw, dh, "Warning: Disk Format");
}

static void close_setup_warn_dialog(void) {
    int idx = win_find(APP_SETUP_WARN);
    if (idx >= 0) {
        for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
        nwins--;
    }
}

static int current_step = SETUP_WELCOME;
static int target_drive = 0;
static int part_mode = 0; /* 0 = Automatic, 1 = Manual */
static int manual_size_idx = 0; /* 0 = 32 MB, 1 = 64 MB, 2 = 128 MB, 3 = Entire Disk */
static int install_progress = 0;
static const char* install_status = "";
static u32 install_start_tick = 0;
static u32 target_part_sectors = 0;

void setup_init(void) {
    current_step = SETUP_WELCOME;
    target_drive = 0;
    part_mode = 0;
    manual_size_idx = 0;
    install_progress = 0;
    install_status = "Waiting to begin installation...";
    ide_init();
    serial_print("[Setup] Wizard initialized.\n");
}

void draw_setup(struct Window* w) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    /* Background */
    gui_rect(cx, cy, cw, ch, 0xC0C0C0);

    /* Left banner (Classic Windows/BrickOS blue setup sidebar) */
    int side_w = 116;
    gui_rect(cx, cy, side_w, ch, 0x000080);
    gui_print("BrickOS", cx + 16, cy + 24, 0xFFFFFF);
    gui_print("Setup Wizard", cx + 16, cy + 42, 0x90C0FF);
    gui_print("Version 2.0", cx + 16, cy + 60, 0x90C0FF);

    /* Main content area */
    int mx = cx + side_w + 14;
    int mw = cw - side_w - 24;

    if (current_step == SETUP_WELCOME) {
        gui_print("Step 1: Select Target Disk", mx, cy + 14, 0x000080);
        gui_hline(mx, cy + 32, mw, 0x808080);
        gui_hline(mx, cy + 33, mw, 0xFFFFFF);

        gui_print("Welcome to the BrickOS Setup Wizard!", mx, cy + 42, 0x000080);
        gui_print("This wizard installs BrickOS onto your", mx, cy + 58, 0x000000);
        gui_print("IDE hard disk.", mx, cy + 72, 0x000000);
        gui_print("Select the target disk to install BrickOS:", mx, cy + 92, 0x000000);

        int hdd_slots[IDE_MAX_DRIVES];
        int hdd_count = 0;
        for (int i = 0; i < IDE_MAX_DRIVES; i++) {
            struct IdeDrive* d = ide_get_drive(i);
            if (d && d->present && !d->is_cdrom) {
                hdd_slots[hdd_count++] = i;
            }
        }
        if (hdd_count == 0) {
            gui_print("[!] No IDE hard disks detected!", mx + 10, cy + 114, 0x880000);
            gui_print("Attach an IDE disk (-hda) and retry.", mx + 10, cy + 130, 0x555555);
        } else {
            int valid_target = 0;
            for (int k = 0; k < hdd_count; k++) {
                if (target_drive == hdd_slots[k]) { valid_target = 1; break; }
            }
            if (!valid_target) target_drive = hdd_slots[0];

            for (int k = 0; k < hdd_count && k < 3; k++) {
                int i = hdd_slots[k];
                struct IdeDrive* d = ide_get_drive(i);
                if (!d || !d->present) continue;

                int dy = cy + 114 + k * 26;
                int is_sel = (target_drive == i);

                /* Radio circle / box */
                gui_rect(mx + 10, dy, 14, 14, 0xFFFFFF);
                gui_hline(mx + 10, dy, 14, 0x000000); gui_vline(mx + 10, dy, 14, 0x000000);
                if (is_sel) {
                    gui_rect(mx + 13, dy + 3, 8, 8, 0x000080);
                }

                char dtext[64];
                my_strcpy(dtext, "Disk ");
                char num[4]; itoa(num, i); my_strcat(dtext, num);
                my_strcat(dtext, ": ");
                my_strcat(dtext, d->model[0] ? d->model : "ATA Disk");
                my_strcat(dtext, " (");
                char sz[12]; itoa(sz, d->size_mb); my_strcat(dtext, sz);
                my_strcat(dtext, " MB / ");
                char szkb[16]; itoa(szkb, d->total_sectors / 2); my_strcat(dtext, szkb);
                my_strcat(dtext, " KB)");

                gui_print(dtext, mx + 32, dy + 1, is_sel ? 0x000080 : 0x000000);
            }
        }
    } else if (current_step == SETUP_PARTITION) {
        gui_print("Step 2: Disk Partitioning", mx, cy + 14, 0x000080);
        gui_hline(mx, cy + 32, mw, 0x808080);
        gui_hline(mx, cy + 33, mw, 0xFFFFFF);

        gui_print("Choose how to partition the selected disk:", mx, cy + 42, 0x000000);

        /* Option 1: Automatic */
        int r1_y = cy + 66;
        gui_rect(mx + 10, r1_y, 14, 14, 0xFFFFFF);
        gui_hline(mx + 10, r1_y, 14, 0x000000); gui_vline(mx + 10, r1_y, 14, 0x000000);
        if (part_mode == 0) gui_rect(mx + 13, r1_y + 3, 8, 8, 0x000080);
        gui_print("Automatic Partitioning (Recommended)", mx + 32, r1_y + 1, part_mode == 0 ? 0x000080 : 0x000000);
        gui_print("Creates 1 bootable FAT32 system partition.", mx + 32, r1_y + 18, 0x555555);

        /* Option 2: Manual */
        int r2_y = cy + 104;
        gui_rect(mx + 10, r2_y, 14, 14, 0xFFFFFF);
        gui_hline(mx + 10, r2_y, 14, 0x000000); gui_vline(mx + 10, r2_y, 14, 0x000000);
        if (part_mode == 1) gui_rect(mx + 13, r2_y + 3, 8, 8, 0x000080);
        gui_print("Manual Partitioning (Select custom size)", mx + 32, r2_y + 1, part_mode == 1 ? 0x000080 : 0x000000);

        if (part_mode == 1) {
            const char* sz_opts[4] = {"32 MB", "64 MB", "128 MB", "Max Disk"};
            for (int k = 0; k < 4; k++) {
                int bx = mx + 40 + k * 68, by = r2_y + 22;
                int is_cur = (manual_size_idx == k);
                gui_btn(bx, by, 62, 20, sz_opts[k], is_cur);
            }
        }
    } else if (current_step == SETUP_INSTALLING) {
        gui_print("Step 3: Installing BrickOS...", mx, cy + 14, 0x000080);
        gui_hline(mx, cy + 32, mw, 0x808080);
        gui_hline(mx, cy + 33, mw, 0xFFFFFF);

        gui_print("Installing BrickOS. Please wait...", mx, cy + 50, 0x000000);
        gui_print(install_status, mx, cy + 74, 0x000080);

        /* Progress Bar */
        int pbx = mx, pby = cy + 100, pbw = mw - 10, pbh = 18;
        gui_rect(pbx, pby, pbw, pbh, 0xFFFFFF);
        gui_hline(pbx, pby, pbw, 0x808080); gui_vline(pbx, pby, pbh, 0x808080);
        gui_hline(pbx, pby + pbh - 1, pbw, 0xFFFFFF); gui_vline(pbx + pbw - 1, pby, pbh, 0xFFFFFF);

        int fill_w = (pbw - 4) * install_progress / 100;
        if (fill_w > 0) {
            gui_rect(pbx + 2, pby + 2, fill_w, pbh - 4, 0x000080);
        }

        /* Perform real installation steps with disk writes */
        if (install_progress < 100) {
            if (ticks - install_start_tick > 15) {
                install_start_tick = ticks;

                if (install_progress == 0) {
                    install_progress = 25;
                    install_status = "Creating MBR partition table...";
                    struct IdeDrive* drv = ide_get_drive(target_drive);
                    u32 total_sec = drv ? drv->total_sectors : 0;
                    if (total_sec == 0 && drv && drv->size_mb > 0) total_sec = drv->size_mb * 2048;
                    if (total_sec == 0) total_sec = 131072;
                    target_part_sectors = (total_sec > 2048) ? (total_sec - 2048) : 0;
                    if (part_mode == 1) {
                        if (manual_size_idx == 0) target_part_sectors = 32 * 2048;
                        else if (manual_size_idx == 1) target_part_sectors = 64 * 2048;
                        else if (manual_size_idx == 2) target_part_sectors = 128 * 2048;
                        else target_part_sectors = (total_sec > 2048) ? (total_sec - 2048) : 0;
                    }
                    if (target_part_sectors > total_sec - 2048) target_part_sectors = total_sec - 2048;
                    ide_write_mbr_partition(target_drive, 2048, target_part_sectors, 0x0C);
                } else if (install_progress == 25) {
                    install_progress = 50;
                    install_status = "Installing GRUB bootloader to MBR...";
                    ide_install_bootloader(0, target_drive, 2048, target_part_sectors);
                } else if (install_progress == 50) {
                    install_progress = 75;
                    install_status = "Copying system files to FAT32 partition...";
                    ide_install_system(0, target_drive, 2048, target_part_sectors);
                } else if (install_progress == 75) {
                    install_progress = 100;
                    install_status = "Installation complete!";
                    current_step = SETUP_COMPLETE;
                }
            }
        }
    } else if (current_step == SETUP_COMPLETE) {
        gui_print("Installation Completed Successfully!", mx, cy + 14, 0x008000);
        gui_hline(mx, cy + 32, mw, 0x808080);
        gui_hline(mx, cy + 33, mw, 0xFFFFFF);

        gui_print("Congratulations! BrickOS 2.0 has", mx, cy + 50, 0x000000);
        gui_print("been successfully installed on", mx, cy + 66, 0x000000);
        gui_print("your selected hard disk!", mx, cy + 82, 0x000000);
        gui_print("Before rebooting please", mx, cy + 104, 0x000000);
        gui_print("remove the installation medium.", mx, cy + 124, 0x444444);
    }

    /* Bottom action buttons */
    int by = cy + ch - 32;
    if (current_step == SETUP_WELCOME) {
        gui_btn(cx + cw - 90, by, 76, 22, "Next >", 0);
        gui_btn(cx + cw - 176, by, 76, 22, "Cancel", 0);
    } else if (current_step == SETUP_PARTITION) {
        gui_btn(cx + cw - 90, by, 76, 22, "Install >", 0);
        gui_btn(cx + cw - 176, by, 76, 22, "< Back", 0);
    } else if (current_step == SETUP_COMPLETE) {
        gui_btn(cx + cw - 150, by, 136, 22, "Restart Computer", 0);
    }
}

void setup_click(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int side_w = 116;
    int mx_area = cx + side_w + 14;
    int by = cy + ch - 32;

    if (current_step == SETUP_WELCOME) {
        int hdd_slots[IDE_MAX_DRIVES];
        int hdd_count = 0;
        for (int i = 0; i < IDE_MAX_DRIVES; i++) {
            struct IdeDrive* d = ide_get_drive(i);
            if (d && d->present && !d->is_cdrom) {
                hdd_slots[hdd_count++] = i;
            }
        }
        for (int k = 0; k < hdd_count && k < 3; k++) {
            int dy = cy + 114 + k * 26;
            if (mx >= mx_area && mx < cx + cw - 20 && my >= dy && my < dy + 20) {
                target_drive = hdd_slots[k];
            }
        }
        if (mx >= cx + cw - 90 && mx < cx + cw - 14 && my >= by && my < by + 22) {
            open_setup_warn_dialog();
        } else if (mx >= cx + cw - 176 && mx < cx + cw - 100 && my >= by && my < by + 22) {
            close_setup_warn_dialog();
            int idx = win_find(APP_SETUP);
            if (idx >= 0) {
                for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
                nwins--;
            }
        }
    } else if (current_step == SETUP_PARTITION) {
        int r1_y = cy + 66;
        int r2_y = cy + 104;
        if (mx >= mx_area && mx < cx + cw - 20 && my >= r1_y && my < r1_y + 30) {
            part_mode = 0;
        } else if (mx >= mx_area && mx < cx + cw - 20 && my >= r2_y && my < r2_y + 20) {
            part_mode = 1;
        }
        if (part_mode == 1) {
            for (int k = 0; k < 4; k++) {
                int bx = mx_area + 40 + k * 68, bby = r2_y + 22;
                if (mx >= bx && mx < bx + 62 && my >= bby && my < bby + 20) {
                    manual_size_idx = k;
                }
            }
        }
        if (mx >= cx + cw - 90 && mx < cx + cw - 14 && my >= by && my < by + 22) {
            current_step = SETUP_INSTALLING;
            install_progress = 0;
            install_start_tick = ticks;
            install_status = "Starting installation...";
        } else if (mx >= cx + cw - 176 && mx < cx + cw - 100 && my >= by && my < by + 22) {
            current_step = SETUP_WELCOME;
        }
    } else if (current_step == SETUP_COMPLETE) {
        if (mx >= cx + cw - 150 && mx < cx + cw - 14 && my >= by && my < by + 22) {
            outb(0x64, 0xFE); /* Reboot */
        }
    }
}

int setup_is_hover_link(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);
    int by = cy + ch - 32;

    if (my >= by && my < by + 22) {
        if (mx >= cx + cw - 180 && mx < cx + cw - 14) return 1;
    }
    return 0;
}

void setup_key(char c) {
    serial_print("[Setup] Key received: ");
    if (c == '\n' || c == '\r') serial_print("<ENTER>");
    else serial_putc(c);
    serial_print(" (current_step=");
    serial_print_dec(current_step);
    serial_print(")\n");

    if (c == '\r' || c == '\n') {
        if (current_step == SETUP_WELCOME) {
            open_setup_warn_dialog();
        } else if (current_step == SETUP_PARTITION) {
            current_step = SETUP_INSTALLING;
            install_progress = 0;
            install_start_tick = ticks;
            install_status = "Starting installation...";
        } else if (current_step == SETUP_COMPLETE) {
            outb(0x64, 0xFE); /* Reboot */
        }
    } else if (c == ' ' || c == '\t') {
        if (current_step == SETUP_WELCOME) {
            target_drive = 1 - target_drive;
        } else if (current_step == SETUP_PARTITION) {
            part_mode = 1 - part_mode;
        }
    } else if (c == '0' || c == '1') {
        if (current_step == SETUP_WELCOME) {
            target_drive = (c == '0') ? 0 : 1;
        } else if (current_step == SETUP_PARTITION) {
            if (c == '1') part_mode = 0;
            else if (c == '2') part_mode = 1;
        }
    } else if (c == 'a' || c == 'A') {
        if (current_step == SETUP_PARTITION) part_mode = 0;
    } else if (c == 'm' || c == 'M' || c == '2') {
        if (current_step == SETUP_PARTITION) part_mode = 1;
    } else if (c == 27) { /* Esc */
        if (current_step == SETUP_PARTITION) {
            current_step = SETUP_WELCOME;
        } else if (current_step == SETUP_WELCOME) {
            int idx = win_find(APP_SETUP);
            if (idx >= 0) {
                for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
                nwins--;
            }
        }
    }
}

void draw_setup_warn(struct Window* w) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    gui_rect(px, py, cw, ch, 0xC0C0C0);

    /* Yellow warning triangle icon with ! */
    int ix = px + 14, iy = py + 16;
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

    char warn_disk[64];
    my_strcpy(warn_disk, "Disk ");
    char num[4]; itoa(num, target_drive); my_strcat(warn_disk, num);
    my_strcat(warn_disk, " will be formatted!");
    gui_print(warn_disk, px + 50, py + 14, 0x880000);
    gui_print("All data on this disk will be", px + 50, py + 32, 0x000000);
    gui_print("erased. Continue?", px + 50, py + 48, 0x000000);

    int by = py + ch - 34;
    gui_btn(px + cw / 2 - 76, by, 68, 22, "Yes", 0);
    gui_btn(px + cw / 2 + 8, by, 68, 22, "No", 0);
}

void setup_warn_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int by = py + ch - 34;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw / 2 - 76 && mx < px + cw / 2 - 8) {
            close_setup_warn_dialog();
            current_step = SETUP_PARTITION;
            int si = win_find(APP_SETUP);
            if (si >= 0) win_raise(si);
        } else if (mx >= px + cw / 2 + 8 && mx < px + cw / 2 + 76) {
            close_setup_warn_dialog();
        }
    }
}

void setup_warn_key(char c) {
    if (c == '\r' || c == '\n' || c == 'y' || c == 'Y') {
        close_setup_warn_dialog();
        current_step = SETUP_PARTITION;
        int si = win_find(APP_SETUP);
        if (si >= 0) win_raise(si);
    } else if (c == 27 || c == 'n' || c == 'N') {
        close_setup_warn_dialog();
    }
}

int setup_warn_is_hover_link(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    int by = py + ch - 34;
    if (my >= by && my < by + 22) {
        if (mx >= px + cw / 2 - 76 && mx < px + cw / 2 - 8) return 1;
        if (mx >= px + cw / 2 + 8 && mx < px + cw / 2 + 76) return 1;
    }
    return 0;
}
