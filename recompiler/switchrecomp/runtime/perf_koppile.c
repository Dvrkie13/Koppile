/* Koppile: the performance overlay (F7: Off, Compact, Detailed). Part of Koppile (AGPL-3.0).

   The design is docs/settings/fps-overlay.html (and Wonderpark's runtime/host/perf_overlay.cpp): numbers here are its
   pixels. One thread of its own, below the game's priority, samples this PC every 250 ms and draws the card 8 times a
   second (Detailed) or 4 (Compact) with the menu's rasterizer (menu_draw_koppile.c); the picture goes into a strip of
   the menu's UI atlas and only that rectangle is uploaded (menu_koppile.c, ui.c). The present path only notes the time
   of each frame shown (kperf_present, a ring, no allocation).

     Compact   a dot and the frames shown a second: green at 95% of the target or more, yellow at 80%, red under
     Detailed  the same large, 1% and 0.1% lows over 10 s, the frame times of the last 2 s against the target, then
               KOPPILE: the game's logic rate (30 Hz with motion smoothing), and per tick of it the game's thread
               (Game), the GPU thread (Graphics) and the GPU's passes (GPU, Vulkan timestamps, gpuprof.c);
               THIS PC: CPU % (GetSystemTimes), GPU % and VRAM ("GPU Engine" and "GPU Process Memory" counters),
               RAM (GlobalMemoryStatusEx). No temperatures.

   The target is the Frame rate setting (30 while a movie plays). Settings: show_fps 0/1/2, overlay_corner 0-3 (top
   left, top right, bottom left, bottom right), overlay_size 75-150, overlay_opacity 40-100, overlay_screenshots 0/1. */
#include "rt.h"
#ifdef _WIN32
#include <windows.h>
#include <pdh.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menu_koppile.h"
#include "menu_draw_koppile.h"

volatile unsigned long long g_kmovie_ms;   /* when OpenH264 last decoded a frame (oh264_koppile.c): a movie is playing */

/* ------------------------------------------------------------ the frames shown */
#define PR_N 4096
static u64 g_pr[PR_N]; static volatile LONG g_prn;
void kperf_present(void){ LONG i=InterlockedIncrement(&g_prn)-1; g_pr[(u32)i&(PR_N-1)]=plat_ns(); }

/* ------------------------------------------------------------ settings */
static volatile int g_mode, g_corner=1, g_size=100, g_opac=90, g_shots;
static void read_settings(void){
  int m=kopt_i("show_fps",0); g_mode= m<0? 0 : m>2? 2 : m;
  int c=kopt_i("overlay_corner",1); g_corner= c<0||c>3? 1 : c;
  int s=kopt_i("overlay_size",100); g_size= s<75? 75 : s>150? 150 : s;
  int o=kopt_i("overlay_opacity",90); g_opac= o<40? 40 : o>100? 100 : o;
  g_shots=kopt_i("overlay_screenshots",0)!=0; }
/* F7 (backend_win32.c): Off, Compact, Detailed, Off; kept in Koppile.ini */
void kperf_cycle(void){ char b[4]; snprintf(b,sizeof b,"%d",(kopt_i("show_fps",0)+1)%3); kopt_set("show_fps",b); read_settings(); menu_dirty(); }
/* menu_koppile.c's overlay_draw, under ui_lock: where and how the card goes. s: the stage's scale */
int kperf_place(float s, float* sz, int* corner, float* alpha){ (void)s; if(!g_mode) return 0; *sz=g_size/100.f; *corner=g_corner; *alpha=g_opac/100.f; return 1; }

/* ------------------------------------------------------------ what is measured */
typedef struct {
  int fps, low1, low01, target, logic; float now_ms, even;   /* even: the slowest 1% of present intervals over 10 s, in target intervals */
  float game, gfx, gpu, budget; int have_gpu;
  float cpu, gpuu; int have_pc_gpu; double vram, vram_total, ram, ram_total;
  int ng; float g[512];
} Data;
static Data D;
#define HN 40
static float g_cpu_h[HN], g_gpu_h[HN]; static int g_hn;

static int target_rate(void){
  if(g_kmovie_ms && GetTickCount64()-g_kmovie_ms<500) return 30;
  extern int kip_target_fps(void); return kip_target_fps(); }   /* interp_koppile.c: the Frame rate setting, resolved */
