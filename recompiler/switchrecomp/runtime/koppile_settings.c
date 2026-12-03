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

static int g_res_native=1; int koppile_ini_apply(const char* k, const char* v);
int g_kwin_w=1280, g_kwin_h=720;

static int clampi(int v, int lo, int hi){ return v<lo? lo : v>hi? hi : v; }

/* ---- the menu's own options: value, where they go in the file, and what they say there */
int kopp_stretch, kopp_brightness=50;   /* read by the renderer's present (renderer.c, hdr.c) */
typedef struct { const char* key; const char* sec; const char* help; const char* def; char val[40]; } KOpt;
static KOpt g_ko[]={
  {"accent","Settings menu","The menu's accent color, #rrggbb","#3ad8ff"},
  {"menu_tab","Settings menu","The tab it opens on, 0 to 6","0"},
  {"window_native","Picture","1 = the window (fullscreen=0) is as large as the monitor, 0 = window_width x window_height","0"},
  {"monitor","Picture","The monitor the game opens on, 0 = the primary one","0"},
  {"aspect","Picture","16:9 = the game's own shape with black bars, stretch = fills the window","16:9"},
  {"brightness","Picture","0 to 100, 50 = as the game made it","50"},
  {"frame_mode","Motion smoothing","interp = the game runs at its own 30 steps a second and the frames in between are drawn smoothly (fps_mode sets how many).\n;   off = 30 frames a second, as on the console. legacy60 = the old way: the game itself steps 60 or 120 times a second","interp"},
  {"texture_filtering","Picture","Anisotropic filtering: 0 = the game's own, 2, 4, 8 or 16 (after a restart)","16"},
  {"show_fps","Performance overlay","F7 cycles it: 0 = off, 1 = compact (the frames shown a second), 2 = detailed (lows, frame times,\n;   the game's ticks and this PC's CPU, GPU and memory)","0"},
  {"overlay_corner","Performance overlay","0 = top left, 1 = top right, 2 = bottom left, 3 = bottom right","1"},
  {"overlay_size","Performance overlay","75 to 150 (%)","100"},
  {"overlay_opacity","Performance overlay","40 to 100 (%)","90"},
  {"overlay_screenshots","Performance overlay","1 = F3 screenshots show the overlay too","0"},
#include "game_options_koppile.h"
};
#define NKO ((int)(sizeof g_ko/sizeof g_ko[0]))
static KOpt* ko(const char* k){ for(int i=0;i<NKO;i++) if(!strcmp(g_ko[i].key,k)) return &g_ko[i]; return NULL; }
static const char* kval(KOpt* o){ return o->val[0]? o->val : o->def; }
extern const char* ini_value(const char* k, const char* def); extern void ini_set(const char* k, const char* v);
extern int g_opt_aniso, g_opt_shadows, g_opt_vsync, g_fps_mode; extern void game_option(const char* k, const char* v);
const char* kopt(const char* k, const char* def){ KOpt* o=ko(k); if(o) return kval(o); return ini_value(k,def); }
int kopt_i(const char* k, int def){ KOpt* o=ko(k); if(o) return atoi(kval(o)); const char* v=ini_value(k,NULL); return v? atoi(v) : def; }
static int ko_apply(const char* k, const char* v){ KOpt* o=ko(k); if(!o) return 0; snprintf(o->val,sizeof o->val,"%s",v);
  if(!strcmp(k,"aspect")) kopp_stretch=!_stricmp(v,"stretch"); else if(!strcmp(k,"brightness")) kopp_brightness=clampi(atoi(v),0,100);
  else if(!strcmp(k,"texture_filtering")){ int a=atoi(v); g_opt_aniso= a<2? 0 : a>16? 16 : a; }
  else if(!strcmp(k,"frame_mode")){ extern int interp_ini(const char*, const char*); interp_ini(k,v); }
  game_option(k,v); return 1; }
void kopt_set(const char* k, const char* v){   /* from the menu: live, and into the file */
  ini_set(k,v); koppile_ini_apply(k,v);
  extern void snxvk_live(int,int);
  if(!strcmp(k,"forced_vsync")){ g_opt_vsync=atoi(v); snxvk_live(g_opt_shadows,g_opt_vsync); }
  else if(!strcmp(k,"shadows")){ g_opt_shadows=atoi(v); snxvk_live(g_opt_shadows,g_opt_vsync); } }
static void ko_write(FILE* f){ const char* sec=""; for(int i=0;i<NKO;i++){ if(strcmp(sec,g_ko[i].sec)){ sec=g_ko[i].sec; fprintf(f,"\n[%s]\n",sec); } fprintf(f,"; %s\n%s=%s\n",g_ko[i].help,g_ko[i].key,kval(&g_ko[i])); } }

int koppile_ini_apply(const char* k, const char* v){
  { extern int interp_ini(const char*, const char*); if(!strcmp(k,"fps_mode")) return interp_ini(k,v); }   /* interp_koppile.c */
  if(ko_apply(k,v)) return 1;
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
  if(ko(k)) return 1;
  return kin_known(k); }

void koppile_ini_write(FILE* f){ ko_write(f); kin_ini_write(f); }

/* resolution=native: called once the window has its final size, before the renderer starts. the game draws at 720
   lines (1080 docked); the scale makes its 3D and its UI land 1:1 on the screen's pixels */
void koppile_native_resolution(int screen_h){
  if(!g_res_native || screen_h<=0) return;
  float base= g_opt_docked? 1080.0f : 720.0f, s=(float)screen_h/base;
  if(s<1) s=1; if(s>4) s=4;
  s=floorf(s*20.0f+0.5f)/20.0f;   /* steps of 0.05 */
  g_opt_resf=s;
  LOG("display: resolution native: %d lines on screen, the game's %.0f drawn at x%.2f\n",screen_h,base,s); }
