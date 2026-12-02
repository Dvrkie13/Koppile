/* Koppile, 60 FPS: the game's named tuning values that count 30 FPS frames (waits, cooldowns, timers) are multiplied, so
   they last as long at 60. Part of Koppile (AGPL-3.0).

   The game builds each named value with one constructor (main+109A8: object in r0). The recompiler calls swr_khook there
   (a32.py KHOOK); this file notes the objects and a background thread multiplies the integer ones whose names say they
   count frames. Creature data files overwrite some values after construction, so it keeps looking: a value that isn't the
   one written last is a new one. On with "frames 2" in a patch group; off, the hook is never set.
   Object layout (docs/research.md): name +0x34 and +0x3C, pointer to itself +0x48, value/min/max +0x54/+0x58/+0x5C */
#include "rt.h"
#include <string.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>

#define FR_MAX 65536
static volatile u32 g_fr_obj[FR_MAX]; static volatile LONG g_fr_n;   /* objects as constructed, not yet looked at */
typedef struct { u32 obj, name, wrote; int age, kind; } FrVal;   /* kind 0 a frame count, 1/2 a camera "coefficient"/"coefficient2" */
static FrVal* g_fv; static int g_nfv, g_fvcap;
static int g_fr_mul; static u32 g_fr_base; static int g_fr_total;

static void __attribute__((noinline)) fr_hook(CPU* c){
  LONG i=InterlockedIncrement(&g_fr_n)-1; g_fr_obj[i&(FR_MAX-1)]=(u32)c->x[0];
  extern void game_param_note(u32); game_param_note((u32)c->x[0]); }   /* the settings menu's rules (game_koppile.c) */

/* the integer classes. 0x15878AC holds few values (mWaitFrmMin/Max(Full), creatures' rests between moves; mFrmLive) */
static int is_int_vt(u32 vt){ u32 o=vt-g_fr_base; return o==0x15863C8u || o==0x1586400u || o==0x1586470u || o==0x15878ACu; }

/* names that count frames. not: movie lengths, and frame numbers inside an animation (those are compared with the
   animation's own position, which already advances at the right speed) */
static int counts_frames(const char* s){
  static const char* const no[]={"mOpenOpDeluxeFrame","mCloseOpDeluxeFrame","mTransToMovieTime","mRvrFrm","mEyeFrm","mBlinkStartFrm","mFrmStartSE","Ratio","TimeLimit","debug","Debug"};
  for(size_t i=0;i<sizeof no/sizeof no[0];i++) if(strstr(s,no[i])) return 0;
  return strstr(s,"Frm") || strstr(s,"Frame") || strstr(s,"frame") || strstr(s,"Time") || strstr(s,"WaitCount"); }

static int fr_name(u32 a, char* out, int cap){
  if(a<0x08000000u || a>=0x10000000u) return 0;
  int n=0; for(;n<cap-1;n++){ char ch=*(char*)GP(a+n); if(!ch) break; if(ch<32||ch>126) return 0; out[n]=ch; }
  out[n]=0; return n>=2; }

static int readable(u32 a){ MemBlock mb; mem_query(a,&mb); return mb.size && mb.state!=MS_FREE && mb.state!=MS_IO && a+0x60<=mb.addr+mb.size; }

/* the camera's smoothing (docs/research.md): each interpolation in the camera's settings is a group of named values,
   "type" then "coefficient", "coefficient2", "coefficient3" (main+9E6D50 copies them into the interpolator, main+9E68EC
   and main+9E5F7C step it once a frame). Type 2 moves a fraction of the way to the target each frame (coefficient and
   coefficient2 are those fractions); type 3 turns with an acceleration a frame (coefficient) up to a fraction of what's
   left (coefficient2). The right stick sets the target half a radian ahead each frame, so its turn speed is that fraction
   times half a radian a frame: 2x at 60, 4x at 120. Type 2's coefficient is divided by mul (exact for a target that moves
   every frame, like the stick's; a still target is reached within 2%), other fractions become the same fraction per 1/30 s
   (1 stays 1: at once), accelerations / mul^2. Measured: the stick's turn within 2% of 30 FPS at 60 and 120 */