static int cmp_u32(const void* a, const void* b){ u32 x=*(const u32*)a, y=*(const u32*)b; return x<y? 1 : x>y? -1 : 0; }
static void frames(void){
  static u32 iv[PR_N];
  u64 now=plat_ns(); LONG n=g_prn; int cnt1=0, ni=0, ng=0; u64 newest=0;
  for(LONG i=n-1; i>=1 && i>n-PR_N+1; i--){
    u64 t=g_pr[(u32)i&(PR_N-1)], p=g_pr[(u32)(i-1)&(PR_N-1)]; if(!t || !p || p>t) break;
    if(!newest) newest=t;
    if(now-t>10000000000ull) break;
    if(now-t<1000000000ull) cnt1++;
    u32 d=(u32)((t-p)/1000); iv[ni++]=d;
    if(newest-t<2000000000ull && ng<512) D.g[ng++]=d/1000.f; }
  D.fps=cnt1; D.target=target_rate();
  /* the graph oldest first */
  for(int i=0;i<ng/2;i++){ float t=D.g[i]; D.g[i]=D.g[ng-1-i]; D.g[ng-1-i]=t; } D.ng=ng; D.now_ms= ng? D.g[ng-1] : 0;
  { static u64 lg; if(getenv("SWR_PERF_DEBUG") && now-lg>5000000000ull && ng>8){ lg=now; LOG("perf: %d intervals in 2 s: %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f ms\n",ng,D.g[0],D.g[1],D.g[2],D.g[3],D.g[4],D.g[5],D.g[6],D.g[7]); } }
  if(ni){ qsort(iv,(size_t)ni,4,cmp_u32); u32 a=iv[(int)(ni*0.01)], b=iv[(int)(ni*0.001)]; D.low1= a? (int)(1e6/a+.5) : 0; D.low01= b? (int)(1e6/b+.5) : 0;
    D.even= D.target>0? a*D.target/1e6f : 0; }
  else { D.low1=D.low01=0; D.even=0; }
  if(D.low1>D.fps) D.low1=D.fps; if(D.low01>D.low1) D.low01=D.low1; }

/* per tick of the game's logic: the game's thread, the GPU thread and the GPU, from the last 250 ms */
static HANDLE g_gt, g_rt; static volatile DWORD g_gpu_tid;
static void gpu_tid_fn(void* a){ (void)a; g_gpu_tid=GetCurrentThreadId(); }
static u64 thread_ns(HANDLE h){ FILETIME c,e,k,u; if(!h || !GetThreadTimes(h,&c,&e,&k,&u)) return 0; return ((((u64)k.dwHighDateTime<<32)|k.dwLowDateTime)+(((u64)u.dwHighDateTime<<32)|u.dwLowDateTime))*100; }
static void ticks(void){
  extern volatile DWORD g_kperf_game_tid; extern int kip_gpu_post(void (*)(void*), void*); extern volatile u64 g_present_n;
  extern volatile int snxv_g_kperf_gpu; extern volatile u64 snxv_g_kperf_gpu_ns;
  static u64 hs[5][5]; static int hn; static int asked;   /* the last five samples (now and 1 s ago): time, ticks, game, GPU thread, GPU */
  if(!g_gt && g_kperf_game_tid) g_gt=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,g_kperf_game_tid);
  if(!g_gpu_tid && !asked) asked=kip_gpu_post(gpu_tid_fn,NULL);
  if(!g_rt && g_gpu_tid) g_rt=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,g_gpu_tid);
  snxv_g_kperf_gpu= g_mode==2;
  u64 now=plat_ns(), n=g_present_n, g=thread_ns(g_gt), r=thread_ns(g_rt), p=snxv_g_kperf_gpu_ns;
  if(hn==5){ memmove(hs[0],hs[1],sizeof hs[0]*4); hn=4; }
  hs[hn][0]=now; hs[hn][1]=n; hs[hn][2]=g; hs[hn][3]=r; hs[hn][4]=p; hn++;
  u64 t0=hs[0][0], n0=hs[0][1], g0=hs[0][2], r0=hs[0][3], p0=hs[0][4];
  if(hn>1 && n>n0){ double dn=(double)(n-n0);
    D.logic=(int)((n-n0)*1e9/(double)(now-t0)+.5);
    D.game= g0&&g? (float)((g-g0)/dn/1e6) : 0; D.gfx= r0&&r? (float)((r-r0)/dn/1e6) : 0;
    D.have_gpu= p>p0; D.gpu= (float)((p-p0)/dn/1e6); }
  else if(hn>1) D.logic=0;
  extern int g_kframe_mode, g_fps_mode; D.budget= g_kframe_mode==2? 1000.f/g_fps_mode : 1000.f/30; }

