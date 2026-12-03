/* Koppile: frame_mode=interp, the game at its own 30 ticks a second and the frames in between drawn by interpolation
   (docs/settings/FPS_AND_FRAMERATE_PROMPT.md). Part of Koppile (AGPL-3.0).

   This file is the runtime's side: the settings, the frame mark QueueBuffer queues on the GPU thread behind each
   tick's commands, and the presenter thread's part (showing the tick's images 1/m of a tick apart). The renderer's
   side (logging, replays, interpolation) is runtime/snxvk/src/nx/gpu/vk/interp_koppile.c.

     fps_mode     30 / 60 / 90 / 120 / 144 (any rate 30-240) / display (the monitor's refresh rate, halved until it is 240 or less) / uncapped (240):
                  the frames shown a second. Rates that aren't a multiple of 30 work too: each frame sits at its own
                  point between two ticks
     frame_mode   interp (default) = the game at 30, the frames in between interpolated ("Motion smoothing" on)
                  off = 30 frames a second, as on the console ("Motion smoothing" off)
                  legacy60 = the old way: the game itself steps 60 or 120 times a second (patches/fps60.txt) */
#include "rt.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "present_koppile.h"
#ifdef _WIN32
#include <windows.h>

extern int g_fps_mode;          /* the legacy path's rate (patch_koppile.c): 30 unless frame_mode=legacy60 */
int g_kfps=60;                  /* fps_mode: 30-240, -1 = the display's refresh rate, 0 = uncapped (240) */
int g_kframe_mode=1;            /* 0 off, 1 interp, 2 legacy60 */
extern int snxv_g_kip_on; extern volatile float snxv_g_kip_r, snxv_g_kip_reff; extern volatile u64 snxv_g_kip_stats[17], snxv_g_kip_kept; extern volatile u64 g_kip_cpu_flushes;

/* the refresh rate of the monitor the window is on (looked up again at most every 2 s: the window may move) */
static int display_hz(void){ static int hz; static u64 at;
  u64 now=plat_ns(); if(hz && now-at<2000000000ull) return hz; at=now;
  extern HWND backend_hwnd(void); HWND w=backend_hwnd(); MONITORINFOEXA mi; memset(&mi,0,sizeof mi); mi.cbSize=sizeof mi;
  DEVMODEA dm; memset(&dm,0,sizeof dm); dm.dmSize=sizeof dm;
  const char* dev= w && GetMonitorInfoA(MonitorFromWindow(w,MONITOR_DEFAULTTOPRIMARY),(MONITORINFO*)&mi)? mi.szDevice : NULL;
  int h= EnumDisplaySettingsA(dev,ENUM_CURRENT_SETTINGS,&dm) && dm.dmDisplayFrequency>1? (int)dm.dmDisplayFrequency : 60;
  if(h!=hz && hz) LOG("hfr: the display runs at %d Hz now\n",h);
  hz=h; return hz; }
/* the frames shown a second the settings ask for (the overlay's target) */
int kip_target_fps(void){
  if(g_kframe_mode==0) return 30; if(g_kframe_mode==2) return g_fps_mode;
  int f= g_kfps==0? 240 : g_kfps; if(g_kfps<0){ f=display_hz(); while(f>240) f/=2; }   /* display: its rate, or half of it (a third...) above 240 */
  return f<30? 30 : f>240? 240 : f; }
static void interp_apply(void){
  g_fps_mode= g_kframe_mode==2? (g_kfps==30? 30 : g_kfps>0 && g_kfps<=90? 60 : 120) : 30;   /* legacy60 knows 60 and 120 only */
  float r= kip_target_fps()/30.f;
  snxv_g_kip_r= g_kframe_mode==1? r : 1;
  snxv_g_kip_on= g_kframe_mode==1 && r>1; }
int interp_ini(const char* k, const char* v){
  if(!strcmp(k,"fps_mode")){ int f=atoi(v); g_kfps= !_stricmp(v,"uncapped") || !strcmp(v,"0")? 0 : !_stricmp(v,"display")? -1 : f>=30 && f<=240? f : 60; interp_apply(); return 1; }
  if(!strcmp(k,"frame_mode")){ g_kframe_mode= !_stricmp(v,"legacy60")? 2 : !_stricmp(v,"off")? 0 : 1; interp_apply(); return 1; }
  return 0; }
int interp_on(void){ return snxv_g_kip_on; }

