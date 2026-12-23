#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/kernel.h"

void imgopen_init(void);
void draw_imgopen(struct Window* w);
void imgopen_click(struct Window* w, int mx, int my);
int  imgopen_is_hover_link(struct Window* w, int mx, int my);

#ifdef __cplusplus
}
#endif
