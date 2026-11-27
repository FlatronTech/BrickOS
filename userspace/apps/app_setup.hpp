#ifndef APP_SETUP_HPP
#define APP_SETUP_HPP

#ifdef __cplusplus
extern "C" {
#endif

#include "../../kernel/core/kernel.h"

void setup_init(void);
void draw_setup(struct Window* w);
void setup_click(struct Window* w, int mx, int my);
void setup_key(char c);
int  setup_is_hover_link(struct Window* w, int mx, int my);
void draw_setup_warn(struct Window* w);
void setup_warn_click(struct Window* w, int mx, int my);
void setup_warn_key(char c);
int  setup_warn_is_hover_link(struct Window* w, int mx, int my);

#ifdef __cplusplus
}
#endif

#endif /* APP_SETUP_HPP */