#define FR_VT_FLOAT 0x15878E4u   /* class tables (relative to main) of a float named value and of the "type" one */
#define FR_VT_TYPE  0x16C4D58u
static float fr_ratio(float v){ return (v>0 && v<1)? 1.0f-powf(1.0f-v,1.0f/(float)g_fr_mul) : v; }
static int g_fr_cam;
static int fr_coef(FrVal* fv){ u32 o=fv->obj, t=o-(fv->kind==1? 0x58u : 0xB8u); char s[8];   /* the "type" object before it */
  if(gr32(o)-g_fr_base!=FR_VT_FLOAT || !readable(t) || gr32(t+0x48)!=t || gr32(t)-g_fr_base!=FR_VT_TYPE || !fr_name(gr32(t+0x34),s,sizeof s) || strcmp(s,"type")) return 0;
  u32 ty=gr32(t+0x54), w0=gr32(o+0x54); if(w0==fv->wrote || (ty!=2 && ty!=3)) return 0;
  float v; memcpy(&v,&w0,4);
  if(fv->kind==2) v=fr_ratio(v); else if(ty==3) v/=(float)(g_fr_mul*g_fr_mul); else if(v>0 && v<1) v/=(float)g_fr_mul;
  memcpy(GP(o+0x54),&v,4); memcpy(&fv->wrote,&v,4); g_fr_cam++; return 1; }

static void fr_scan(void){
  static LONG done;
  LONG n=g_fr_n; if(n-done>FR_MAX) done=n-FR_MAX;
  /* new objects: wait until the constructor is through (its own pointer and names are in place), at most a few rounds */
  static int waited;
  for(; done<n; done++){
    u32 o=g_fr_obj[done&(FR_MAX-1)]; if(!o || (o&3) || !readable(o)) continue;
    if(gr32(o+0x48)!=o){ if(waited++<3) break; waited=0; continue; }   /* still being built (next round), or gone again */
    waited=0;
    char s[80]; u32 nm=gr32(o+0x34); if(gr32(o+0x3C)!=nm || !fr_name(nm,s,sizeof s)) continue;
    int kind= !strcmp(s,"coefficient")? 1 : !strcmp(s,"coefficient2")? 2 : 0;
    if(!kind && !counts_frames(s)) continue;
    int k; for(k=0;k<g_nfv;k++) if(g_fv[k].obj==o) break;
    if(k==g_nfv){ if(g_nfv==g_fvcap){ int nc=g_fvcap? g_fvcap*2 : 1024; FrVal* p=realloc(g_fv,nc*sizeof *p); if(!p) return; g_fv=p; g_fvcap=nc; } g_nfv++; }
    g_fv[k].obj=o; g_fv[k].name=nm; g_fv[k].wrote=0; g_fv[k].age=0; g_fv[k].kind=kind; }
  for(int k=0;k<g_nfv;k++){ u32 o=g_fv[k].obj;
    if(!readable(o) || gr32(o+0x48)!=o || gr32(o+0x34)!=g_fv[k].name){ g_fv[k--]=g_fv[--g_nfv]; continue; }   /* freed or reused */
    if(g_fv[k].age<20){ g_fv[k].age++; continue; }   /* a second: a data file may still overwrite the default, and could write just the value we'd have made of it */
    if(g_fv[k].kind){ fr_coef(&g_fv[k]); continue; }
    if(!is_int_vt(gr32(o))) continue;
    i32 v=(i32)gr32(o+0x54); if(v<=0 || v>20000 || (u32)v==g_fv[k].wrote) continue;
    u32 w=(u32)(v*g_fr_mul); memcpy(GP(o+0x54),&w,4); g_fv[k].wrote=w; g_fr_total++; } }