/* this PC: the counters from pdh.dll, loaded when the overlay first needs them */
typedef PDH_STATUS (WINAPI *PFN_Open)(LPCWSTR, DWORD_PTR, PDH_HQUERY*);
typedef PDH_STATUS (WINAPI *PFN_Add)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER*);
typedef PDH_STATUS (WINAPI *PFN_Collect)(PDH_HQUERY);
typedef PDH_STATUS (WINAPI *PFN_Array)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
static PFN_Collect p_collect; static PFN_Array p_array; static PDH_HQUERY g_q; static PDH_HCOUNTER g_cgpu, g_cvram;
static void pdh_open(void){
  static int tried; if(tried) return; tried=1;
  HMODULE h=LoadLibraryA("pdh.dll"); if(!h) return;
  PFN_Open o=(PFN_Open)GetProcAddress(h,"PdhOpenQueryW"); PFN_Add a=(PFN_Add)GetProcAddress(h,"PdhAddEnglishCounterW");
  p_collect=(PFN_Collect)GetProcAddress(h,"PdhCollectQueryData"); p_array=(PFN_Array)GetProcAddress(h,"PdhGetFormattedCounterArrayW");
  if(!o||!a||!p_collect||!p_array || o(NULL,0,&g_q)!=ERROR_SUCCESS){ g_q=NULL; return; }
  if(a(g_q,L"\\GPU Engine(*engtype_3D)\\Utilization Percentage",0,&g_cgpu)!=ERROR_SUCCESS) g_cgpu=NULL;
  wchar_t path[160]; swprintf(path,160,L"\\GPU Process Memory(pid_%lu*)\\Dedicated Usage",(unsigned long)GetCurrentProcessId());
  if(a(g_q,path,0,&g_cvram)!=ERROR_SUCCESS) g_cvram=NULL;
  p_collect(g_q); }
/* a counter's instances; for the GPU, summed by graphics card (luid) and the busiest card taken */
static double pdh_value(PDH_HCOUNTER c, int by_card){
  static BYTE buf[256*1024]; DWORD bytes=sizeof buf, n=0;
  if(!c || p_array(c,PDH_FMT_DOUBLE,&bytes,&n,(PPDH_FMT_COUNTERVALUE_ITEM_W)buf)!=ERROR_SUCCESS) return -1;
  PPDH_FMT_COUNTERVALUE_ITEM_W it=(PPDH_FMT_COUNTERVALUE_ITEM_W)buf; double sum=0, best=0;
  if(!by_card){ for(DWORD i=0;i<n;i++) if(it[i].FmtValue.CStatus==ERROR_SUCCESS) sum+=it[i].FmtValue.doubleValue; return sum; }
  for(DWORD i=0;i<n;i++){ const wchar_t* l=wcsstr(it[i].szName,L"luid_"); if(!l) continue; double s=0;
    for(DWORD j=0;j<n;j++){ const wchar_t* m=wcsstr(it[j].szName,L"luid_"); if(m && !wcsncmp(l,m,29) && it[j].FmtValue.CStatus==ERROR_SUCCESS) s+=it[j].FmtValue.doubleValue; }
    if(s>best) best=s; }
  return best>100? 100 : best; }
static void this_pc(void){
  static u64 li, lk, lu; FILETIME i,k,u;
  if(GetSystemTimes(&i,&k,&u)){ u64 I=((u64)i.dwHighDateTime<<32)|i.dwLowDateTime, K=((u64)k.dwHighDateTime<<32)|k.dwLowDateTime, U=((u64)u.dwHighDateTime<<32)|u.dwLowDateTime;
    if(lk){ u64 tot=(K-lk)+(U-lu), idle=I-li; D.cpu= tot? (float)(100.0*(double)(tot-idle)/(double)tot) : 0; } li=I; lk=K; lu=U; }
  pdh_open();
  if(g_q && p_collect(g_q)==ERROR_SUCCESS){ double g=pdh_value(g_cgpu,1), v=pdh_value(g_cvram,0); D.have_pc_gpu= g>=0; D.gpuu= g<0? 0 : (float)g; D.vram= v<0? 0 : v; }
  { extern u64 snxv_kip_vram_total(void); static u64 vt; if(!vt) vt=snxv_kip_vram_total(); D.vram_total=(double)vt; }
  MEMORYSTATUSEX ms; ms.dwLength=sizeof ms; if(GlobalMemoryStatusEx(&ms)){ D.ram_total=(double)ms.ullTotalPhys; D.ram=(double)(ms.ullTotalPhys-ms.ullAvailPhys); }
  if(g_hn==HN){ memmove(g_cpu_h,g_cpu_h+1,(HN-1)*sizeof(float)); memmove(g_gpu_h,g_gpu_h+1,(HN-1)*sizeof(float)); g_hn--; }
  g_cpu_h[g_hn]=D.cpu; g_gpu_h[g_hn]=D.gpuu; g_hn++; }

