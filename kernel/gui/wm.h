#ifndef WM_H
#define WM_H

#include "../core/kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

void wm_init(void);
void run_gui(void);
void boot_anim(void);
void draw_cursor(int mx, int my);
void save_config_to_disk(void);

void clipboard_copy_file(const char* name, int is_cut);
int  clipboard_paste_file(void);
int  clipboard_has_file(void);
const char* clipboard_get_name(void);
int  clipboard_is_cut(void);
void file_delete(const char* name);

#ifdef __cplusplus
}
#endif

#endif /* WM_H */
