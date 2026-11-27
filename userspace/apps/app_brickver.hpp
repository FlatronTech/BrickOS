#ifndef APP_BRICKVER_HPP
#define APP_BRICKVER_HPP

#ifdef __cplusplus
extern "C" {
#endif

#include "../../kernel/core/kernel.h"

void draw_brickver(struct Window* w);
void brickver_click(struct Window* w, int mx, int my);
int  brickver_is_hover_link(struct Window* w, int mx, int my);

#ifdef __cplusplus
}
#endif

#endif /* APP_BRICKVER_HPP */
