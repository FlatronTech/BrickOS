#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_NOTEPAD_H
#define APP_NOTEPAD_H

#include "../../kernel/core/kernel.h"

#define NOTE_LINES 32768
#define NOTE_COLS  256

extern int note_active;
extern int note_dirty;
extern char current_note_file[48];
extern char text_clipboard[4096];

void note_init(void);
void note_clear(void);
void note_load_file(const char* filename);
void note_save(void);
void draw_notepad(struct Window* w);
void notepad_click(struct Window* w, int mx, int my);
void notepad_mouse_move(struct Window* w, int mx, int my, int btn);
void notepad_select_all(void);
void notepad_copy(void);
void notepad_cut(struct Window* w);
void notepad_paste(struct Window* w);
void notepad_key(char c, struct Window* w);
int  notepad_is_hover_link(struct Window* w, int mx, int my);

#endif


#ifdef __cplusplus
}
#endif