/* ------------------------------------------------------------ the card */
static Col AC, ACD, TXT, SOFT, GOOD, WARNC, BAD;
static Col hexc(unsigned v){ return col_hex(v,1); }
static void colors(void){
  const char* a=kopt("accent","#3ad8ff"); if(*a=='#') a++; AC=col_hex((unsigned)strtoul(a,NULL,16)&0xFFFFFF,1);
  Col z={0,0,0,0}; ACD=col_mix(AC,z,.30f); TXT=hexc(0xeaf6ff); SOFT=hexc(0x9fb8cc); GOOD=hexc(0x4ee08a); WARNC=hexc(0xffd24a); BAD=hexc(0xff5a5a); }
static Col status(int fps, int tgt){ float r= tgt? (float)fps/tgt : 1; return r>=.95f? GOOD : r>=.8f? WARNC : BAD; }
#define M 24.f   /* room around the card for its shadow and glow */

/* the pixel is inside the card (stage pixels, the card at M,M) */
static int inside(float x, float y, float w, float h){
  x-=M; y-=M; if(x<0||y<0||x>=w||y>=h) return 0; float r=14, cx= x<r? r : x>w-r? w-r : x, cy= y<r? r : y>h-r? h-r : y;
  return (x-cx)*(x-cx)+(y-cy)*(y-cy)<=r*r; }
static void over(u32* d, Col c, float a){   /* premultiplied, R lowest */
  float r=(*d&255)/255.f, g=(*d>>8&255)/255.f, b=(*d>>16&255)/255.f, da=(*d>>24)/255.f, ia=1-a;
  r=c.r*a+r*ia; g=c.g*a+g*ia; b=c.b*a+b*ia; da=a+da*ia;
  *d=(u32)(r*255+.5f)|(u32)(g*255+.5f)<<8|(u32)(b*255+.5f)<<16|(u32)(da*255+.5f)<<24; }
/* the faint grid (under the contents) or the scanlines (over them), inside the card only */
static void texture(Cv* c, float w, float h, int scan){
  int x1=(int)((M+w)*c->k)+1, y1=(int)((M+h)*c->k)+1; if(x1>c->W) x1=c->W; if(y1>c->H) y1=c->H; Col black={0,0,0,1};
  for(int py=(int)(M*c->k); py<y1; py++){ float sy=py/c->k, ly=sy-M;
    for(int px=(int)(M*c->k); px<x1; px++){ float sx=px/c->k; if(!inside(sx,sy,w,h)) continue; u32* d=c->px+(size_t)py*c->stride+px;
      if(scan){ if(fmodf(ly,3)<1) over(d,black,.14f); }
      else { float lx=sx-M; if(fmodf(lx,14)<1 || fmodf(ly,14)<1) over(d,AC,.3f*.18f); } } } }
static void card_back(Cv* c, float w, float h){
  cv_shadow(c,M,M,w,h,rrad(14),0,6,18,col_hex(0,.45f)); cv_glow(c,M,M,w,h,rrad(14),10,ACD);
  cv_rr(c,M,M,w,h,rrad(14),solid(col_a(hexc(0x081226),.88f))); texture(c,w,h,0); }
static void card_front(Cv* c, float w, float h){ cv_ring(c,M,M,w,h,rrad(14),2,AC); texture(c,w,h,1); }
static Col nog(void){ Col z={0,0,0,0}; return z; }
static void bar(Cv* c, float x, float y, float w, float f, Col col){
  if(f<0) f=0; if(f>1) f=1; cv_rr(c,x,y-3.5f,w,7,rrad(3.5f),solid(col_hex(0xffffff,.08f)));
  if(f*w>=1){ cv_glow(c,x,y-3.5f,f*w,7,rrad(3.5f),6,col_a(col,.7f)); cv_rr(c,x,y-3.5f,f*w,7,rrad(3.5f),solid(col)); } }
static void spark(Cv* c, float x, float y, float w, const float* v, int n, Col col){
  if(n<2) return; float h=16, top=y-8;
  for(int i=1;i<n;i++){ float x0=x+(HN-n+i-1)*w/(HN-1), x1=x+(HN-n+i)*w/(HN-1), y0=top+h-v[i-1]/100*h, y1=top+h-v[i]/100*h; cv_line(c,x0,y0,x1,y1,1.6f,col); } }
