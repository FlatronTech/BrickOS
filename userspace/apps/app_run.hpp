#ifndef APP_RUN_HPP
#define APP_RUN_HPP

#ifdef __cplusplus
extern "C" {
#endif

#include "../../kernel/core/kernel.h"

void run_init(void);
void draw_run(struct Window* w);
void run_click(struct Window* w, int mx, int my);
void run_key(char c);
int  run_is_hover_link(struct Window* w, int mx, int my);

#ifdef __cplusplus
}
#endif

#endif /* APP_RUN_HPP */
