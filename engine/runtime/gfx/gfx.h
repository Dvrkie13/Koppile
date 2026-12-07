// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device (gfx.c). The renderer (runtime/nvn/vk.c) draws and presents through vkapi.h.
#pragma once
#include <stdint.h>

int gfx_start(void);                 // opens the window on its own thread (not with KOPPILE_HEADLESS=1); 0 = no window
uint64_t gfx_presented(void);        // frames shown so far