static void row(Cv* c, float y, const char* k, const char* v, Col vc){
  cv_text(c,F_BODY,12.5f,k,M+12,y,0,SOFT,0,nog(),0); cv_text(c,F_HEAD,14,v,M+248,y,2,vc,0,nog(),0); }
static void section(Cv* c, float y, const char* t){
  float w=cv_text(c,F_BODY,10,t,M+12,y,0,AC,1.5f,nog(),0); cv_rr(c,M+12+w+8,y-.5f,248-(12+w+8),1,rrad(0),solid(ACD)); }

/* Compact: the dot, the number, FPS. Returns the card's size */
static void compact(Cv* c, float* cw, float* ch){
  char b[16]; snprintf(b,sizeof b,"%d",D.fps); Col st=status(D.fps,D.target);
  float nw=cv_text_w(F_HEAD,26,b,0,c->k); if(nw<40) nw=40; float uw=cv_text_w(F_HEAD,13,"FPS",1,c->k);
  float w=11+11+9+nw+9+uw+14, h=38; *cw=w; *ch=h;
  card_back(c,w,h);
  float cy=M+h/2; cv_glow(c,M+11,cy-5.5f,11,11,rrad(5.5f),8,st); cv_rr(c,M+11,cy-5.5f,11,11,rrad(5.5f),solid(st));
  cv_text(c,F_HEAD,26,b,M+11+11+9+nw,cy,2,st,0,col_a(st,.5f),8);
  cv_text(c,F_HEAD,13,"FPS",M+11+11+9+nw+9,cy+3,0,SOFT,1,nog(),0);
  card_front(c,w,h); }

/* Detailed: 260 wide */
static void detailed(Cv* c, float* cw, float* ch){
  const float w=260, h=382; *cw=w; *ch=h; char b[32];
  Col st=status(D.fps,D.target); card_back(c,w,h);
  /* the top: the rate, its lows */
  snprintf(b,sizeof b,"%d",D.fps); float nw=cv_text(c,F_HEAD,44,b,M+12,M+32,0,st,0,col_a(st,.5f),8);
  cv_text(c,F_HEAD,13,"FPS",M+12+nw+8,M+43,0,SOFT,1,nog(),0);
  char l1[16], l2[16]; snprintf(l1,sizeof l1,"%d",D.low1); snprintf(l2,sizeof l2,"%d",D.low01);
  float vw=fmaxf(cv_text_w(F_HEAD,14,l1,0,c->k),cv_text_w(F_HEAD,14,l2,0,c->k)), rx=M+248;
  cv_text(c,F_HEAD,14,l1,rx,M+26,2,TXT,0,nog(),0); cv_text(c,F_HEAD,14,l2,rx,M+44,2,TXT,0,nog(),0);
  cv_text(c,F_BODY,11.5f,"1% low",rx-vw-8,M+26,2,SOFT,0,nog(),0); cv_text(c,F_BODY,11.5f,"0.1% low",rx-vw-8,M+44,2,SOFT,0,nog(),0);
  /* the frame times of the last 2 s, the target dashed */
  float gx=M+12, gy=M+62, gw=236, gh=56, mx=1000.f/(D.target>0? D.target : 30)*2.2f;
  cv_rr(c,gx,gy,gw,gh,rrad(8),solid(col_hex(0,.3f))); cv_ring(c,gx,gy,gw,gh,rrad(8),1,ACD);
  cv_text(c,F_BODY,10,"FRAME TIME",gx+7,gy+10,0,SOFT,.6f,nog(),0);
  snprintf(b,sizeof b,"%.1f ms",D.now_ms); cv_text(c,F_BODY,10.5f,b,gx+gw-7,gy+10,2,TXT,0,nog(),0);
  float ty=gy+gh-(1000.f/D.target)/mx*(gh-13)-2; for(float x=gx+2;x<gx+gw-2;x+=6) cv_line(c,x,ty,fminf(x+3,gx+gw-2),ty,1,col_a(AC,.7f));
  for(int i=1;i<D.ng;i++){ float x0=gx+(i-1)*gw/(D.ng-1), x1=gx+i*gw/(D.ng-1), y0=gy+gh-fminf(D.g[i-1],mx)/mx*(gh-13)-2, y1=gy+gh-fminf(D.g[i],mx)/mx*(gh-13)-2; cv_line(c,x0,y0,x1,y1,1.2f,st); }
  /* Koppile's own: the logic rate, then per tick of it */
  float y=M+134; section(c,y,"KOPPILE"); y+=24;
  float bx=M+82, bw=102, tb=D.budget;
  snprintf(b,sizeof b,"%d Hz",D.logic); row(c,y,"Logic",b,TXT); bar(c,bx,y,bw,D.logic/(1000.f/tb),GOOD); y+=22;
  snprintf(b,sizeof b,"%.1f ms",D.game); row(c,y,"Game",b,TXT); bar(c,bx,y,bw,D.game/tb,hexc(0xf7b45c)); y+=22;
  snprintf(b,sizeof b,"%.1f ms",D.gfx); row(c,y,"Graphics",b,TXT); bar(c,bx,y,bw,D.gfx/tb,hexc(0xb596f0)); y+=22;
  if(D.have_gpu) snprintf(b,sizeof b,"%.1f ms",D.gpu); else snprintf(b,sizeof b,"-");
  row(c,y,"GPU",b,TXT); bar(c,bx,y,bw,D.gpu/tb,hexc(0x7fd3e0)); y+=22;
  /* pacing: 1.0x is perfectly even; green under 1.25x, yellow under 1.5x */
  { Col pc= D.even<1.25f? GOOD : D.even<1.5f? WARNC : BAD; if(D.even>0) snprintf(b,sizeof b,"%.2fx",D.even); else snprintf(b,sizeof b,"-");
    row(c,y,"Pacing",b,pc); bar(c,bx,y,bw,D.even>0? 1/D.even : 0,pc); }
  /* this PC */
  y+=28; section(c,y,"THIS PC"); y+=24;
  snprintf(b,sizeof b,"%.0f%%",D.cpu); row(c,y,"CPU",b,TXT); spark(c,bx,y,bw,g_cpu_h,g_hn,hexc(0xf7b45c)); y+=22;
  if(D.have_pc_gpu) snprintf(b,sizeof b,"%.0f%%",D.gpuu); else snprintf(b,sizeof b,"-");
  row(c,y,"GPU",b,TXT); spark(c,bx,y,bw,g_gpu_h,g_hn,hexc(0x7fd3e0)); y+=22;
  snprintf(b,sizeof b,"%.1f GB",D.vram/1073741824.0); row(c,y,"VRAM",b,TXT); bar(c,bx,y,bw,D.vram_total>0? (float)(D.vram/D.vram_total) : 0,hexc(0x9fd36a)); y+=22;
  snprintf(b,sizeof b,"%.1f GB",D.ram/1073741824.0); row(c,y,"RAM",b,TXT); bar(c,bx,y,bw,D.ram_total>0? (float)(D.ram/D.ram_total) : 0,hexc(0xe6a0d8));
  card_front(c,w,h); }

