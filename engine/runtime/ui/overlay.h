// Copyright (c) 2026 Koppile contributors (MIT).
// The F7 performance overlay (overlay.cpp), drawn inside the F1 menu's ImGui frame on the renderer's thread.
#pragma once
int overlay_mode(void);     // show_fps: 0 off, 1 compact, 2 detailed
void overlay_cycle(void);   // F7: the next mode, saved to Koppile.ini
void overlay_draw(void);    // between ImGui::NewFrame and Render
struct ImFont;
ImFont *ui_font_head(void);  // menu.cpp: Fredoka at 26 px (13 px at 1280x720 x 2)
ImFont *ui_font_big(void);   // Fredoka at 88 px, for the overlay's large numbers
