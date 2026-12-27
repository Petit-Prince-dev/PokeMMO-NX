#include "tile_blit.h"
#include <stddef.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

_Static_assert(offsetof(TilePixmap, pixels) == 24 && sizeof(TilePixmap) == 32, "64-bit gdx2d pixmap layout");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "RGBA byte order");

// Match libGDX's integer rounding for translucent pixels. Skip transparent
// input, and skip divisions when the existing color cannot contribute.
static inline void overPixel(const unsigned char *src, unsigned char *dst) {
    unsigned sa = src[3];
    if (!sa) return;
    if (sa == 255 || !dst[3]) {
        memcpy(dst, src, 4);
        return;
    }
    unsigned weight = dst[3] - (dst[3] * sa) / 255u;
    unsigned alpha = sa + weight;
    for (unsigned c = 0; c < 3; c++) dst[c] = (unsigned char)((src[c] * sa + dst[c] * weight) / alpha);
    dst[3] = (unsigned char)alpha;
}

static inline void overRow(const unsigned char *src, unsigned char *dst, int n) {
#if defined(__aarch64__)
    // Four independent RGBA pixels. Handle a mix of opaque and transparent
    // texels with one selection. Fractional coverage uses the exact scalar rule.
    while (n >= 4) {
        uint32x4_t rgba = vreinterpretq_u32_u8(vld1q_u8(src));
        uint32x4_t alpha = vshrq_n_u32(rgba, 24);
        uint32x4_t solid = vceqq_u32(alpha, vdupq_n_u32(255));
        if (vmaxvq_u32(vbicq_u32(alpha, solid)) == 0) {
            uint32x4_t old = vreinterpretq_u32_u8(vld1q_u8(dst));
            vst1q_u8(dst, vreinterpretq_u8_u32(vbslq_u32(solid, rgba, old)));
        } else {
            for (int i = 0; i < 4; i++) overPixel(src + 4 * i, dst + 4 * i);
        }
        src += 16;
        dst += 16;
        n -= 4;
    }
#endif
    for (int i = 0; i < n; i++) overPixel(src + 4 * i, dst + 4 * i);
}

static int inside(int x, int y, int w, int h, const TilePixmap *p) {
    return p->pixels && p->width <= 16384 && p->height <= 16384 && x >= 0 && y >= 0 && (uint32_t)x <= p->width && (uint32_t)y <= p->height &&
           (uint32_t)w <= p->width - (uint32_t)x && (uint32_t)h <= p->height - (uint32_t)y;
}

TileResult tileBlit(const void *src, void *dst, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh) {
    if (sw != dw || sh != dh) return TILE_SCALED;
    if (!src || !dst || src == dst || sw <= 0 || sh <= 0) return TILE_BOUNDS;
    TilePixmap a, b;
    memcpy(&a, src, sizeof a);
    memcpy(&b, dst, sizeof b);
    if (a.format != TILE_RGBA || b.format != TILE_RGBA || b.blend > 1) return TILE_FORMAT;
    if (!inside(sx, sy, sw, sh, &a) || !inside(dx, dy, dw, dh, &b)) return TILE_BOUNDS;

    uintptr_t sa = (uintptr_t)a.pixels, da = (uintptr_t)b.pixels;
    size_t input = 4ull * a.width * a.height, output = 4ull * b.width * b.height;
    if (sa > UINTPTR_MAX - input || da > UINTPTR_MAX - output || (sa < da + output && da < sa + input)) return TILE_BOUNDS;
    size_t read_stride = 4u * a.width, write_stride = 4u * b.width;
    const unsigned char *s = a.pixels + sy * read_stride + 4 * sx;
    unsigned char *d = b.pixels + dy * write_stride + 4 * dx;
    if (!b.blend) {
        for (int y = 0; y < sh; y++) memcpy(d + y * write_stride, s + y * read_stride, 4u * sw);
        return TILE_COPY;
    }
    for (int y = 0; y < sh; y++) overRow(s + y * read_stride, d + y * write_stride, sw);
    return TILE_OVER;
}