/* ------------------------------------------------------------ the thread */
#define PIC_MAX (1400*1400)
static u32* g_pic; static int g_pw, g_ph; static float g_pps; static SRWLOCK g_piclk=SRWLOCK_INIT;
static char g_shot_path[300]; static volatile LONG g_shot_req;
static void shot_overlay(const char* path);

static void draw(void){
  extern float menu_perf_max_scale(void); extern void menu_win_size(int*, int*);
  int ww=0, wh=0; menu_win_size(&ww,&wh);
  float s= ww&&wh? fminf(ww/1280.f,wh/720.f) : 1, ps=s*g_size/100.f, mx=menu_perf_max_scale(); if(ps>mx) ps=mx; if(ps<.5f) ps=.5f;
  colors();
  /* the card's size first (a scratch canvas would cost a second draw: the sizes are known) */
  float cw=260, ch=382;
  if(g_mode==1){ char b[16]; snprintf(b,sizeof b,"%d",D.fps); float nw=cv_text_w(F_HEAD,26,b,0,ps); if(nw<40) nw=40; cw=11+11+9+nw+9+cv_text_w(F_HEAD,13,"FPS",1,ps)+14; ch=38; }
  int W=(int)ceilf((cw+2*M)*ps), H=(int)ceilf((ch+2*M)*ps); if((size_t)W*H>PIC_MAX) return;
  static u32* buf; if(!buf) buf=malloc((size_t)PIC_MAX*4); if(!buf) return;
  memset(buf,0,(size_t)W*H*4); Cv c; cv_init(&c,buf,W,H,W,ps,0,0);
  float w,h; if(g_mode==1) compact(&c,&w,&h); else detailed(&c,&w,&h);
  extern void menu_perf_put(const u32*, int, int, float); menu_perf_put(buf,W,H,ps);
  AcquireSRWLockExclusive(&g_piclk); if(!g_pic) g_pic=malloc((size_t)PIC_MAX*4); if(g_pic){ memcpy(g_pic,buf,(size_t)W*H*4); g_pw=W; g_ph=H; g_pps=ps; } ReleaseSRWLockExclusive(&g_piclk); }

