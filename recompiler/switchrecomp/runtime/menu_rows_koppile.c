/* Koppile: what the settings menu's tabs hold, and what their buttons do. Only options that really work are listed;
   what was left out of the design, and why, is in docs/progress.md. Part of Koppile (AGPL-3.0). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menu_koppile.h"

/* ------------------------------------------------------------ Display */
extern HWND backend_hwnd(void); extern int backend_fullscreen(void);
static int wm_get(void){ return backend_fullscreen()? 1 : 0; }
static void wm_set(int i){ kopt_set("fullscreen",i? "1" : "0"); PostMessageA(backend_hwnd(),WM_APP+10,(WPARAM)i,0); if(!i) PostMessageA(backend_hwnd(),WM_APP+11,0,0); }
static const int RES[][2]={{0,0},{1280,720},{1600,900},{1920,1080},{2560,1440},{3840,2160}};
static int res_get(void){ if(kopt_i("window_native",0)) return 0; int w=kopt_i("window_width",1280), h=kopt_i("window_height",720); for(int i=1;i<6;i++) if(RES[i][0]==w && RES[i][1]==h) return i; return -1; }
static void res_set(int i){ char b[16]; kopt_set("window_native",i? "0" : "1"); if(i){ snprintf(b,sizeof b,"%d",RES[i][0]); kopt_set("window_width",b); snprintf(b,sizeof b,"%d",RES[i][1]); kopt_set("window_height",b); }
  if(backend_fullscreen()) menu_toast("Used in a window: borderless always fills the monitor"); else PostMessageA(backend_hwnd(),WM_APP+11,0,0); }
static MONITORINFO g_mon[8]; static int g_nmon; static char g_monopts[256];
static BOOL CALLBACK mon_cb(HMONITOR m, HDC d, LPRECT r, LPARAM p){ (void)d;(void)r;(void)p; if(g_nmon<8){ g_mon[g_nmon].cbSize=sizeof(MONITORINFO); if(GetMonitorInfoA(m,&g_mon[g_nmon])) g_nmon++; } return TRUE; }
static void mon_list(void){ g_nmon=0; EnumDisplayMonitors(NULL,NULL,mon_cb,0);
  for(int i=1;i<g_nmon;i++) if(g_mon[i].dwFlags&MONITORINFOF_PRIMARY){ MONITORINFO t=g_mon[0]; g_mon[0]=g_mon[i]; g_mon[i]=t; }
  int n=0; for(int i=0;i<g_nmon;i++) n+=snprintf(g_monopts+n,sizeof g_monopts-n,"%sMonitor %d%s",i?"|":"",i+1,g_mon[i].dwFlags&MONITORINFOF_PRIMARY? " (primary)" : ""); }
static int mon_get(void){ MONITORINFO mi={sizeof mi}; if(!GetMonitorInfoA(MonitorFromWindow(backend_hwnd(),MONITOR_DEFAULTTONEAREST),&mi)) return 0; for(int i=0;i<g_nmon;i++) if(EqualRect(&mi.rcMonitor,&g_mon[i].rcMonitor)) return i; return 0; }
static void mon_set(int i){ char b[8]; snprintf(b,sizeof b,"%d",i); kopt_set("monitor",b); PostMessageA(backend_hwnd(),WM_APP+11,0,0); }
/* on the window's thread: the window goes to its monitor, at its size */
void kdisplay_place(HWND h, int fs){
  mon_list(); int m=kopt_i("monitor",0); if(m<0||m>=g_nmon) m=0; if(!g_nmon) return; RECT r=g_mon[m].rcMonitor, wk=g_mon[m].rcWork;
  if(fs){ SetWindowPos(h,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOOWNERZORDER|SWP_FRAMECHANGED); return; }
  int w=kopt_i("window_width",1280), ht=kopt_i("window_height",720); if(kopt_i("window_native",0)){ w=r.right-r.left; ht=r.bottom-r.top; }
  RECT q={0,0,w,ht}; AdjustWindowRect(&q,WS_OVERLAPPEDWINDOW,FALSE); w=q.right-q.left; ht=q.bottom-q.top; int aw=wk.right-wk.left, ah=wk.bottom-wk.top;
  int x=wk.left+(aw-w)/2, y=wk.top+(ah-ht)/2; if(y<wk.top) y=wk.top; if(x<wk.left) x=wk.left; ShowWindow(h,SW_RESTORE); SetWindowPos(h,NULL,x,y,w,ht,SWP_NOZORDER|SWP_FRAMECHANGED); }
