// Copyright (c) 2026 Koppile contributors (MIT).
// The F7 performance overlay (overlay.cpp), drawn inside the F1 menu's ImGui frame on the renderer's thread.
#pragma once
int overlay_mode(void);     // show_fps: 0 off, 1 compact, 2 detailed
void overlay_cycle(void);   // F7: the next mode, saved to Koppile.ini
void overlay_draw(void);    // between ImGui::NewFrame and Render
float overlay_k(float display_h);   // window pixels per design pixel (the design is 1280x720, times overlay_size)
void overlay_fonts(float k);        // adds the overlay's fonts to the atlas, made for k (menu.cpp's bake_fonts)
struct ImFont;
struct ImVec2;
ImFont *ui_font_head(void);  // menu.cpp: Fredoka at 26 px (13 px at 1280x720 x 2)
// menu.cpp, shared with the overlay
struct UiFrame { unsigned f0, f1, f2, f3, f4, f5, fc, e0, e1, e2, e3; };
UiFrame ui_frame_colours(unsigned accent);   // the accent frame's colours (settings.html's frameVars())
unsigned ui_accent(void);                    // [Settings menu] accent (the picker's colour while it is open)
float ui_em_ratio(const unsigned char *ttf); // a font's ascent-to-descent over its em (ImGui size / CSS size)
// the overlay's shell (fps-overlay.html): drop shadow, accent frame, navy screen with grid, scanlines and glare;
// w x h design pixels at o, k window pixels each, on the background draw list
void ui_overlay_shell(const ImVec2 &o, float k, float w, float h, bool compact);