static DWORD WINAPI perf_thread(void* p){ (void)p;
  SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);   /* never takes a core from the game */
  u64 last_pc=0;
  for(;;){
    read_settings();
    if(g_shot_req){ char path[300]; memcpy(path,g_shot_path,sizeof path); InterlockedExchange(&g_shot_req,0); shot_overlay(path); }
    if(!g_mode){ extern volatile int snxv_g_kperf_gpu; snxv_g_kperf_gpu=0; Sleep(250); continue; }
    if(kmenu_open()){ Sleep(125); continue; }   /* hidden under the F1 menu: nothing to draw */
    u64 now=plat_ns();
    if(now-last_pc>=250000000ull){ last_pc=now; ticks(); if(g_mode==2) this_pc(); }
    frames(); draw();
    Sleep(g_mode==2? 125 : 250); }
  return 0; }
/* KOPPILE_TRACE=perf (a comma list; "perf" turns this on): every 120 presents, how fast the game runs against the wall
   clock. Game time two ways: the game's ticks / 30, and its own clock (GameTimerMgr: the elapsed fraction +68 of a length
   in minutes +228; a mission's timer, or the day in Story), which stops while the game is paused. The captains' fastest
   ground speed in units a second of wall time (160 walking at 30 FPS). Present evenness: the 99th percentile of the
   span's present intervals against the target's. Totals since the start only count spans where the clock ran from
   start to end, so pauses and loads don't count against it. */
static float trace_rf(u32 a){ float f; memcpy(&f,GP(a),4); return f; }
static int cmp_u32a(const void* a, const void* b){ u32 x=*(const u32*)a, y=*(const u32*)b; return x<y? -1 : x>y; }
static DWORD WINAPI trace_thread(void* p){ (void)p;
  SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
  extern volatile u64 g_present_n; extern u32 game_timer_mgr(u32); extern u32 game_base(void); extern int kip_target_fps(void); extern int captains_xz(float*,int);
  u64 t=plat_ns(), n=g_present_n; LONG f=g_prn; u32 obj=0; double gs=-1, run_wall=0, run_game=0, run_ticks=0; int ran=0;
  float cxz[16]; int nc=0; static u32 iv[256];
  for(;;){
    while(g_prn-f<120 && plat_ns()-t<10000000000ull) Sleep(20);   /* 120 presents, or 10 s while nothing is shown */
    u64 t1=plat_ns(), n1=g_present_n; LONG f1=g_prn; double dt=(t1-t)/1e9, ticks=(double)(n1-n);
    double gs1=-1; u32 base=game_base(), o= base? game_timer_mgr(base) : 0;
    if(o){ float fr=trace_rf(o+68), len=trace_rf(o+228); if(fr>=0 && fr<=1.5f && len>0 && len<1e6f) gs1=(double)fr*len*60.0; }
    double dg= (o && o==obj && gs>=0 && gs1>=0)? gs1-gs : -1;
    if(dg>0.01 && ran){ run_wall+=dt; run_game+=dg; run_ticks+=ticks; }   /* the span before ran too: the clock ran all through this one */
    ran= dg>0.01;
    /* the captains' fastest ground speed over the span */
    float c1[16]; int n1c= base? captains_xz(c1,8) : 0; double sp=-1;
    if(n1c && n1c==nc) for(int i=0;i<nc;i++){ double dx=c1[2*i]-cxz[2*i], dz=c1[2*i+1]-cxz[2*i+1], v=sqrt(dx*dx+dz*dz)/dt; if(v<5000 && v>sp) sp=v; }
    memcpy(cxz,c1,sizeof c1); nc=n1c;
    /* present intervals over the span */
    int ni=0; LONG lo= f1-(LONG)(sizeof iv/sizeof *iv)>f? f1-(LONG)(sizeof iv/sizeof *iv) : f; for(LONG i=lo+1;i<f1;i++){ u64 a=g_pr[(u32)(i-1)&(PR_N-1)], b=g_pr[(u32)i&(PR_N-1)]; if(b>a && b-a<1000000000ull) iv[ni++]=(u32)((b-a)/1000); }
    double p50=0, p99=0; if(ni>4){ qsort(iv,ni,sizeof *iv,cmp_u32a); p50=iv[ni/2]/1000.0; p99=iv[(int)(ni*0.99)<ni? (int)(ni*0.99) : ni-1]/1000.0; }
    int tg=kip_target_fps(); double tgt_ms= tg>0? 1000.0/tg : 0;
    char b[160], c[96], e[128];
    if(dg>=0) snprintf(b,sizeof b,"game clock %.2f s (x%.3f)",dg,dg/dt); else snprintf(b,sizeof b,"game clock not running or not found");
    if(sp>=0) snprintf(c,sizeof c,"captain %.0f units/s",sp); else snprintf(c,sizeof c,"captain not found");
    if(ni>4) snprintf(e,sizeof e,"presents every %.2f ms (99%% under %.2f, %.2fx the target's %.2f)",p50,p99,tgt_ms>0? p99/tgt_ms : 0.0,tgt_ms); else snprintf(e,sizeof e,"no presents");
    LOG("perf: %.2f s: %.1f FPS (target %d), %.1f game ticks a second (x%.3f by ticks); %s; %s; %s; since the start, while the clock ran: %.1f s of game clock in %.1f s (x%.4f), by ticks x%.4f\n",
        dt,(f1-f)/dt,tg,ticks/dt,ticks/30.0/dt,b,c,e,run_game,run_wall,run_wall>0? run_game/run_wall : 0.0,run_wall>0? run_ticks/30.0/run_wall : 0.0);
    t=t1; n=n1; f=f1; obj=o; gs=gs1; }
  return 0; }
