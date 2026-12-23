#include "app_run.hpp"
#include "../../kernel/core/string.h"
#include "../../kernel/gui/gui.h"
#include "app_terminal.hpp"

static char run_text[64] = "";
static int  run_text_len = 0;

void run_init(void) {
    run_text[0] = 0;
    run_text_len = 0;
}

static void close_run_win(void) {
    int idx = win_find(APP_RUN);
    if (idx >= 0) {
        for (int j = idx; j < nwins - 1; j++) wins[j] = wins[j + 1];
        nwins--;
    }
}

static void execute_run_cmd(void) {
    char cmd[64];
    int si = 0;
    while (run_text[si] == ' ') si++;
    int di = 0;
    while (run_text[si] && di < 63) {
        char ch = run_text[si++];
        if (ch >= 'A' && ch <= 'Z') ch += 32; /* Lowercase */
        cmd[di++] = ch;
    }
    cmd[di] = 0;
    while (di > 0 && cmd[di - 1] == ' ') cmd[--di] = 0;

    if (!cmd[0]) return;

    close_run_win();

    if (!my_strcmp(cmd, "calc") || !my_strcmp(cmd, "calculator")) {
        open_app(APP_CALC);
    } else if (!my_strcmp(cmd, "notepad") || !my_strcmp(cmd, "note")) {
        open_app(APP_NOTEPAD);
    } else if (!my_strcmp(cmd, "paint") || !my_strcmp(cmd, "draw")) {
        open_app(APP_PAINT);
    } else if (!my_strcmp(cmd, "terminal") || !my_strcmp(cmd, "term") || !my_strcmp(cmd, "cmd")) {
        open_app(APP_TERMINAL);
    } else if (!my_strcmp(cmd, "explorer") || !my_strcmp(cmd, "computer")) {
        open_app(APP_EXPLORER);
    } else if (!my_strcmp(cmd, "brickver") || !my_strcmp(cmd, "winver") || !my_strcmp(cmd, "ver")) {
        open_app(APP_BRICKVER);
    } else if (!my_strcmp(cmd, "setup") || !my_strcmp(cmd, "install")) {
        open_app(APP_SETUP);
    } else if (!my_strcmp(cmd, "sysinfo")) {
        open_app(APP_SYSINFO);
    } else if (!my_strcmp(cmd, "taskmgr") || !my_strcmp(cmd, "tasks")) {
        open_app(APP_TASKMGR);
    } else if (!my_strcmp(cmd, "ctrlpanel") || !my_strcmp(cmd, "control")) {
        open_app(APP_CTRLPANEL);
    } else if (!my_strcmp(cmd, "doom")) {
        open_app(APP_DOOM);
    } else if (!my_strcmp(cmd, "mediaplayer") || !my_strcmp(cmd, "media")) {
        open_app(APP_MEDIAPLAYER);
    } else if (!my_strcmp(cmd, "triplefault")) {
        cpu_triple_fault();
    } else if (!my_strcmp(cmd, "fastfetch") || !my_strcmp(cmd, "fetch")) {
        open_app(APP_TERMINAL);
        term_exec("fastfetch");
    } else if (!my_strcmp(cmd, "reboot") || !my_strcmp(cmd, "restart")) {
        outb(0x64, 0xFE);
    } else if (!my_strcmp(cmd, "shutdown") || !my_strcmp(cmd, "poweroff")) {
        system_shutdown();
    } else {
        open_app(APP_TERMINAL);
        term_exec(cmd);
    }
}

void draw_run(struct Window* w) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    gui_rect(cx, cy, cw, ch, 0xC0C0C0);

    /* Run program icon */
    int ix = cx + 16, iy = cy + 16;
    gui_rect(ix, iy, 24, 20, 0x000080);
    gui_rect(ix + 2, iy + 2, 20, 16, 0xFFFFFF);
    gui_rect(ix + 4, iy + 4, 16, 4, 0x0078D7);
    gui_rect(ix + 4, iy + 10, 8, 2, 0x808080);
    gui_rect(ix + 4, iy + 14, 12, 2, 0x808080);

    /* Descriptive text */
    gui_print("Type the name of a program, folder, or document,", cx + 52, cy + 12, 0x000000);
    gui_print("and BrickOS will open it for you.", cx + 52, cy + 28, 0x000000);

    /* Input label */
    gui_print("Open:", cx + 16, cy + 62, 0x000000);

    /* Text input box */
    int bx = cx + 58, by = cy + 58, bw = cw - 74, bh = 22;
    gui_rect(bx, by, bw, bh, 0xFFFFFF);
    gui_hline(bx, by, bw, 0x808080); gui_vline(bx, by, bh, 0x808080);
    gui_hline(bx + 1, by + 1, bw - 2, 0x000000); gui_vline(bx + 1, by + 1, bh - 2, 0x000000);
    gui_hline(bx, by + bh - 1, bw, 0xFFFFFF); gui_vline(bx + bw - 1, by, bh, 0xFFFFFF);

    /* Render text with max clipping */
    int cur_x = gui_input_draw(run_text, bx + 6, by + 4, bw - 12, 0x000000, 0xFFFFFF, run_text_len);

    /* Blinking text cursor */
    if ((ticks / 35) & 1) {
        gui_vline(cur_x, by + 3, bh - 6, 0x000000);
    }

    /* Buttons: OK and Cancel */
    int btn_w = 75, btn_h = 24;
    int b1_x = cx + cw - 170, b1_y = cy + ch - 34;
    int b2_x = cx + cw - 85,  b2_y = cy + ch - 34;

    gui_btn(b1_x, b1_y, btn_w, btn_h, "OK", 0);
    gui_btn(b2_x, b2_y, btn_w, btn_h, "Cancel", 0);
}

void run_key(char c) {
    if (c == '\n') {
        execute_run_cmd();
        return;
    }

    if (c == 27) { /* ESC */
        close_run_win();
        return;
    }

    if (c == '\b') {
        if (run_text_len > 0) {
            run_text_len--;
            run_text[run_text_len] = 0;
        }
        return;
    }

    if (is_brick_printable((u8)c) && run_text_len < 55) {
        run_text[run_text_len++] = c;
        run_text[run_text_len] = 0;
    }
}

void run_click(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    int btn_w = 75, btn_h = 24;
    int b1_x = cx + cw - 170, b1_y = cy + ch - 34;
    int b2_x = cx + cw - 85,  b2_y = cy + ch - 34;

    if (mx >= b1_x && mx < b1_x + btn_w && my >= b1_y && my < b1_y + btn_h) {
        execute_run_cmd();
    } else if (mx >= b2_x && mx < b2_x + btn_w && my >= b2_y && my < b2_y + btn_h) {
        close_run_win();
    }
}

int run_is_hover_link(struct Window* w, int mx, int my) {
    int cx = win_client_x(w), cy = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    int btn_w = 75, btn_h = 24;
    int b1_x = cx + cw - 170, b1_y = cy + ch - 34;
    int b2_x = cx + cw - 85,  b2_y = cy + ch - 34;

    if (mx >= b1_x && mx < b1_x + btn_w && my >= b1_y && my < b1_y + btn_h) return 1;
    if (mx >= b2_x && mx < b2_x + btn_w && my >= b2_y && my < b2_y + btn_h) return 1;
    return 0;
}
