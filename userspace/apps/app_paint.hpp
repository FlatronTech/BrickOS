#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_PAINT_H
#define APP_PAINT_H

#include "../../kernel/core/kernel.h"

#define MAX_CANVAS_W 800
#define MAX_CANVAS_H 600
/* Umieszczamy canvas i scratch bezpiecznie powyzej backbuf (safe_mem_base + 8 MB / 10 MB) */
#define PAINT_CANVAS ((u32*)(safe_mem_base + 0x800000u))
#define PAINT_SCRATCH ((u8*)(safe_mem_base + 0xA00000u))

extern int paint_dirty;
extern int paint_dir_clust;
extern char paint_filename[48];

void paint_init(void);
void paint_clear(void);
void save_paint_bmp(void);
void draw_paint(struct Window* w, int mx, int my, int btn);
void paint_click(struct Window* w, int mx, int my);
void paint_mouse_move(struct Window* w, int mx, int my, int btn);
int  paint_is_hover_link(struct Window* w, int mx, int my);

#endif


#ifdef __cplusplus
}
#endif