/* "hfr cap <ms> <file>": every GPU method (class, method, value) for that long, with a marker at each present */
#define CAP_N (24u<<20)
static u32* g_cap; static volatile LONG g_capn; volatile int g_kcap; static char g_capf[120]; static u64 g_capend;
static void cap_put(u32 a, u32 b){ LONG i=InterlockedExchangeAdd(&g_capn,2); if((u32)i+2>CAP_N){ g_kcap=0; return; } g_cap[i]=a; g_cap[i+1]=b; }
void kcap_m(u32 cls, u32 m, u32 v){ cap_put((cls<<16)|m,v); if(plat_ns()>g_capend) g_kcap=0; }
void kcap_present(void){ if(g_kcap) cap_put(0xFFFF0000u,(u32)(plat_ns()/1000)); }
static DWORD WINAPI cap_save(void* p){ (void)p; while(g_kcap) Sleep(20); Sleep(50);
  FILE* f=fopen(g_capf,"wb"); if(f){ fwrite(g_cap,4,(size_t)g_capn,f); fclose(f); } LOG("hfr: %ld method words saved in %s\n",(long)g_capn,g_capf); return 0; }

/* the channels the game submits on (snxvk_glue.c), for the frame mark's place in the GPU thread's order */
static u32 g_ich[4]; static volatile int g_nich; static int g_kip_dumping;
void kip_note_channel(u32 c){ int n=g_nich; for(int i=0;i<n;i++) if(g_ich[i]==c) return; if(n<4){ g_ich[n]=c; g_nich=n+1; LOG("hfr: GPU channel %u\n",c); } }
typedef struct { u64 addr; u32 w, h, seq, slot; volatile LONG freed; } KMark;
#define KM_N 16
static KMark g_marks[KM_N];
/* on the GPU thread, behind the tick's commands. Once its frame is copied (and the replays that draw into the game's
   targets are recorded behind it) the game's buffer is free again: given back here, not when the presenter gets to
   the tick, so the game never waits on the presenter's pacing */
static void mark_fn(void* a){ KMark* k=(KMark*)a; extern void snxv_kip_frame(u32,u64,u32,u32); extern int snxv_kip_images(u32, void**, int, u64);
  snxv_kip_frame(k->seq,k->addr,k->w,k->h);
  void* img[8]; if(snxv_kip_images(k->seq,img,8,0) && !InterlockedExchange(&k->freed,1)){ VpJob j; memset(&j,0,sizeof j); j.slot=k->slot; vi_job_release(&j); } }
/* QueueBuffer: the game has submitted all of this frame's commands. The tick's number (0: no mark) */
volatile DWORD g_kperf_game_tid;   /* the thread that presents (the game's main loop), for the overlay's Game ms */
/* the overlay: fn on the GPU thread, behind the game's work there. 0 = no channel yet */
int kip_gpu_post(void (*fn)(void*), void* a){ if(!g_nich) return 0; extern void snxv_gpu_call(void (*)(void*), void*, const u32*, u32); snxv_gpu_call(fn,a,g_ich,(u32)g_nich); return 1; }
u32 kip_queue(u32 nvmap_id, u32 offset, u32 w, u32 h, u32 slot){ static u32 seq; extern int g_snxvk_on; extern u64 nvmap_addr_by_id(u32);
  g_kperf_game_tid=GetCurrentThreadId();
  static int init; if(!init){ init=1; interp_apply(); }   /* the defaults, when the .ini names neither */
  if((!snxv_g_kip_on && !g_kip_dumping) || !g_snxvk_on || !g_nich) return 0;
  u64 a=nvmap_addr_by_id(nvmap_id); if(!a) return 0;
  seq++; if(!seq) seq++; KMark* k=&g_marks[seq%KM_N]; k->addr=a+offset; k->w=w; k->h=h; k->seq=seq; k->slot=slot; k->freed=0;
  extern void snxv_gpu_call(void (*)(void*), void*, const u32*, u32); snxv_gpu_call(mark_fn,k,g_ich,(u32)g_nich); return snxv_g_kip_on? seq : 0; }

/* the game asks about a syncpoint whose increments are held for the tick's replays: they go now (on the GPU thread,
   behind the channel's work) */
