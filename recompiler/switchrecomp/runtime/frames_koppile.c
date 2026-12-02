/* Koppile, 60 FPS: the game's named tuning values that count 30 FPS frames (waits, cooldowns, timers) are multiplied, so
   they last as long at 60. Part of Koppile (AGPL-3.0).

   The game builds each named value with one constructor (main+109A8: object in r0). The recompiler calls swr_khook there
   (a32.py KHOOK); this file notes the objects and a background thread multiplies the integer ones whose names say they
   count frames. Creature data files overwrite some values after construction, so it keeps looking: a value that isn't the
   one written last is a new one. On with "frames 2" in a patch group; off, the hook is never set.
   Object layout (docs/research.md): name +0x34 and +0x3C, pointer to itself +0x48, value/min/max +0x54/+0x58/+0x5C */
#include "rt.h"
#include <string.h>
#ifdef _WIN32
#include <windows.h>

#define FR_MAX 65536
static volatile u32 g_fr_obj[FR_MAX]; static volatile LONG g_fr_n;   /* objects as constructed, not yet looked at */
typedef struct { u32 obj, name, wrote; int age; } FrVal;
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

static void fr_scan(void){
  static LONG done;
  LONG n=g_fr_n; if(n-done>FR_MAX) done=n-FR_MAX;
  /* new objects: wait until the constructor is through (its own pointer and names are in place), at most a few rounds */
  static int waited;
  for(; done<n; done++){
    u32 o=g_fr_obj[done&(FR_MAX-1)]; if(!o || (o&3) || !readable(o)) continue;
    if(gr32(o+0x48)!=o){ if(waited++<3) break; waited=0; continue; }   /* still being built (next round), or gone again */
    waited=0;
    char s[80]; u32 nm=gr32(o+0x34); if(gr32(o+0x3C)!=nm || !fr_name(nm,s,sizeof s) || !counts_frames(s)) continue;
    int k; for(k=0;k<g_nfv;k++) if(g_fv[k].obj==o) break;
    if(k==g_nfv){ if(g_nfv==g_fvcap){ int nc=g_fvcap? g_fvcap*2 : 1024; FrVal* p=realloc(g_fv,nc*sizeof *p); if(!p) return; g_fv=p; g_fvcap=nc; } g_nfv++; }
    g_fv[k].obj=o; g_fv[k].name=nm; g_fv[k].wrote=0; g_fv[k].age=0; }
  for(int k=0;k<g_nfv;k++){ u32 o=g_fv[k].obj;
    if(!readable(o) || gr32(o+0x48)!=o || gr32(o+0x34)!=g_fv[k].name){ g_fv[k--]=g_fv[--g_nfv]; continue; }   /* freed or reused */
    if(g_fv[k].age<20){ g_fv[k].age++; continue; }   /* a second: a data file may still overwrite the default, and could write just the value we'd have made of it */
    if(!is_int_vt(gr32(o))) continue;
    i32 v=(i32)gr32(o+0x54); if(v<=0 || v>20000 || (u32)v==g_fv[k].wrote) continue;
    u32 w=(u32)(v*g_fr_mul); memcpy(GP(o+0x54),&w,4); g_fv[k].wrote=w; g_fr_total++; } }

static DWORD WINAPI fr_thread(void* p){ (void)p; int said=0;
  for(int i=0;;i++){ Sleep(50); fr_scan();
    if(g_fr_total!=said && i%200==0){ said=g_fr_total; LOG("frames: %d named values seen, %d frame counts held, %d multiplied so far\n",(int)g_fr_n,g_nfv,g_fr_total); } }
  return 0; }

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
