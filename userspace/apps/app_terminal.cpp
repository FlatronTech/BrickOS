#include "../../kernel/core/string.h"
#include "../../kernel/gui/gui.h"
#include "app_terminal.hpp"
#include "../../kernel/drivers/drv_display.h"
#include "../../kernel/drivers/drv_ide.h"

int term_active = 0;

static char term_screen[TERM_LINES][TERM_COLS + 1];
static int  term_cx_p = 0, term_cy_p = 0;
static char term_cmd[64];
static int  term_cmdlen = 0;

void term_init(void) {
    term_clear_screen();
    term_active = 0;
    term_cmdlen = 0;
    term_cmd[0] = 0;
    term_print("BrickOS Terminal v3.0\nType 'help' for commands\n");
}

void term_clear_screen(void) {
    for (int i = 0; i < TERM_LINES; i++) {
        for (int j = 0; j <= TERM_COLS; j++) {
            term_screen[i][j] = 0;
        }
    }
    term_cx_p = 0;
    term_cy_p = 0;
}

void term_scroll_up(void) {
    for (int i = 0; i < TERM_LINES - 1; i++) {
        my_memcpy(term_screen[i], term_screen[i + 1], TERM_COLS + 1);
    }
    for (int j = 0; j <= TERM_COLS; j++) {
        term_screen[TERM_LINES - 1][j] = 0;
    }
    term_cy_p = TERM_LINES - 1;
    term_cx_p = 0;
}

void term_putchar(char c) {
    if (term_cy_p >= TERM_LINES) {
        term_scroll_up();
    }
    if (term_cy_p < 0) term_cy_p = 0;

    if (c == '\n') {
        term_screen[term_cy_p][term_cx_p] = 0;
        term_cx_p = 0;
        term_cy_p++;
        if (term_cy_p >= TERM_LINES) {
            term_scroll_up();
        }
        return;
    }

    if (c == '\b') {
        if (term_cx_p > 0) {
            term_cx_p--;
            term_screen[term_cy_p][term_cx_p] = 0;
        }
        return;
    }

    if (term_cx_p >= TERM_COLS) {
        term_screen[term_cy_p][TERM_COLS] = 0;
        term_cx_p = 0;
        term_cy_p++;
        if (term_cy_p >= TERM_LINES) {
            term_scroll_up();
        }
    }

    term_screen[term_cy_p][term_cx_p++] = c;
    term_screen[term_cy_p][term_cx_p] = 0;
}

void term_print(const char* s) {
    if (!s) return;
    while (*s) {
        term_putchar(*s++);
    }
}

void term_dec(u32 v) {
    char b[16];
    itoa(b, v);
    term_print(b);
}

static void term_cmd_cat(const char* filename) {
    while (*filename == ' ') filename++;
    if (!*filename) {
        term_print("Usage: cat <filename>\n");
        return;
    }
    static u8 cat_buf[512];
    int n = fat_read_file(filename, cat_buf, sizeof(cat_buf) - 1);
    if (n < 0) {
        term_print("File not found: ");
        term_print(filename);
        term_putchar('\n');
        return;
    }
    cat_buf[n] = 0;
    for (int i = 0; i < n; i++) {
        char ch = (char)cat_buf[i];
        if (ch == '\r') continue;
        term_putchar(ch);
    }
    if (n > 0 && cat_buf[n - 1] != '\n') {
        term_putchar('\n');
    }
}