static volatile LONG g_flush_posted; volatile u64 g_kip_cpu_flushes;
static void flush_fn(void* a){ (void)a; extern void snxv_kip_flush_call(void*); snxv_kip_flush_call(NULL); InterlockedExchange(&g_flush_posted,0); }
static void kip_post_flush(void){ if(!g_nich || InterlockedExchange(&g_flush_posted,1)) return; extern void snxv_gpu_call(void (*)(void*), void*, const u32*, u32); snxv_gpu_call(flush_fn,NULL,g_ich,(u32)g_nich); }
void kip_cpu_wait(u32 id, u32 th){ extern volatile u32 snxv_g_kip_held[256]; extern u32 syncpt_read(u32);
  if(!snxv_g_kip_held[id&255] || (i32)(syncpt_read(id)-th)>=0 || !g_nich) return;
  if(InterlockedExchange(&g_flush_posted,1)) return;
  g_kip_cpu_flushes++; extern void snxv_gpu_call(void (*)(void*), void*, const u32*, u32); snxv_gpu_call(flush_fn,NULL,g_ich,(u32)g_nich); }

/* the presenter thread (present_koppile.c): the tick's images, 1/m of a tick apart. 0 = none (the game's buffer is
   shown as before) */
volatile int g_kip_backlog;   /* ticks waiting behind the one being shown */
static char g_kip_shots[64]; static int g_kip_shot_t;  /* test ("hfr shots <name>"): the next 3 ticks' images saved as captures/<name>_<tick><i>.ppm */
volatile u64 g_kip_shown;     /* frames shown (the overlay's present rate) */
int kip_show(const VpJob* j){
  if(!j->kseq) return 0;
  extern int snxv_kip_images(u32, void**, int, u64); extern void snxv_kip_present_surf(void*, u32, u32, const i32*, u32);
  extern void vi_job_release(const VpJob*);
  void* img[8]; int n=snxv_kip_images(j->kseq,img,8,500000000ull);
  if(!n) return InterlockedExchange(&g_marks[j->kseq%KM_N].freed,1)? 1 : 0;   /* given back already (the game may be drawing in it): nothing to show; else its buffer as before */
  if(!InterlockedExchange(&g_marks[j->kseq%KM_N].freed,1)) vi_job_release(j);   /* unless the frame mark gave it back already */
  static u64 next; const u64 tick=33333333ull; float re=snxv_g_kip_reff; u64 step= n>1? (u64)(tick/(re>1? re : (float)n)) : tick;   /* 1/rate apart, also across ticks */
  for(int i=0;i<n;i++){
    u64 now=plat_ns();
    if(i<n-1 && !g_kip_shots[0]){ void* nx[8]; if(snxv_kip_images(j->kseq+1,nx,8,0)) continue; }   /* behind (the next tick is ready): straight to this one's own frame */
    if(next && now<next && next-now<tick) plat_sleep_ns((i64)(next-now));
    now=plat_ns();
    snxv_kip_present_surf(img[i],j->w,j->h,j->crop,j->transform); g_kip_shown++; { extern void kperf_present(void); kperf_present(); }
    if(g_kip_shots[0]){ extern u64 snxvk_screenshot(const char*); char p[200]; snprintf(p,sizeof p,"captures/%s_%d%d.ppm",g_kip_shots,g_kip_shot_t,i); snxvk_screenshot(p); if(i==n-1 && ++g_kip_shot_t==3) g_kip_shots[0]=0; }
    next= (next && now<next+step)? next+step : now+step; }
  { static u64 t0, s0, k0; u64 now=plat_ns(); if(!t0){ t0=now; s0=g_kip_shown; k0=snxv_g_kip_stats[0]; }
    if(now-t0>=10000000000ull){ double dt=(now-t0)/1e9;
      LOG("hfr: %.1f frames shown a second, %.1f game ticks; %llu replays, %llu cuts, draws matched %llu / not %llu, %llu buffers interpolated, %llu ticks shown plain, %.2f ms a tick on the GPU thread; replay reads %llu, changed %llu; held fences let go early: %llu (GPU wait), %llu (game wait); %llu draws snapped; longest tick on the GPU thread %.1f ms; %.2f frames a tick now; replay vertex/index reads kept from the tick %llu (changed since %llu, missed %llu)\n",
        (g_kip_shown-s0)/dt,(snxv_g_kip_stats[0]-k0)/dt,(unsigned long long)snxv_g_kip_stats[1],(unsigned long long)snxv_g_kip_stats[2],
        (unsigned long long)snxv_g_kip_stats[3],(unsigned long long)snxv_g_kip_stats[4],(unsigned long long)snxv_g_kip_stats[5],(unsigned long long)snxv_g_kip_stats[6],
        snxv_g_kip_stats[0]? snxv_g_kip_stats[7]/1000.0/(double)snxv_g_kip_stats[0] : 0.0,(unsigned long long)snxv_g_kip_stats[8],(unsigned long long)snxv_g_kip_stats[9],(unsigned long long)snxv_g_kip_stats[10],(unsigned long long)snxv_g_kip_stats[11],(unsigned long long)snxv_g_kip_stats[12],snxv_g_kip_stats[13]/1000.0,snxv_g_kip_stats[14]/100.0,(unsigned long long)snxv_g_kip_kept,(unsigned long long)snxv_g_kip_stats[15],(unsigned long long)snxv_g_kip_stats[16]); snxv_g_kip_stats[13]=0;
      t0=now; s0=g_kip_shown; k0=snxv_g_kip_stats[0]; } }
  return 1; }