static Row DISPLAY_ROWS[]={
  {R_SEG,"Window mode",NULL,"Windowed|Borderless",NULL,0,0,NULL,0,wm_get,wm_set},
  {R_SEL,"Resolution",NULL,"Native (match monitor)|1280 \xC3\x97 720|1600 \xC3\x97 900|1920 \xC3\x97 1080|2560 \xC3\x97 1440|3840 \xC3\x97 2160",NULL,0,0,NULL,0,res_get,res_set},
  {R_SEL,"Monitor",NULL,g_monopts,NULL,0,0,NULL,0,mon_get,mon_set},
  {R_SEL,"Frame rate","fps_mode","30|60|90|120|144|165|240|Uncapped|Match display","30|60|90|120|144|165|240|uncapped|display"},
  {R_SEG,"Motion smoothing","frame_mode","Off|On","off|interp"},
  {R_TOG,"VSync","forced_vsync"},
  {R_SEG,"Aspect ratio","aspect","16:9|Stretch","16:9|stretch"},
  {R_SLD,"Brightness","brightness",NULL,NULL,0,100},
  {R_SEG,"Show FPS (F7)","show_fps","Off|Compact|Detailed","0|1|2"},
  {R_SEG,"Overlay corner","overlay_corner","Top left|Top right|Bottom left|Bottom right","0|1|2|3"},
  {R_SLD,"Overlay size","overlay_size",NULL,NULL,75,150,"%"},
  {R_SLD,"Overlay opacity","overlay_opacity",NULL,NULL,40,100,"%"},
  {R_TOG,"Include overlay in screenshots","overlay_screenshots"},
  {R_END}};

/* ------------------------------------------------------------ Graphics */
static Row GRAPHICS_ROWS[]={
  {R_SEG,"Render scale","resolution","1x|1.5x|2x|3x|4x|Window","1|1.5|2|3|4|native",0,0,NULL,RF_RESTART},
  {R_SEL,"Anti-aliasing","anti_aliasing","Off|FXAA","off|fxaa"},
  {R_SEL,"Texture filtering","texture_filtering","Default|Anisotropic 2x|Anisotropic 4x|Anisotropic 8x|Anisotropic 16x","0|2|4|8|16",0,0,NULL,RF_RESTART},
  {R_SEG,"Shadow quality","shadows","Off|Default","0|1"},
  {R_TOG,"Depth of field","depth_of_field"},
  {R_SEL,"Graphics backend","renderer","Vulkan","vulkan_native"},
  {R_END}};

/* ------------------------------------------------------------ Gameplay, Cheats, Silly: game_koppile.c */
extern const Row GAMEPLAY_ROWS[], CHEAT_ROWS[], SILLY_ROWS[];

/* ------------------------------------------------------------ Controls */
static int sens_get(void){ double v=atof(kopt("mouse_aim_sensitivity","1")); int i=(int)(v*10+.5); return i<1? 1 : i>20? 20 : i; }
static void sens_set(int i){ char b[16]; snprintf(b,sizeof b,"%.2f",i/10.0); kopt_set("mouse_aim_sensitivity",b); }
static int dz_get(const char* k){ return (int)(atof(kopt(k,"0.15"))*100+.5); }
static void dz_set(const char* k, int i){ char b[16]; snprintf(b,sizeof b,"%.2f",i/100.0); kopt_set(k,b); }
static int dzl_get(void){ return dz_get("gamepad_deadzone"); } static void dzl_set(int i){ dz_set("gamepad_deadzone",i); }
static int dzr_get(void){ return dz_get("deadzone_right"); } static void dzr_set(int i){ dz_set("deadzone_right",i); }
static Row CONTROL_ROWS[]={
  {R_SEG,"Control scheme","control_scheme","Controller|Keyboard + mouse","controller|keyboard"},
  {R_BTN,"Remap buttons",NULL,"Controller\xE2\x80\xA6|Keyboard\xE2\x80\xA6|Reset to defaults"},
  {R_SLD,"Mouse aim sensitivity",NULL,NULL,NULL,1,20,NULL,0,sens_get,sens_set},
  {R_SLD,"Camera sensitivity X","camera_sensitivity_x",NULL,NULL,1,20},
  {R_SLD,"Camera sensitivity Y","camera_sensitivity_y",NULL,NULL,1,20},
  {R_TOG,"Invert camera X","camera_invert_x"},
  {R_TOG,"Invert camera Y","camera_invert_y"},
  {R_SLD,"Left stick dead zone",NULL,NULL,NULL,0,40,"%",0,dzl_get,dzl_set},
  {R_SLD,"Right stick dead zone",NULL,NULL,NULL,0,40,"%",0,dzr_get,dzr_set},
  {R_TOG,"Vibration","vibration"},
  {R_SLD,"Vibration strength","vibration_strength",NULL,NULL,0,100,"%"},
  {R_SEL,"Player 1 device","player1_device","Keyboard + mouse|Gamepad 1","keyboard|gamepad"},
  {R_END}};

