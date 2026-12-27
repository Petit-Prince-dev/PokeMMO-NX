#include "linux_pixmap.h"
#include "tile_blit.h"
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include <switch/arm/tls.h>

typedef void (*DrawFn)(void *, void *, int64_t, int64_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t);

// Published under the dynamic loader lock, then read-only until shutdown.
static struct {
    uintptr_t draw;
    void *(*create)(uint32_t, uint32_t, uint32_t);
    void (*release)(void *);
    void (*clear)(void *, uint32_t);
    void (*blend)(void *, uint32_t);
} api;
enum { UNAVAILABLE, READY, CHECKING, PASSED, DIFFERENT };
static atomic_uint probe;
static atomic_uintptr_t renderer;

// Check private pixmaps before accessing any application images. Both copy
// and source-over must agree with the installed library, including untouched
// pixels around a non-aligned rectangle. Keep this stack off the hot path.
static __attribute__((noinline)) bool checkTiles(DrawFn fn, void *env, void *cls) {
    if ((uintptr_t)fn != api.draw) return false;
    enum { W = 35, H = 12 };
    void *src = api.create(W, H, TILE_RGBA), *dst = api.create(W, H, TILE_RGBA);
    bool ok = false;
    if (src && dst && src != dst) {
        TilePixmap a, b;
        memcpy(&a, src, sizeof a);
        memcpy(&b, dst, sizeof b);
        if (a.width != W || b.width != W || a.height != H || b.height != H || a.format != TILE_RGBA || b.format != TILE_RGBA || a.blend != 1 || b.blend != 1 ||
            a.scale > 1 || b.scale > 1 || !a.pixels || !b.pixels || a.pixels == b.pixels)
            goto cleanup;
        api.clear(src, 0x12345678);
        api.clear(dst, 0x87654321);
        if (memcmp(a.pixels, "\x12\x34\x56\x78", 4) || memcmp(b.pixels, "\x87\x65\x43\x21", 4)) goto cleanup;
        unsigned char expected[W * H * 4];
        b.pixels = expected;
        for (unsigned mode = 0; mode < 2; mode++) {
            api.blend(dst, mode);
            TilePixmap actual;
            memcpy(&actual, dst, sizeof actual);
            if (actual.blend != mode) goto cleanup;
            b.blend = mode;
            for (unsigned i = 0; i < W * H; i++) {
                unsigned char *p = a.pixels + 4 * i, *q = actual.pixels + 4 * i;
                for (unsigned c = 0; c < 3; c++) {
                    p[c] = (unsigned char)(13 * i + 67 * c);
                    q[c] = (unsigned char)(227 - 19 * i + 73 * c);
                }
                p[3] = (unsigned char)(i < 3 * W ? (i % 2) * 255 : 29 * i);
                q[3] = (unsigned char)(i % 3 ? 255 : 43 * i);
            }
            memcpy(expected, actual.pixels, sizeof expected);
            fn(env, cls, (int64_t)(uintptr_t)src, (int64_t)(uintptr_t)dst, 2, 0, 31, 11, 1, 1, 31, 11);
            TileResult result = tileBlit(&a, &b, 2, 0, 31, 11, 1, 1, 31, 11);
            if (result != (mode ? TILE_OVER : TILE_COPY) || memcmp(expected, actual.pixels, sizeof expected)) goto cleanup;
        }
        ok = true;
    }
cleanup:
    if (dst && dst != src) api.release(dst);
    if (src) api.release(src);
    return ok;
}

static void drawPixmap(void *env, void *cls, int64_t src, int64_t dst, int32_t sx, int32_t sy, int32_t sw, int32_t sh, int32_t dx, int32_t dy, int32_t dw,
                       int32_t dh) {
    unsigned state = atomic_load_explicit(&probe, memory_order_acquire);
    DrawFn original = (DrawFn)api.draw;
    if (atomic_load_explicit(&renderer, memory_order_relaxed) == (uintptr_t)armGetTls()) {
        if (state == READY && atomic_compare_exchange_strong(&probe, &state, CHECKING)) {
            state = checkTiles(original, env, cls) ? PASSED : DIFFERENT;
            atomic_store(&probe, state);
        }
        if (state == PASSED) {
            TileResult result = tileBlit((const void *)(uintptr_t)src, (void *)(uintptr_t)dst, sx, sy, sw, sh, dx, dy, dw, dh);
            if (result == TILE_COPY || result == TILE_OVER) return;
        }
    }
    original(env, cls, src, dst, sx, sy, sw, sh, dx, dy, dw, dh);
}

uintptr_t linuxPixmapBind(uintptr_t draw, uintptr_t create, uintptr_t release, uintptr_t clear, uintptr_t blend) {
    if (!draw || !create || !release || !clear || !blend) return draw;
    if (atomic_load(&probe) != UNAVAILABLE) return draw == api.draw ? (uintptr_t)drawPixmap : draw;
    api.draw = draw;
    api.create = (void *(*)(uint32_t, uint32_t, uint32_t))create;
    api.release = (void (*)(void *))release;
    api.clear = (void (*)(void *, uint32_t))clear;
    api.blend = (void (*)(void *, uint32_t))blend;
    atomic_store(&probe, READY);
    return (uintptr_t)drawPixmap;
}

void linuxPixmapPresented(void) { atomic_store_explicit(&renderer, (uintptr_t)armGetTls(), memory_order_relaxed); }

// Called only after the client threads have stopped.
void linuxPixmapReset(void) {
    atomic_store(&renderer, 0);
    atomic_store(&probe, UNAVAILABLE);
    memset(&api, 0, sizeof api);
}
