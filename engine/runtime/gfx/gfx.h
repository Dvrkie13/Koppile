// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device (gfx.c). The renderer (runtime/nvn/vk.c) draws and presents through vkapi.h.
#pragma once
#include <stdint.h>

int gfx_start(void);                 // opens the window on its own thread (not with KOPPILE_HEADLESS=1); 0 = no window
uint64_t gfx_presented(void);        // frames shown so far
int gfx_fullscreen(void);             // borderless fullscreen right now
const char *gfx_monitors(void);      // the monitors as menu options: "Monitor 1 (primary)|Monitor 2"
void gfx_display_changed(int fullscreen);   // re-place the window (fullscreen: 0/1, -1 = Koppile.ini's)
