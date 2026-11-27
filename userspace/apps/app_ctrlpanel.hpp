#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_CTRLPANEL_H
#define APP_CTRLPANEL_H

#include "../../kernel/core/kernel.h"

extern int ctrlpanel_tab;
extern u32 desktop_color;
extern int pending_res;

void ctrlpanel_init(void);
void draw_ctrlpanel(struct Window* w);
void ctrlpanel_click(struct Window* w, int mx, int my);
int  ctrlpanel_is_hover_link(struct Window* w, int mx, int my);
void draw_res_confirm(struct Window* w);
void res_confirm_click(struct Window* w, int mx, int my);
void res_confirm_key(char c);
int  res_confirm_is_hover_link(struct Window* w, int mx, int my);
void res_confirm_tick(void);

#endif


#ifdef __cplusplus
}
#endif

