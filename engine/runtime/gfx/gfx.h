// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device (gfx.c). M3 step 1: a window that presents once per game present.
#pragma once
#include <stdint.h>

int gfx_start(void);                 // opens the window on its own thread (not with KOPPILE_HEADLESS=1); 0 = no window
void gfx_present(uint32_t texture);  // the game presented a window texture (guest address of its NVNtexture)
uint64_t gfx_presented(void);        // frames shown so far
