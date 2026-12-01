/* Koppile: a small anti-aliased 2D rasterizer for the settings menu (menu_koppile.c). Part of Koppile (AGPL-3.0).
   Coordinates are the design's own pixels (a 1280x720 stage); k turns them into image pixels. The image is RGBA bytes
   (R lowest) with alpha premultiplied, what the renderer's overlay takes. */
#pragma once
#include <stdint.h>
typedef struct { float r, g, b, a; } Col;
typedef struct { float xt, yt, xb, yb; } Rad;            /* corner radii: top and bottom pairs, x and y */
typedef struct { uint32_t* px; int W, H, stride; float k, ox, oy; float c0, d0, c1, d1; } Cv;   /* c0,d0..c1,d1: clip */
typedef struct { int kind; Col c[3]; float mid, fx, fy; } Paint;   /* 0 solid, 1 vertical, 2 radial; mid: stop of c[1] */
enum { F_BODY, F_HEAD };

Col  col_hex(unsigned rgb, float a);
Col  col_mix(Col a, Col b, float t);                     /* color-mix(in oklab): t of a, 1-t of b */
Col  col_a(Col c, float a);
Paint solid(Col c);
Rad  rrad(float r);
Rad  rrad4(float xt, float yt, float xb, float yb);
void cv_init(Cv* c, uint32_t* px, int W, int H, int stride, float k, float ox, float oy);
void cv_clip(Cv* c, float x, float y, float w, float h);
void cv_noclip(Cv* c);
void cv_rr(Cv* c, float x, float y, float w, float h, Rad r, Paint p);
void cv_ring(Cv* c, float x, float y, float w, float h, Rad r, float t, Col col);   /* a border, inside the box */
void cv_shadow(Cv* c, float x, float y, float w, float h, Rad r, float dx, float dy, float blur, Col col);
void cv_glow(Cv* c, float x, float y, float w, float h, Rad r, float blur, Col col);  /* a blurred filled shape */
void cv_inset(Cv* c, float x, float y, float w, float h, Rad r, float dx, float dy, float blur, Col col);
void cv_ellipse_glow(Cv* c, float x, float y, float w, float h, Col in, Col mid, float m, float end);
void cv_path(Cv* c, const char* d, float x, float y, float scale, float stroke, Col col);   /* an SVG path, stroked */
void cv_line(Cv* c, float x0, float y0, float x1, float y1, float t, Col col);
float cv_text_w(int font, float size, const char* s, float spacing, float k);
/* y: the middle of the line. align 0 left, 1 middle, 2 right. glow > 0: the text's own blurred shadow under it */
float cv_text(Cv* c, int font, float size, const char* s, float x, float y, int align, Col col, float spacing, Col glow, float blur);
