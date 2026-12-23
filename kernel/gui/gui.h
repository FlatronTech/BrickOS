#ifndef GUI_H
#define GUI_H

#include "../core/kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

void gui_set_active_font(struct LoadedFont* f);
void gui_set_clip(int x, int y, int w, int h);
void gui_reset_clip(void);
void gui_pixel(int x, int y, u32 c);
void gui_rect(int x, int y, int w, int h, u32 c);
void gui_hline(int x, int y, int w, u32 c);
void gui_vline(int x, int y, int h, u32 c);
int  gui_char(char ch, int px, int py, u32 fg, u32 bg);
void gui_char_big(char ch, int px, int py, u32 fg, int sc);
void gui_str_big(const char* s, int px, int py, u32 fg, int sc);
int  gui_str_width(const char* s);
void gui_print(const char* s, int px, int py, u32 fg);
void gui_print_bg(const char* s, int px, int py, u32 fg, u32 bg);
void gui_print_clipped(const char* s, int px, int py, u32 fg, int max_x);
void gui_btn(int x, int y, int w, int h, const char* label, int pressed);
void gui_flip(void);
/* Text-input helpers (variable-width / emoji aware) */
int  gui_input_draw(const char* text, int bx, int by, int max_px, u32 fg, u32 bg, int cursor_at);
int  gui_input_px_offset(const char* text, int idx);
void gui_draw_emoji16(int idx, int px, int py, u32 bg);
void gui_draw_emoji24(int idx, int px, int py);
const char* gui_emoji_name(int idx);
int  gui_emoji_count(void);

#ifdef __cplusplus
}
#endif

#endif /* GUI_H */
