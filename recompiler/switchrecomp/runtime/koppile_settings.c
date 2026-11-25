/* Koppile settings: the options Koppile adds to Koppile.ini, read through three small hooks in main.c's ini code
   (koppile_ini_apply, koppile_ini_known, koppile_ini_write).
     resolution      native (default) = the game's 3D and UI drawn at the screen's or window's own height, or a scale
                     (1 = the console's 1280x720 / 1920x1080 docked, 1.5, 2, ... up to 4)
     window_width,   the window's inner size when fullscreen=0
     window_height
     anti_aliasing   off / fxaa (the Vulkan renderer's present pass)
     sharpening      0..100 (the same pass)
   plus the controls (input_koppile.c: [Keys], [Mouse aim], [Gamepad]).
   Part of Koppile (AGPL-3.0). */
#include "rt.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

extern float g_opt_resf; extern int g_opt_docked; extern int g_opt_aa, g_opt_sharp;
extern int kin_ini(const char* k, const char* v); extern int kin_known(const char* k); extern void kin_ini_write(FILE* f);

static int g_res_native=1;
int g_kwin_w=1280, g_kwin_h=720;

static int clampi(int v, int lo, int hi){ return v<lo? lo : v>hi? hi : v; }

int koppile_ini_apply(const char* k, const char* v){
  if(!strcmp(k,"resolution")){
    if(!*v || !_stricmp(v,"native")) g_res_native=1;
    else { float r=(float)atof(v); if(!(r>=0.25f)) r=0.25f; if(r>4) r=4; g_opt_resf=r; g_res_native=0; }
    return 1; }
  if(!strcmp(k,"window_width")){ g_kwin_w=clampi(atoi(v),640,7680); return 1; }
  if(!strcmp(k,"window_height")){ g_kwin_h=clampi(atoi(v),360,4320); return 1; }
  if(!strcmp(k,"anti_aliasing")){ g_opt_aa= !_stricmp(v,"fxaa") || !strcmp(v,"1"); return 1; }
  if(!strcmp(k,"sharpening")){ g_opt_sharp=clampi(atoi(v),0,100); return 1; }
  return kin_ini(k,v); }

/* keys main.c doesn't list but that belong here. the runtime's own mouse-as-stick options don't apply with Koppile's
   input module, so an old file's values are dropped quietly instead of landing in [Other] */
int koppile_ini_known(const char* k){
  if(!strcmp(k,"mouse_right_stick") || !strcmp(k,"mouse_sensitivity") || !strcmp(k,"mouse_invert")) return 1;
  return kin_known(k); }

void koppile_ini_write(FILE* f){ kin_ini_write(f); }

/* resolution=native: called once the window has its final size, before the renderer starts. the game draws at 720
   lines (1080 docked); the scale makes its 3D and its UI land 1:1 on the screen's pixels */
void koppile_native_resolution(int screen_h){
  if(!g_res_native || screen_h<=0) return;
  float base= g_opt_docked? 1080.0f : 720.0f, s=(float)screen_h/base;
  if(s<1) s=1; if(s>4) s=4;
  s=floorf(s*20.0f+0.5f)/20.0f;   /* steps of 0.05 */
  g_opt_resf=s;
  LOG("display: resolution native: %d lines on screen, the game's %.0f drawn at x%.2f\n",screen_h,base,s); }