static void trace_start(void){ static int on; const char* e=getenv("KOPPILE_TRACE"); if(on || !e || !strstr(e,"perf")) return; on=1;
  HANDLE h=CreateThread(NULL,64u<<10,trace_thread,NULL,0,NULL); if(h) CloseHandle(h); LOG("perf: speed trace on (KOPPILE_TRACE=perf)\n"); }
void kperf_start(void){ static int started; if(started) return; started=1; trace_start(); HANDLE t=CreateThread(NULL,256u<<10,perf_thread,NULL,0,NULL); if(t) CloseHandle(t); }

/* ------------------------------------------------------------ screenshots */
/* F3 (backend_win32.c): with "Include overlay in screenshots" on, the card goes onto path.ppm too (on this thread) */
void kperf_screenshot(const char* path){
  if(!g_shots || !g_mode || kmenu_open()) return; snprintf(g_shot_path,sizeof g_shot_path,"%s.ppm",path); InterlockedExchange(&g_shot_req,1); }
static void shot_overlay(const char* path){
  FILE* f=fopen(path,"rb"); if(!f) return; int iw=0, ih=0, mv=0;
  if(fscanf(f,"P6 %d %d %d",&iw,&ih,&mv)!=3 || iw<=0 || ih<=0 || mv!=255){ fclose(f); return; } fgetc(f);
  u8* px=malloc((size_t)iw*ih*3); if(!px){ fclose(f); return; } size_t got=fread(px,1,(size_t)iw*ih*3,f); fclose(f); if(got!=(size_t)iw*ih*3){ free(px); return; }
  AcquireSRWLockExclusive(&g_piclk);
  if(g_pic && g_pw && g_pps>0){
    float s=fminf(iw/1280.f,ih/720.f), sz=g_size/100.f, f2=s*sz/g_pps, w=g_pw*f2, h=g_ph*f2, m=(16-M)*s*sz, ox=(iw-1280*s)/2, oy=(ih-720*s)/2, a=g_opac/100.f;
    float x0= g_corner&1? ox+1280*s-w-m : ox+m, y0= g_corner&2? oy+720*s-h-m : oy+m;
    for(int y=0;y<ih;y++){ float v=(y+.5f-y0)/f2; if(v<0||v>=g_ph) continue;
      for(int x=0;x<iw;x++){ float u=(x+.5f-x0)/f2; if(u<0||u>=g_pw) continue; u32 q=g_pic[(size_t)(int)v*g_pw+(int)u]; float qa=(q>>24)/255.f*a; if(qa<=0) continue;
        u8* d=px+((size_t)y*iw+x)*3; for(int k=0;k<3;k++){ float sv=(q>>(8*k)&255)*a; d[k]=(u8)fminf(255,sv+d[k]*(1-qa)+.5f); } } } }
  ReleaseSRWLockExclusive(&g_piclk);
  f=fopen(path,"wb"); if(f){ fprintf(f,"P6\n%d %d\n255\n",iw,ih); fwrite(px,1,(size_t)iw*ih*3,f); fclose(f); }
  free(px); }
#else
volatile unsigned long long g_kmovie_ms;
void kperf_present(void){}
void kperf_cycle(void){}
int kperf_place(float s, float* sz, int* corner, float* alpha){ (void)s; (void)sz; (void)corner; (void)alpha; return 0; }
void kperf_start(void){}
void kperf_screenshot(const char* path){ (void)path; }
#endif
