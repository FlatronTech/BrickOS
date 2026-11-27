#include "../../kernel/core/string.h"
#ifndef APPS_HPP
#define APPS_HPP

#ifdef __cplusplus
extern "C" {
#endif

#include "../../kernel/core/kernel.h"

/* C++ Userspace Applications Declarations */
void draw_welcome(struct Window* w);
void draw_sysinfo(struct Window* w);
void draw_paint(struct Window* w, int mx, int my, int btn);
void draw_notepad(struct Window* w);
void draw_terminal(struct Window* w);
void draw_ctrlpanel(struct Window* w);
void draw_calc(struct Window* w);
void draw_explorer(struct Window* w);
void draw_taskmgr(struct Window* w);
void draw_bmpview(struct Window* w);
void draw_saveas(struct Window* w);
void draw_fileprops(struct Window* w);
void draw_brickver(struct Window* w);
void draw_run(struct Window* w);
void draw_setup(struct Window* w);

/* Interaction entry points */
void paint_init(void);
void paint_click(struct Window* w, int mx, int my);
void paint_mouse_move(struct Window* w, int mx, int my, int btn);
int  paint_is_hover_link(struct Window* w, int mx, int my);
void save_paint_bmp(void);
extern int paint_dirty;
extern char paint_filename[48];

void note_init(void);
void note_load_file(const char* filename);
void note_save(void);
void notepad_click(struct Window* w, int mx, int my);
void notepad_key(char c, struct Window* w);
void notepad_mouse_move(struct Window* w, int mx, int my, int btn);
int  notepad_is_hover_link(struct Window* w, int mx, int my);
extern int note_active;
extern int note_dirty;
extern char current_note_file[48];

void calc_init(void);
void calc_click(struct Window* w, int mx, int my);
void calc_key(char c);
int  calc_is_hover_link(struct Window* w, int mx, int my);
extern int calc_active;

void term_init(void);
void terminal_key(char c);
extern int term_active;

void ctrlpanel_init(void);
void ctrlpanel_click(struct Window* w, int mx, int my);
int  ctrlpanel_is_hover_link(struct Window* w, int mx, int my);
extern int ctrlpanel_tab;
extern int pending_res;

void explorer_click(struct Window* w, int mx, int my);
void explorer_key(char c, struct Window* w);
int  explorer_is_hover_link(struct Window* w, int mx, int my);

int  fileprops_click(struct Window* w, int mx, int my);
int  fileprops_is_hover_link(struct Window* w, int mx, int my);

void saveas_click(struct Window* w, int mx, int my);
void saveas_key(char c);
int  saveas_is_hover_link(struct Window* w, int mx, int my);

void brickver_click(struct Window* w, int mx, int my);
int  brickver_is_hover_link(struct Window* w, int mx, int my);

void run_init(void);
void run_click(struct Window* w, int mx, int my);
void run_key(char c);
int  run_is_hover_link(struct Window* w, int mx, int my);

void setup_init(void);
void setup_click(struct Window* w, int mx, int my);
int  setup_is_hover_link(struct Window* w, int mx, int my);

void taskmgr_init(void);
void taskmgr_click(struct Window* w, int mx, int my);
int  taskmgr_is_hover_link(struct Window* w, int mx, int my);
void taskmgr_key(char c);

void user_ensure_dirs(int* out_desk, int* out_docs, int* out_pics);
void desktop_add_file_icon(const char* name, int dir_clust);

#ifdef __cplusplus
}
#endif

#endif /* APPS_HPP */