const Row* const g_tab_rows[7]={DISPLAY_ROWS,GRAPHICS_ROWS,GAMEPLAY_ROWS,CONTROL_ROWS,CHEAT_ROWS,SILLY_ROWS,NULL};

/* ------------------------------------------------------------ pages: remap, saves */
extern int kin_actions(void); extern const char* kin_action(int i); extern const char* kin_action_key(int i); extern const char* kin_action_pad(int i); extern const char* kin_action_name(int i);
extern int kin_key_ok(int vk); extern void kin_bind_key(int a, int vk); extern void kin_bind_pad(int a, int p); extern void kin_defaults(void);
#define PADN 16
static int g_bindrow; static char g_saves[32][64]; static int g_nsaves;
extern volatile int g_ini_dirty;
int menu_dyn_rows(int pg, Row* o, int max){
  int n=0; memset(o,0,sizeof *o*max);
  if(pg==PG_KEYS || pg==PG_PAD){ int m= pg==PG_PAD? PADN : kin_actions(); for(int i=0;i<m && n<max;i++){ o[n].t=R_BIND; o[n].label=kin_action(i); o[n].lo=i; o[n].hi=pg; n++; } }
  else if(pg==PG_SAVES){ extern int ksave_list(char names[][64], int max); g_nsaves=ksave_list(g_saves,32);
    o[n].t=R_BTN; o[n].label="Your saves"; o[n].opts="Back up now|Open folder"; n++;
    for(int i=0;i<g_nsaves && n<max;i++){ o[n].t=R_TEXT; o[n].label=g_saves[i]; o[n].lo=i; o[n].hi=pg; n++; } }
  return n; }
const char* menu_row_text(const Row* r, int i){ (void)i; if(r->hi==PG_KEYS) return kin_action_key(r->lo); if(r->hi==PG_PAD) return kin_action_pad(r->lo); return "Backup"; }
void menu_bind(int pg, int row){ g_bindrow=row; g_menu_capture= pg==PG_PAD? 2 : 1; }
int menu_capture_key(int vk){ if(vk==VK_LSHIFT||vk==VK_RSHIFT) vk=VK_SHIFT; if(vk==VK_LCONTROL||vk==VK_RCONTROL) vk=VK_CONTROL; if(!kin_key_ok(vk)){ menu_toast("That key can't be used"); return 1; } kin_bind_key(g_bindrow,vk); g_ini_dirty=1; return 1; }
int menu_capture_pad(u64 b){ for(int i=0;i<PADN;i++) if(b>>i&1){ kin_bind_pad(g_bindrow,i); g_ini_dirty=1; return 1; } return 0; }
enum { CF_DEFAULTS=1, CF_UNLOCK };
void menu_button(const char* l, int idx){
  (void)idx;
  if(!strncmp(l,"Controller",10)) menu_page(PG_PAD);
  else if(!strncmp(l,"Keyboard",8)) menu_page(PG_KEYS);
  else if(!strncmp(l,"Reset",5)) menu_confirm(CF_DEFAULTS,"Reset every key and button?\nThe keyboard and the controller go back to their defaults.","Reset");
  else if(!strncmp(l,"Open save",9)) menu_page(PG_SAVES);
  else if(!strncmp(l,"Back up",7)){ extern int ksave_backup(char* name, int n); char b[64], t[120]; int n=ksave_backup(b,sizeof b); if(n>0) snprintf(t,sizeof t,"Backed up %d files: %s",n,b); else snprintf(t,sizeof t,"Nothing was backed up"); menu_page(PG_SAVES); menu_toast(t); }
  else if(!strncmp(l,"Open folder",11)){ extern void ksave_open(void); ksave_open(); }
  else { extern void game_button(const char*); game_button(l); } }
void menu_confirmed(int id){
  if(id==CF_DEFAULTS){ kin_defaults(); g_ini_dirty=1; menu_toast("Controls are back to their defaults"); }
  else { extern void game_confirmed(int); game_confirmed(id); } }
void menu_rows_init(void){ mon_list(); }
