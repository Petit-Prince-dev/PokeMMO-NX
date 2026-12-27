#pragma once
#include <stdint.h>

// Only COPY and OVER modify the destination.
typedef enum { TILE_COPY = 1, TILE_OVER, TILE_SCALED, TILE_FORMAT, TILE_BOUNDS } TileResult;

TileResult tileBlit(const void *src, void *dst, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh);

// Public gdx2d_pixmap layout on AArch64. Used only after a check against
// private images created by the same libGDX library that resolved drawPixmap.
typedef struct {
    uint32_t width, height, format, blend, scale;
    unsigned char *pixels;
} TilePixmap;

#define TILE_RGBA 4u
