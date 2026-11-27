#ifdef __cplusplus
extern "C" {
#endif
#include "../../kernel/core/string.h"
#ifndef APP_BMPVIEW_H
#define APP_BMPVIEW_H

#include "../../kernel/core/kernel.h"

void open_bmp_viewer(const char* filename);
void open_bmp_viewer_at(const char* filename, int dir_clust);
void draw_bmpview(struct Window* w);

#endif


#ifdef __cplusplus
}
#endif

