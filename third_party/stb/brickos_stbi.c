/* brickos_stbi.c — Unified PNG / JPG / BMP image decoder for BrickOS using stb_image.h */
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)

#include "stb_image.h"

/* Decode PNG, JPG, or BMP from memory into 0x00RRGGBB buffer.
 * Returns 1 on success, 0 on failure. */
int brick_decode_image(const unsigned char* data, int len, int* out_w, int* out_h,
                       unsigned int* out_argb, int max_pixels) {
    if (!data || len <= 0 || !out_w || !out_h || !out_argb || max_pixels <= 0) return 0;

    int w = 0, h = 0, comp = 0;
    unsigned char* rgba = stbi_load_from_memory(data, len, &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return 0;
    }

    int dw = w, dh = h;
    /* Downscale proportionally if image exceeds max_pixels */
    while (dw * dh > max_pixels && dw > 1 && dh > 1) {
        dw = (dw * 3) / 4;
        dh = (dh * 3) / 4;
    }

    for (int y = 0; y < dh; y++) {
        int sy = (y * h) / dh;
        const unsigned char* row = rgba + sy * w * 4;
        unsigned int* dst = out_argb + y * dw;
        for (int x = 0; x < dw; x++) {
            int sx = (x * w) / dw;
            unsigned char r = row[sx * 4 + 0];
            unsigned char g = row[sx * 4 + 1];
            unsigned char b = row[sx * 4 + 2];
            dst[x] = ((unsigned int)r << 16) | ((unsigned int)g << 8) | (unsigned int)b;
        }
    }

    *out_w = dw;
    *out_h = dh;
    stbi_image_free(rgba);
    return 1;
}