static void term_cmd_fastfetch(void) {
    term_print("  [##][##]  ");
    term_print(user_name[0] ? user_name : "User");
    term_putchar('@');
    term_print(computer_name[0] ? computer_name : "BRICK-PC");
    term_putchar('\n');

    term_print("  [##][##]  -------------------------\n");

    term_print("  [##][##]  OS: BrickOS 3.0\n");
    term_print("  [##][##]  Kernel: Brick3.0\n");

    term_print("            Uptime: ");
    u32 sec = ticks / 100;
    u32 mins = sec / 60;
    sec %= 60;
    term_dec(mins);
    term_print("m ");
    term_dec(sec);
    term_print("s\n");

    term_print("            Shell: BrickShell\n");

    int disp_w = fw ? fw : drv_display_get_width();
    int disp_h = fh ? fh : drv_display_get_height();
    int disp_b = fbpp ? fbpp : drv_display_get_bpp();
    if (disp_w <= 0) disp_w = 800;
    if (disp_h <= 0) disp_h = 600;
    if (disp_b <= 0) disp_b = 32;

    term_print("            Resolution: ");
    term_dec(disp_w);
    term_putchar('x');
    term_dec(disp_h);
    term_print(" ");
    term_dec(disp_b);
    term_print("bpp\n");

    term_print("            WM: BrickWM (Framebuffer)\n");

    char brand[48];
    get_cpu_brand(brand, 46);
    term_print("            CPU: ");
    const char* bstr = brand[0] ? brand : "x86 Compatible";
    int blen = my_strlen(bstr);
    int bmax = TERM_COLS - 17;
    for (int bi = 0; bi < blen && bi < bmax; bi++) term_putchar(bstr[bi]);
    term_putchar('\n');

    term_print("            Memory: ");
    term_dec(total_ram_mb);
    term_print(" MB RAM\n");

    int dcnt = ide_get_drive_count();
    term_print("            Disks: ");
    if (dcnt == 0) {
        term_print("No IDE drives detected\n");
    } else {
        int printed = 0;
        for (int i = 0; i < IDE_MAX_DRIVES; i++) {
            struct IdeDrive* drv = ide_get_drive(i);
            if (!drv || !drv->present) continue;
            if (printed > 0) term_print("                   ");
            const char* mstr = drv->model[0] ? drv->model : (drv->is_cdrom ? "ATAPI CD-ROM" : "IDE Disk");
            char dbuf[80];
            my_strcpy(dbuf, mstr);
            if (drv->is_cdrom) {
                my_strcat(dbuf, " [CD-ROM]");
            } else {
                char sb[16]; itoa(sb, drv->size_mb);
                my_strcat(dbuf, " (");
                my_strcat(dbuf, sb);
                my_strcat(dbuf, " MB)");
            }
            int dmax = TERM_COLS - 19;
            for (int di = 0; dbuf[di] && di < dmax; di++) term_putchar(dbuf[di]);
            term_putchar('\n');
            printed++;
        }
        if (printed == 0) {
            term_dec(dcnt);
            term_print(" drive(s)\n");
        }
    }
}

