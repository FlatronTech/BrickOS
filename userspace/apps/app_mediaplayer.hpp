#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/kernel.h"

void mediaplayer_init(void);
void mediaplayer_tick(void);
void draw_mediaplayer(struct Window* w, int mx, int my, int btn);
void mediaplayer_click(struct Window* w, int mx, int my);

#ifdef __cplusplus
}
#endif