static void anim_hook(void);
static DWORD WINAPI fr_thread(void* p){ (void)p; int said=0;
  for(int i=0;;i++){ Sleep(50); anim_hook(); fr_scan();
    if(g_fr_total+g_fr_cam!=said && i%200==0){ said=g_fr_total+g_fr_cam; LOG("frames: %d named values seen, %d held, %d frame counts multiplied and %d camera smoothing values converted so far\n",(int)g_fr_n,g_nfv,g_fr_total,g_fr_cam); } }
  return 0; }

/* the frame controller of the game's other animations (main+FCC380: frame += rate x step). The UI layouts' own call
   (main+E2DEB8) passes 1.0, which patches/fps60.txt scales; eight class tables call it with a step their owners pass down,
   one 30 FPS frame each, so those animations ran 2x at 60 and 4x at 120. Calls through a class table come through the
   dispatch table: the step is scaled there; the layouts' direct call doesn't pass here. */
static GuestFn g_anim_f; static float g_anim_k=1;
static float g_anim_seen[8]; static volatile int g_anim_ns;   /* each different step a caller passes is logged once (all 1.0 so far) */
static void anim_wrap(CPU* RESTRICT c, u64 e){ float s=c->v[0].f[0]; int n=g_anim_ns, k;
  for(k=0;k<n;k++) if(g_anim_seen[k]==s) break;
  if(k==n && n<8){ g_anim_seen[n]=s; g_anim_ns=n+1; LOG("frames: a step of %g passed to the animation controller\n",s); }
  c->v[0].f[0]=s*g_anim_k; g_anim_f(c,e); }
static void anim_hook(void){
  extern u64 g_code_lo, g_code_hi; u64 f=(u64)g_fr_base+0xFCC380u; if(g_anim_f || !g_disp || f<g_code_lo || f>=g_code_hi) return;
  GuestFn* d=&g_disp[(f-g_code_lo)/4]; if(!*d || *d==anim_wrap) return;
  if(gr32((u32)f)!=0xE92D4010u){ LOG("frames: animation controller not found (%08x), left as it is\n",gr32((u32)f)); g_anim_f=*d; return; }   /* push {r4, lr} */
  g_anim_k=1.0f/(float)g_fr_mul; g_anim_f=*d; *d=anim_wrap; LOG("frames: animations through class tables step 1/%d\n",g_fr_mul); }

static int hook_set(void){ extern char g_exename[];
  char dll[400]; snprintf(dll,sizeof dll,"%s_code.dll",g_exename);
  HMODULE h=GetModuleHandleA(dll); void (**hook)(CPU*)= h? (void(**)(CPU*))(void*)GetProcAddress(h,"swr_khook") : NULL;
  if(!hook){ LOG("frames: %s has no swr_khook (recompiled before it existed): frame counts and the menu's game options stay as they are\n",dll); return 0; }
  *hook=fr_hook; return 1; }
/* called when main is loaded, at any frame rate */
void koppile_hook_start(u64 base){ extern void game_start(u64); if(hook_set()) game_start(base); }
void koppile_frames_start(int mul, u64 base){
  static int on; if(on || mul<2 || !hook_set()) return;
  on=1; g_fr_mul=mul; g_fr_base=(u32)base;
  /* creatures' stuck check (main+40B680, docs/research.md): it expects each frame's move to be at least 0.75 of the
     speed times a 30 FPS frame, squared (the constant 1/900 at main+40B778, read from memory). At 60 a frame's move is
     half that, so walking creatures thought they were stuck and turned back. Same check, our frame length. */
  { u32 a=(u32)base+0x40B778u, w; memcpy(&w,GP(a),4);
    if(w==0x3A91A2AAu){ float k=1.0f/(900.0f*mul*mul); memcpy(GP(a),&k,4); LOG("frames: creatures' stuck check uses 1/%d s\n",30*mul); }
    else LOG("frames: creatures' stuck check not found (%08x), left as it is\n",w); }
  CloseHandle(CreateThread(NULL,0,fr_thread,NULL,0,NULL));
  LOG("frames: named frame counts are multiplied by %d\n",mul); }
#else
void koppile_frames_start(int mul, u64 base){ (void)mul; (void)base; }
void koppile_hook_start(u64 base){ (void)base; }
#endif