void term_exec(const char* cmd) {
    while (*cmd == ' ') cmd++;
    if (!cmd[0]) return;

    if (!my_strcmp(cmd, "help")) {
        term_print("Available commands:\n");
        term_print("  help      - show this list\n");
        term_print("  fastfetch - display system info and logo\n");
        term_print("  brickver  - about BrickOS dialog\n");
        term_print("  setup     - launch installer / disk setup\n");
        term_print("  ls        - list directory files\n");
        term_print("  cat <f>   - view text file contents\n");
        term_print("  echo <t>  - print text\n");
        term_print("  time      - system uptime and clock\n");
        term_print("  meminfo   - memory regions\n");
        term_print("  sysinfo   - CPU and system info\n");
        term_print("  clear     - clear screen\n");
        term_print("  reboot    - restart system\n");
        term_print("  shutdown  - power off system\n");
        term_print("  vesainfo  - VESA framebuffer info\n");
        term_print("  doom      - launch original DOOM\n");
        term_print("  triplefault - trigger CPU triple fault\n");
        return;
    }

    if (!my_strcmp(cmd, "fastfetch") || !my_strcmp(cmd, "fetch")) {
        term_cmd_fastfetch();
        return;
    }

    if (!my_strcmp(cmd, "doom")) {
        open_app(APP_DOOM);
        return;
    }

    if (!my_strcmp(cmd, "triplefault")) {
        cpu_triple_fault();
        return;
    }

    if (!my_strcmp(cmd, "brickver") || !my_strcmp(cmd, "winver")) {
        open_app(APP_BRICKVER);
        term_print("Opened BrickVer.\n");
        return;
    }

    if (!my_strcmp(cmd, "setup") || !my_strcmp(cmd, "install")) {
        open_app(APP_SETUP);
        term_print("Opened BrickOS Setup.\n");
        return;
    }

    if (!my_strcmp(cmd, "clear")) {
        term_clear_screen();
        return;
    }

    if (!my_strcmp(cmd, "echo")) {
        term_print("\n");
        return;
    }
    if (cmd[0] == 'e' && cmd[1] == 'c' && cmd[2] == 'h' && cmd[3] == 'o' && cmd[4] == ' ') {
        const char* arg = cmd + 5;
        while (*arg == ' ') arg++;
        term_print(arg);
        term_print("\n");
        return;
    }

    if (!my_strcmp(cmd, "ls")) {
        u8* root = ramdisk + root_sect * 512;
        int count = 0;
        for (int i = 0; i < root_cnt; i++) {
            u8* e = root + i * 32;
            if (e[0] == 0) break;
            if (e[0] == 0xE5 || e[11] == 0x0F) continue;

            for (int j = 0; j < 8; j++) {
                if (e[j] != ' ') term_putchar(e[j]);
            }
            term_putchar('.');
            for (int j = 8; j < 11; j++) {
                if (e[j] != ' ') term_putchar(e[j]);
            }
            term_print("  ");

            u32 sz = e[28] | (e[29] << 8) | (e[30] << 16) | (e[31] << 24);
            char szb[16];
            format_size(szb, sz);
            term_print(szb);
            term_putchar('\n');
            count++;
        }
        term_dec(count);
        term_print(" file(s)\n");
        return;
    }

    if (cmd[0] == 'c' && cmd[1] == 'a' && cmd[2] == 't' && (cmd[3] == ' ' || cmd[3] == 0)) {
        term_cmd_cat(cmd + 3);
        return;
    }

    if (!my_strcmp(cmd, "time")) {
        term_print("Uptime: ");
        term_dec(ticks / 100);
        term_print("s | Clock: ");
        char rtc[10];
        get_rtc_time(rtc);
        term_print(rtc);
        term_putchar('\n');
        return;
    }

    if (!my_strcmp(cmd, "meminfo")) {
        term_print("Physical Memory Architecture:\n");
        term_print("  Total RAM:    "); term_dec(total_ram_mb); term_print(" MB ("); term_dec(total_ram_kb); term_print(" KB)\n");
        term_print("  Base Low:     640 KB (IVT/BIOS/BDA)\n");
        term_print("  Kernel Image: 1024 KB @ 0x100000\n");
        term_print("  Backbuffer:   "); term_dec((u32)((fw * fh * 4) / 1024)); term_print(" KB @ 0x300000\n");
        term_print("  Ramdisk:      1440 KB @ 0x800000\n");
        u32 used_mb = 8 + ((fw * fh * 4) / (1024 * 1024)) + nwins * 2;
        term_print("  RAM In Use:   ~"); term_dec(used_mb); term_print(" MB / Free: ~"); term_dec(total_ram_mb > used_mb ? total_ram_mb - used_mb : 0); term_print(" MB\n");
        return;
    }

    if (!my_strcmp(cmd, "sysinfo")) {
        char brand[50];
        get_cpu_brand(brand, 50);
        term_print("CPU: ");
        term_print(brand);
        term_print("\nOS: BrickOS 32-bit Protected Mode\n");
        return;
    }

    if (!my_strcmp(cmd, "vesainfo")) {
        const char* hx = "0123456789ABCDEF";
        u8  vesa_ok  = *(u8* )0x70F;
        u16 vesa_w   = fw ? (u16)fw : *(u16*)0x708;
        u16 vesa_h   = fh ? (u16)fh : *(u16*)0x70A;
        u16 vesa_pit = fpitch ? (u16)fpitch : *(u16*)0x70C;
        u8  vesa_bpp = fbpp ? (u8)fbpp : *(u8* )0x70E;
        u32 vesa_fb  = bi_fb ? bi_fb : *(u32*)0x704;
        u16 vesa_mode= *(u16*)0x702;

        term_print("VESA Framebuffer Info:\n");
        term_print("  Driver     : "); term_print(drv_display_get_hw_name()); term_putchar('\n');
        term_print("  Active     : "); term_dec(vesa_ok); term_putchar('\n');
        term_print("  Mode       : 0x");
        term_putchar(hx[(vesa_mode >> 12) & 0xF]);
        term_putchar(hx[(vesa_mode >>  8) & 0xF]);
        term_putchar(hx[(vesa_mode >>  4) & 0xF]);
        term_putchar(hx[ vesa_mode        & 0xF]);
        term_putchar('\n');
        term_print("  Resolution : "); term_dec(vesa_w); term_print(" x "); term_dec(vesa_h); term_putchar('\n');
        term_print("  Depth      : "); term_dec(vesa_bpp); term_print(" bpp\n");
        term_print("  Pitch      : "); term_dec(vesa_pit); term_print(" bytes\n");
        term_print("  FB base    : 0x");
        for (int q = 28; q >= 0; q -= 4) term_putchar(hx[(vesa_fb >> q) & 0xF]);
        term_putchar('\n');
        return;
    }

    if (!my_strcmp(cmd, "reboot")) {
        outb(0x64, 0xFE);
        return;
    }

    if (!my_strcmp(cmd, "shutdown") || !my_strcmp(cmd, "poweroff")) {
        system_shutdown();
        return;
    }

    term_print("Unknown command: ");
    term_print(cmd);
    term_print("\nType 'help' for commands\n");
}

