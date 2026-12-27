#pragma once
#include <stdint.h>

// Wrap the libGDX drawPixmap entry point only when the matching library also
// exports the functions needed to check its native image layout and blending.
#define LINUX_PIXMAP_DRAW "Java_com_badlogic_gdx_graphics_g2d_Gdx2DPixmap_drawPixmap"
uintptr_t linuxPixmapBind(uintptr_t draw, uintptr_t create, uintptr_t release, uintptr_t clear, uintptr_t blend);
void linuxPixmapPresented(void);
void linuxPixmapReset(void);
