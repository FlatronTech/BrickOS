#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_EXPLORER_H
#define APP_EXPLORER_H

#include "../../kernel/core/kernel.h"

extern int expl_drive;
extern int expl_dir_clust;
extern int expl_renaming;

void draw_explorer(struct Window* w);
void explorer_click(struct Window* w, int mx, int my);
void explorer_key(char c, struct Window* w);
int  explorer_is_hover_link(struct Window* w, int mx, int my);
u8*  explorer_get_c_entry(int dir_clust, int target_idx);
void explorer_format_83_name(const u8* e, char* out);
void explorer_reset_root(void);
void explorer_enter_dir(int cl, const char* name);
void explorer_start_rename(int idx);
void explorer_start_rename_by_name(const char* name);
void explorer_commit_rename(void);
int  explorer_get_cd_entry_info(int f_idx, char* out_name, u32* out_size, char* out_type, int* out_is_dir);
void explorer_open_cd_entry(int f_idx);
void explorer_copy_cd_to_dir(int f_idx, int dir_clust);

#endif


#ifdef __cplusplus
}
#endif

