#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_TASKMGR_H
#define APP_TASKMGR_H

#include "../../kernel/core/kernel.h"

void draw_taskmgr(struct Window* w);
void taskmgr_init(void);
void taskmgr_click(struct Window* w, int mx, int my);
int  taskmgr_is_hover_link(struct Window* w, int mx, int my);
void taskmgr_key(char c);

#endif


#ifdef __cplusplus
}
#endif

