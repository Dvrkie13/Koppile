// Copyright (c) 2026 Koppile contributors (MIT).
// The F1 settings menu (menu.cpp, Dear ImGui). Events come on the window's thread, drawing on the renderer's.
#pragma once
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "../gfx/vkapi.h"
void ui_init(SDL_Window *win);         // window thread, once the device is up
int ui_event(const SDL_Event *e);      // window thread: 1 = the menu used it (the game must not see it)
int ui_open(void);                     // the menu is showing
// renderer thread, after the game's frame is in t->image (TRANSFER_DST_OPTIMAL): draws the menu if it is open.
// Returns the image's layout afterwards.
VkImageLayout ui_draw(VkCommandBuffer cb, const GfxTarget *t);
#ifdef __cplusplus
}
#endif