void draw_terminal(struct Window* w) {
    int px = win_client_x(w), py0 = win_client_y(w), cw = win_client_w(w), ch = win_client_h(w);
    gui_rect(px, py0, cw, ch, 0x0C0C0C);

    if (term_font_loaded && term_font) gui_set_active_font(term_font);
    int c_adv = (term_font_loaded && term_font) ? (term_font->def_width ? term_font->def_width : 10) : (font_loaded ? 9 : 8);
    int max_vis_lines = ch / 16;
    if (max_vis_lines > TERM_LINES) max_vis_lines = TERM_LINES;

    for (int line = 0; line < max_vis_lines; line++) {
        int ly = py0 + line * 16;
        int cx = px;
        for (int col = 0; term_screen[line][col] && col < TERM_COLS; col++) {
            int adv = gui_char(term_screen[line][col], cx, ly, 0xCCCCCC, 0x0C0C0C);
            cx += adv;
        }
    }

    /* Active input line prompt */
    if (term_cy_p < max_vis_lines) {
        int pl = py0 + term_cy_p * 16;
        gui_print_bg("$ ", px, pl, 0x00FF00, 0x0C0C0C);
        int pw = gui_str_width("$ ");

        int cur_x = gui_input_draw(term_cmd, px + pw, pl, cw - pw - 4, 0xFFFFFF, 0x0C0C0C, term_cmdlen);

        if (term_active && ((ticks / 40) & 1)) {
            gui_rect(cur_x, pl + 1, 8, 14, 0x00FF00);
        }
    }
    gui_set_active_font(0);
}

void terminal_key(char c) {
    if (!term_active) return;

    if (c == '\n') {
        term_cmd[term_cmdlen] = 0;
        /* Put the prompt and command into history */
        term_print("$ ");
        term_print(term_cmd);
        term_putchar('\n');

        char buf[64];
        my_strcpy(buf, term_cmd);
        term_cmdlen = 0;
        term_cmd[0] = 0;

        term_exec(buf);
    } else if (c == '\b') {
        if (term_cmdlen > 0) {
            term_cmdlen--;
            term_cmd[term_cmdlen] = 0;
        }
    } else if (c == 22) { /* Ctrl+V paste */
        extern char text_clipboard[4096];
        for (int i = 0; text_clipboard[i] && term_cmdlen < 60; i++) {
            char ch = text_clipboard[i];
            if (ch == '\n' || ch == '\r') break;
            if (is_brick_printable((u8)ch)) {
                term_cmd[term_cmdlen++] = ch;
                term_cmd[term_cmdlen] = 0;
            }
        }
    } else if (is_brick_printable((u8)c)) {
        if (term_cmdlen < 60) {
            term_cmd[term_cmdlen++] = c;
            term_cmd[term_cmdlen] = 0;
        }
    }
}

