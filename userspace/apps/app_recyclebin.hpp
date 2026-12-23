#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/kernel.h"

void recyclebin_init(void);
void draw_recyclebin(struct Window* w);
void recyclebin_click(struct Window* w, int mx, int my);
int  recyclebin_is_hover_link(struct Window* w, int mx, int my);

/* Soft-delete API used by Desktop & Explorer */
int  recycle_move_to_bin(int src_dir_clust, const char* name);
int  recycle_count(void);

#ifdef __cplusplus
}
#endif