void interp_cmd(const char* line){
  unsigned ms=200; char fn[100]="gpucap.bin";
  if(sscanf(line,"hfr dump %u",&ms)==1){ extern int snxv_g_kip_dump; g_kip_dumping=1; snxv_g_kip_dump=(int)ms; LOG("hfr: dumping %u frames\n",ms); return; }
  if(!strncmp(line,"hfr snapd ",10)){ extern float snxv_g_kip_snapd; snxv_g_kip_snapd=(float)atof(line+10); LOG("hfr: snapd %s\n",line+10); return; }
  if(!strncmp(line,"hfr hist ",9)){ extern int snxv_g_kip_hist; snxv_g_kip_hist=atoi(line+9); return; }
  if(!strncmp(line,"hfr norep ",10)){ extern int snxv_g_kip_norep; snxv_g_kip_norep=atoi(line+10); return; }
  if(!strncmp(line,"hfr rtlog ",10)){ extern int snxv_g_kip_rtlog; snxv_g_kip_rtlog=atoi(line+10); return; }
  if(!strncmp(line,"hfr check ",10)){ extern int snxv_g_kip_check; snxv_g_kip_check=atoi(line+10); return; }
  if(!strncmp(line,"hfr nolerp ",11)){ extern int snxv_g_kip_nolerp; snxv_g_kip_nolerp=atoi(line+11); return; }
  if(!strncmp(line,"hfr qlog ",9)){ extern int snxv_g_kip_qlog; snxv_g_kip_qlog=atoi(line+9); return; }
  if(!strncmp(line,"hfr lerpmask ",13)){ extern int snxv_g_kip_lerpmask; snxv_g_kip_lerpmask=(int)strtol(line+13,NULL,0); return; }
  if(!strncmp(line,"hfr camdump ",12)){ extern int snxv_g_kip_camdump; snxv_g_kip_camdump=atoi(line+12); return; }
  if(!strncmp(line,"hfr shots ",10)){ g_kip_shot_t=0; snprintf(g_kip_shots,sizeof g_kip_shots,"%s",line+10); return; }
  if(!strncmp(line,"hfr mode ",9)){ interp_ini("frame_mode",line+9); kip_post_flush(); LOG("hfr: frame_mode %s\n",line+9); return; }
  if(!strncmp(line,"hfr fps ",8)){ interp_ini("fps_mode",line+8); LOG("hfr: fps_mode %s\n",line+8); return; }
  if(sscanf(line,"hfr cap %u %99s",&ms,fn)>=1){ if(g_kcap) return;
    if(!g_cap) g_cap=malloc((size_t)CAP_N*4); if(!g_cap) return;
    snprintf(g_capf,sizeof g_capf,"%s",fn); g_capn=0; g_capend=plat_ns()+(u64)ms*1000000ull; g_kcap=1;
    CloseHandle(CreateThread(NULL,0,cap_save,NULL,0,NULL)); return; } }
#else
void kcap_m(u32 cls, u32 m, u32 v){ (void)cls; (void)m; (void)v; }
void kcap_present(void){}
void interp_cmd(const char* line){ (void)line; }
volatile int g_kcap;
int interp_ini(const char* k, const char* v){ (void)k; (void)v; return 0; }
u32 kip_queue(u32 a, u32 b, u32 c, u32 d, u32 e){ (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
int kip_show(const VpJob* j){ (void)j; return 0; }
void kip_note_channel(u32 c){ (void)c; }
#endif
