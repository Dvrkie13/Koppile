/* Koppile: the menu's Gameplay, Cheats and Silly tabs, and what they do to the running game. Part of Koppile (AGPL-3.0).

   Two ways in, both found in this game and described in docs/research.md ("What the settings menu changes"):
   - named tuning values: the game builds each one with one constructor, which the recompiled code reports (swr_khook).
     Rules below change the ones with a given name and put them back when the option goes off. A value the game or a data
     file writes itself becomes the new base.
   - movers: every creature's position record holds its scale. Pikmin, captains and enemies are told apart by their class.
   Nothing here runs while every option is at its default. */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "menu_koppile.h"

/* ------------------------------------------------------------ the tabs */
extern int g_opt_lang;
static const char* const LANG_V="1|2|5|4|3|8|0";
const Row GAMEPLAY_ROWS[]={
  {R_SEL,"Language","language","English|Fran\xC3\xA7""ais|Espa\xC3\xB1ol|Deutsch|Italiano|Nederlands|\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E","1|2|5|4|3|8|0",0,0,NULL,RF_RESTART},
  {R_TOG,"Pause when window loses focus","pause_unfocused"},
  {R_END}};
const Row CHEAT_ROWS[]={
  {R_WARN,"Cheats can affect your save. Back up first.",NULL,"Open save manager"},
  {R_SEG,"Day length","day_length","Normal|1.5x|2x|3x|Endless","1|1.5|2|3|endless"},
  {R_TOG,"Immortal Pikmin","immortal_pikmin"},
  {R_SEG,"Walk speed","walk_speed","1x|1.25x|1.5x|2x","1|1.25|1.5|2"},
  {R_TOG,"Faster carrying","fast_carry"},
  {R_TOG,"Infinite juice","infinite_juice"},
  {R_TOG,"Infinite sprays","infinite_sprays"},
  {R_TOG,"Captains can't be knocked out","captains_safe"},
  {R_END}};
const Row SILLY_ROWS[]={
  {R_SEG,"Pikmin size","pikmin_size","Tiny|Small|Normal|Big|Huge","tiny|small|normal|big|huge"},
  {R_SEG,"Captain size","captain_size","Tiny|Small|Normal|Big","tiny|small|normal|big"},
  {R_SEG,"Enemy size","enemy_size","Normal|Big|HUGE","normal|big|huge"},
  {R_TOG,"Low gravity throws","low_gravity"},
  {R_END}};

/* ------------------------------------------------------------ what's switched on (read by the thread below) */
static volatile float g_day=1, g_walk=1, g_pik=1, g_cap=1, g_enemy=1; static volatile int g_safe, g_lowg, g_dof=1, g_carry, g_immortal, g_sprays, g_juice;
static float size_of(const char* v){ return !_stricmp(v,"tiny")? 0.5f : !_stricmp(v,"small")? 0.75f : !_stricmp(v,"big")? 1.5f : !_stricmp(v,"huge")? 2.0f : 1; }
void game_option(const char* k, const char* v){
  if(!strcmp(k,"day_length")){ float f=(float)atof(v); g_day= !_stricmp(v,"endless")? 2000 : f<1? 1 : f>10? 10 : f; }
  else if(!strcmp(k,"walk_speed")){ float f=(float)atof(v); g_walk= f<1? 1 : f>2? 2 : f; }
  else if(!strcmp(k,"captains_safe")) g_safe=atoi(v)!=0;
  else if(!strcmp(k,"pikmin_size")) g_pik=size_of(v); else if(!strcmp(k,"captain_size")) g_cap=size_of(v);
  else if(!strcmp(k,"enemy_size")) g_enemy=size_of(v);
  else if(!strcmp(k,"fast_carry")) g_carry=atoi(v)!=0;
  else if(!strcmp(k,"immortal_pikmin")) g_immortal=atoi(v)!=0; else if(!strcmp(k,"infinite_sprays")) g_sprays=atoi(v)!=0; else if(!strcmp(k,"infinite_juice")) g_juice=atoi(v)!=0;
  else if(!strcmp(k,"low_gravity")) g_lowg=atoi(v)!=0;
  else if(!strcmp(k,"depth_of_field")) g_dof=atoi(v)!=0; }
void game_button(const char* l){ (void)l; }
void game_confirmed(int id){ (void)id; }
void game_tick(void){}

/* ------------------------------------------------------------ named values */
typedef struct { const char* name; int kind; } Want; enum { W_DAY, W_WALK, W_CMIN, W_CMAX, W_DOFF, W_DOFN };
static const Want WANT[]={{"mMinutesPerDayEasy",W_DAY},{"mMinutesPerDayNormal",W_DAY},{"mMinutesPerDayHard",W_DAY},{"testPlayerSpeed",W_WALK},{"mCarryMin",W_CMIN},{"mCarryMax",W_CMAX},
  {"dof_start_far",W_DOFF},{"dof_end_far",W_DOFF},{"dof_start_near",W_DOFN},{"dof_end_near",W_DOFN}};
#define NWANT ((int)(sizeof WANT/sizeof WANT[0]))
static int rule(int kind, float b, float* o){   /* 1 = changed from the game's own */
  switch(kind){ case W_WALK: *o=b*g_walk; return g_walk!=1; case W_DOFF: *o=b*1000; return !g_dof; case W_DOFN: *o=0; return !g_dof && b!=0; }
  return 0; }
#define RING 65536
static volatile u32 g_ring[RING]; static volatile LONG g_rn;
void game_param_note(u32 obj){ LONG i=InterlockedIncrement(&g_rn)-1; g_ring[i&(RING-1)]=obj; }
typedef struct { u32 obj, name; int kind, age, on; float base, wrote; } Val;
static Val* g_v; static int g_nv, g_vcap;
static int readable(u32 a, u32 n){ if(a<0x08000000u || a>=0xC0000000u || (a&3)) return 0; MemBlock mb; mem_query(a,&mb); return mb.size && mb.state!=MS_FREE && mb.state!=MS_IO && a+n<=mb.addr+mb.size; }
static int is_name(u32 a, const char* w){ if(a<0x08000000u || a>=0x10000000u) return 0; size_t n=strlen(w); return !memcmp(GP(a),w,n+1); }
static float rf(u32 a){ float f; memcpy(&f,GP(a),4); return f; }
static void wf(u32 a, float f){ memcpy(GP(a),&f,4); }
static void params_scan(void){
  static LONG done; static int wait; LONG n=g_rn; if(n-done>RING) done=n-RING;
  for(; done<n; done++){ u32 o=g_ring[done&(RING-1)]; if(!readable(o,0x60)) continue;
    if(gr32(o+0x48)!=o){ if(wait++<3) break; wait=0; continue; } wait=0;
    u32 nm=gr32(o+0x34); if(gr32(o+0x3C)!=nm) continue; int k; for(k=0;k<NWANT;k++) if(is_name(nm,WANT[k].name)) break; if(k==NWANT) continue;
    int i; for(i=0;i<g_nv;i++) if(g_v[i].obj==o) break;
    if(i==g_nv){ if(g_nv==g_vcap){ int c=g_vcap? g_vcap*2 : 256; Val* p=realloc(g_v,c*sizeof *p); if(!p) return; g_v=p; g_vcap=c; } g_nv++; }
    memset(&g_v[i],0,sizeof g_v[i]); g_v[i].obj=o; g_v[i].name=nm; g_v[i].kind=WANT[k].kind; }
  for(int i=0;i<g_nv;i++){ Val* v=&g_v[i]; u32 o=v->obj;
    if(!readable(o,0x60) || gr32(o+0x48)!=o || gr32(o+0x34)!=v->name){ g_v[i--]=g_v[--g_nv]; continue; }
    if(v->age<20){ v->age++; continue; }   /* a second: a data file may still set it */
    if(v->kind==W_CMAX){   /* whole numbers: an item is carried at full speed by its fewest carriers */
      int c=(int)gr32(o+0x54); if(v->on && c!=(int)v->wrote) v->on=0; int b= v->on? (int)v->base : c, w=b;
      if(g_carry) for(int q=0;q<g_nv;q++) if(g_v[q].kind==W_CMIN && gr32(g_v[q].obj+0x4C)==gr32(o+0x4C)){ int m=(int)gr32(g_v[q].obj+0x54); if(m>0 && m<b) w=m; break; }
      if(w!=c){ u32 u=(u32)w; memcpy(GP(o+0x54),&u,4); } v->base=(float)b; v->wrote=(float)w; v->on= w!=b; continue; }
    float cur=rf(o+0x54), want; if(!isfinite(cur)) continue;
    if(v->on && cur!=v->wrote) v->on=0;    /* the game set it again */
    float base= v->on? v->base : cur; int ch=rule(v->kind,base,&want);
    if(ch){ if(!v->on || cur!=want){ v->base=base; v->wrote=want; v->on=1; wf(o+0x54,want); } }
    else if(v->on){ wf(o+0x54,v->base); v->on=0; } } }

/* ------------------------------------------------------------ the day clock that's already running: its step per frame */
static u32 g_base;
/* GameTimerMgr (docs/research.md): +228 minutes, +232 the step 1/(minutes*60*30 or 60). A mission's timer uses the same
   pair, so it's only the day when its length is one of the game's minutes per day */
static void day_scan(void){
  static u32 obj; static float base_len, wrote; static int on; 
  u32 p=0; { extern u32 game_timer_mgr(u32 base); p=game_timer_mgr(g_base); }
  if(!p || !readable(p,252)){ obj=0; on=0; return; }
  if(p!=obj){ obj=p; on=0; }
  float len=rf(p+228), st=rf(p+232); int day=0; for(int i=0;i<g_nv;i++) if(g_v[i].kind==W_DAY && g_v[i].age>=20 && rf(g_v[i].obj+0x54)==len) day=1; if(!day){ on=0; return; } if(!(len>0.5f && len<1e6f) || !(st>0 && st<1)) return;
  if(on && st!=wrote) on=0; (void)base_len;
  static float base; if(!on) base=st; float want=base/g_day;
  if(g_day!=1){ if(!on || st!=want){ wf(p+232,want); wrote=want; on=1; } } else if(on){ wf(p+232,base); on=0; } }
u32 game_base(void){ return g_base; }   /* main's load address once it's loaded, else 0 (KOPPILE_TRACE=perf reads the clock) */
/* the instance pointer, as main+0xE0BFE0 reads it: a literal at +0xE0C058, relative to the pc, to the GOT's slot */
u32 game_timer_mgr(u32 base){ u32 got=base+0xE0BFF0u+gr32(base+0xE0C058u); if(!readable(got,4)) return 0; u32 slot=gr32(got); if(!readable(slot,4)) return 0; u32 p=gr32(slot); return readable(p,252)? p : 0; }

/* ------------------------------------------------------------ sizes */
typedef struct { u32 m, owner; int cls; float base, wrote; } Mov; enum { C_NONE, C_PIK, C_CAP, C_ENEMY };
#define MOVN 4096
static Mov g_m[MOVN]; static int g_nm; static u64 g_lo, g_hi;
/* a class table's type check (its first function) refers to the parents' type records: enemies share one */
static int is_enemy(u32 vt){ static struct { u32 vt; int e; } c[256]; static int n; for(int i=0;i<n;i++) if(c[i].vt==vt) return c[i].e;
  int e=0; u32 f=gr32(vt); if(f>=g_base && f<g_base+0x1000000u) for(int i=0;i<120;i++){ u32 pc=f+i*4, w=gr32(pc); if((w&0x0F7F0000u)==0x051F0000u){ u32 off=w&0xFFF, a=(w&0x00800000u)? pc+8+off : pc+8-off, lit=gr32(a); int rd=(w>>12)&15;
      for(int k=1;k<24;k++){ u32 x=gr32(pc+k*4); if((x&0x0FFF0FFFu)==(0x079F0000u|(u32)rd) && pc+k*4+8+lit==g_base+0x17473B4u) e=1; if(((x>>12)&15)==(u32)rd && (x&0x0E000000u)==0x04000000u && k>1) break; } } }
  if(n<256){ c[n].vt=vt; c[n].e=e; n++; } return e; }
/* Pikmin and captains share a class; captains walk at testPlayerSpeed (160, or what the walk speed option makes of it) */
static int is_cap(u32 m){ float v=rf(m+0x70); return fabsf(v-160)<.5f || fabsf(v-200)<.5f || fabsf(v-240)<.5f || fabsf(v-320)<.5f; }
static int classify(u32 m, u32* owner){
  u32 b=gr32(m+0x98); if(!readable(b,0x170)) return C_NONE; u32 ow=gr32(b+0x160); if(!readable(ow,4) || m<ow || m-ow>0x800) return C_NONE; u32 vt=gr32(ow); if(!readable(vt,16)) return C_NONE; *owner=ow;
  if(vt==g_base+0x16E3160u) return is_cap(m)? C_CAP : C_PIK;
  return is_enemy(vt)? C_ENEMY : C_NONE; }
static void movers_find(void){
  int n=0; u64 lo=g_lo? g_lo : 0x10000000u, hi=g_hi? g_hi : 0xC0000000u, l2=~0ull, h2=0; static Mov nw[MOVN];
  for(u64 a=lo; a<hi && n<MOVN; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break; u64 s=mb.addr<lo? lo : mb.addr, e=mb.addr+mb.size>hi? hi : mb.addr+mb.size;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=s; p+0x20<=e && n<MOVN; p+=4){ if(gr32(p)!=0x3E99999Au) continue; u32 dt=gr32(p+4); if(dt!=0x3D088889u && dt!=0x3C888889u && dt!=0x3C088889u) continue;   /* 1/30, 1/60, 1/120 */ if(p<s+0x7C) continue;
        u32 m=(u32)p-0x7C, ow=0; if(gr32(m)!=g_base+0x16D7C44u) continue; int k; for(k=0;k<g_nm;k++) if(g_m[k].m==m) break;
        int c= k<g_nm? g_m[k].cls : classify(m,&ow); if(c==C_NONE) continue;
        nw[n]= k<g_nm? g_m[k] : (Mov){m,ow,c,0,0}; n++; if(p<l2) l2=p; if(p>h2) h2=p; }
    a=mb.addr+mb.size; }
  memcpy(g_m,nw,sizeof(Mov)*n); g_nm=n;
  if(n){ g_lo=(l2>0x2000000? l2-0x2000000 : 0)&~0xFFFull; g_hi=h2+0x2000000; } else g_lo=g_hi=0; }
static void sizes_apply(void){
  for(int i=0;i<g_nm;i++){ Mov* v=&g_m[i]; if(!readable(v->m,0xA0) || gr32(v->m)!=g_base+0x16D7C44u) continue; float cur=rf(v->m+0x64); if(!(cur>0.01f && cur<20)) continue;
    if(v->wrote==0 || cur!=v->wrote){ v->base=cur; v->wrote=0; if(v->cls==C_PIK && is_cap(v->m)) v->cls=C_CAP; else if(v->cls==C_CAP && !is_cap(v->m)) v->cls=C_PIK; }
    float k= v->cls==C_PIK? g_pik : v->cls==C_CAP? g_cap : g_enemy, want=v->base*k; if(k==1 && v->wrote==0) continue;
    if(cur!=want){ wf(v->m+0x64,want); wf(v->m+0x68,want); wf(v->m+0x6C,want); } v->wrote= k==1? 0 : want; } }

/* KOPPILE_TRACE=perf: the captains' ground positions (x, z of the position record at +0x40, +0x60; up is +0x50), for
   their speed. Its own short list, found again when it goes stale, so it never touches the size options' list. Returns
   how many it wrote (at most max) */
int captains_xz(float* xz, int max){
  static u32 cm[8]; static int nc; static u64 last;
  int ok=0; for(int i=0;i<nc;i++) if(readable(cm[i],0xA0) && gr32(cm[i])==g_base+0x16D7C44u && is_cap(cm[i])) ok++;
  u64 now=plat_ns(); if((!nc || ok<nc) && now-last>3000000000ull){ last=now; nc=0;
    for(u64 a=0x10000000u; a<0xC0000000u && nc<8; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
      if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
        for(u64 p=mb.addr; p+0x20<=mb.addr+mb.size && nc<8; p+=4){ if(gr32(p)!=0x3E99999Au) continue; u32 dt=gr32(p+4); if(dt!=0x3D088889u && dt!=0x3C888889u && dt!=0x3C088889u) continue; if(p<mb.addr+0x7C) continue;
          u32 m=(u32)p-0x7C, ow=0; if(gr32(m)!=g_base+0x16D7C44u) continue; if(classify(m,&ow)==C_CAP) cm[nc++]=m; }
      a=mb.addr+mb.size; } }
  int n=0; for(int i=0;i<nc && n<max;i++){ if(!readable(cm[i],0xA0) || gr32(cm[i])!=g_base+0x16D7C44u) continue; xz[2*n]=rf(cm[i]+0x40); xz[2*n+1]=rf(cm[i]+0x60); n++; }
  return n; }

/* a captain's health is at +0x3A8 of their object and its most at +0x3AC: kept full */
static void captains_hold(void){ for(int i=0;i<g_nm;i++){ if(g_m[i].cls!=C_CAP || !readable(g_m[i].owner,0x400) || gr32(g_m[i].owner)!=g_base+0x16E3160u) continue; u32 a=g_m[i].owner+0x3A8; float f=rf(a), mx=rf(a+4); if(mx>=1 && mx<=2000 && f>0 && f<mx) wf(a,mx); } }
/* low gravity: thrown Pikmin cover their path a share at a time, read from four constants in the code (docs/research.md) */
static void throws_scan(void){ static const u32 A[4]={0xC62304,0xC62308,0xC6290C,0xC62EB4}; static float base[4]; static int on;
  if(g_lowg==on) return; for(int i=0;i<4;i++){ u32 a=g_base+A[i]; if(!on) base[i]=rf(a); if(!(base[i]>0.005f && base[i]<0.2f)) return; }
  for(int i=0;i<4;i++) wf(g_base+A[i],g_lowg? base[i]*0.5f : base[i]); on=g_lowg; }
/* ------------------------------------------------------------ Pikmin deaths: the game removes any creature with one function
   (main+0x9652B0, which jumps to its manager's +0x34). It's reached through the dispatch table, so it can be wrapped; who
   called says why. A Pikmin's removal is skipped when a deadly state asked for it, or code outside the Pikmin's own (an
   enemy that swallowed it); going into an Onion, or everything cleared at once, goes through */
static GuestFn g_kill_f; static u32 g_kill_a; static volatile LONG g_saved; static volatile u32 g_kill_lr[16]; static volatile LONG g_kill_n;
static int deadly(u32 lr){ u32 o=lr-g_base; static const u32 in_states[]={0xBF114C,0xBF11E0,0xC584AC,0xC59070,0xC5ADF0,0xC5BDAC,0xC5FC64,0xC66B8C,0xC6B310,0xC6BAA4};
  for(size_t i=0;i<sizeof in_states/sizeof in_states[0];i++) if(o==in_states[i]) return 1;
  return o<0xBE0000; }
static int is_cap(u32 m);
/* a Pikmin's current state: an object with the Pikmin at +0x5C and a class table of the PikminFSM states. the state that
   asked is in a register; otherwise through the state machine the Pikmin points at (+0x6C0; its current state is at +0x40) */
static int is_state(u32 st, u32 pik){ if(!readable(st,0x60) || gr32(st+0x5C)!=pik) return 0; u32 v=gr32(st)-g_base; return v>=0x16EC500u && v<0x16F3600u; }
static u32 pik_state(CPU* c, u32 pik){
  for(int i=4;i<12;i++) if(is_state((u32)c->x[i],pik) && (u32)(gr32((u32)c->x[i])-g_base)!=0x16EC500u) return (u32)c->x[i];
  u32 m=gr32(pik+0x6C0); if(!readable(m,0x60) || gr32(m)!=g_base+0x16EC500u) return 0; u32 q=gr32(m+0x40); return is_state(q,pik)? q : 0; }
static volatile LONG g_revived;
static void kill_wrap(CPU* RESTRICT c, u64 entry){
  u32 a=(u32)c->x[1], arg=(u32)c->x[2], lr=(u32)c->x[14];
  if(g_immortal && arg && a>0x10000000u && gr32(a)==g_base+0x16E3160u && !is_cap(a+0x5B8)){
    LONG n=InterlockedIncrement(&g_kill_n)-1; if(n<16) g_kill_lr[n]=lr;
    if(deadly(lr)){ InterlockedIncrement(&g_saved);
      /* back to its everyday state, as the game's own states do it (main+0xC4E158, the current state in r0): without that
         it would stay, hidden, in the state that killed it */
      u32 st=pik_state(c,a); extern GuestFn* g_disp; extern u64 g_code_lo; u64 f=g_base+0xC4E158u; GuestFn fn=g_disp[(f-g_code_lo)/4];
      if(fn && readable(st,0x60) && gr32(st+0x5C)==a){ u64 sv[16]; memcpy(sv,c->x,sizeof sv); c->x[0]=st; c->x[14]=lr; fn(c,f); memcpy(c->x,sv,sizeof sv); InterlockedIncrement(&g_revived); }
      c->x[0]=0; c->pc=lr; return; } }
  g_kill_f(c,entry); }
static void kill_hook(u32 pikmin){ if(g_kill_f || !readable(pikmin,0x380)) return; u32 mg=gr32(pikmin+0x370); if(!readable(mg,4)) return; u32 vt=gr32(mg); if(!readable(vt,0x40)) return; u32 f=gr32(vt+0x34);
  extern GuestFn* g_disp; extern u64 g_code_lo, g_code_hi; if(f<g_code_lo || f>=g_code_hi || (f&3)) return; GuestFn* d=&g_disp[(f-g_code_lo)/4]; if(!*d) return; g_kill_a=f; g_kill_f=*d; *d=kill_wrap; LOG("game: Pikmin removal wrapped (%08x)\n",f); }
static void kills_scan(void){ if(!g_immortal || g_kill_f) return; if(!g_nm) movers_find(); for(int i=0;i<g_nm && !g_kill_f;i++) if((g_m[i].cls==C_PIK || g_m[i].cls==C_CAP) && readable(g_m[i].owner,4) && gr32(g_m[i].owner)==g_base+0x16E3160u) kill_hook(g_m[i].owner); }

/* ------------------------------------------------------------ sprays and juice, in the game-data manager (slot main+0x1EA24BC) */
static u32 game_data(void){ u32 p=gr32(g_base+0x1EA24BCu); return readable(p,0x3300)? p : 0; }
static void hold_count(u32 a, u32* at, int* held){ if(!readable(a,4)) return; int v=(int)gr32(a); if(v<0 || v>99) return; if(*at!=a){ *at=a; *held= v>0? v : 1; } if(v>*held) *held=v; if(v<*held){ u32 w=(u32)*held; memcpy(GP(a),&w,4); } }
static void data_scan(void){
  static u32 at[2]; static int held[2]; static int jn; static u32 jat; u32 m=game_data(); if(!m){ at[0]=at[1]=jat=0; return; } int mode=(int)gr32(m+0x2F0); static int lm=-1; if(mode!=lm){ lm=mode; at[0]=at[1]=jat=0; }
  if(!g_sprays) at[0]=at[1]=0; else if(mode==0) hold_count(m+0x880,&at[0],&held[0]); else if(mode==1 || mode==2) hold_count(m+0x32A8,&at[0],&held[0]); else if(mode==3){ hold_count(m+0x7BC0,&at[0],&held[0]); hold_count(m+0x7BC4,&at[1],&held[1]); }
  /* the fridge: how many bottles, room, list, free list; a bottle is four floats (color, amount). one drunk is put back */
  u32 f=m+0x2F8+0x15E8; if(!g_juice || mode!=0){ jat=0; return; } int n=(int)gr32(f), cap=(int)gr32(f+4); u32 list=gr32(f+8); if(n<0 || cap<1 || cap>200 || n>cap || !readable(list,(u32)cap*4)) { jat=0; return; }
  if(jat!=f){ jat=f; jn=n; } if(n>jn) jn=n;
  while(n<jn){ u32 b=gr32(f+12); if(!readable(b,16)) break; u32 nx=gr32(b); float col[4]={1,.8f,.3f,1}; if(n>0){ u32 q=gr32(list+(u32)(n-1)*4); if(readable(q,16)) memcpy(col,GP(q),16); } memcpy(GP(f+12),&nx,4); memcpy(GP(b),col,16); memcpy(GP(list+(u32)n*4),&b,4); n++; u32 w=(u32)n; memcpy(GP(f),&w,4); } }
static DWORD WINAPI game_thread(void* p){ (void)p; u64 t=0; int was=0;
  for(;;){ Sleep(50); if(kmenu_paused()) continue; params_scan(); day_scan(); throws_scan(); kills_scan(); data_scan();
    int on= g_pik!=1 || g_cap!=1 || g_enemy!=1 || g_safe;
    if(on || was){ u64 now=plat_ns(); if(now-t>1500000000ull){ t=now; movers_find(); } sizes_apply(); if(g_safe) captains_hold(); }
    was=on; if(!on && g_nm){ int left=0; for(int i=0;i<g_nm;i++) if(g_m[i].wrote) left=1; was=left; if(!left) g_nm=0; } }
  return 0; }
void game_start(u64 base){ static int on; if(on) return; on=1; g_base=(u32)base; CloseHandle(CreateThread(NULL,0,game_thread,NULL,0,NULL)); }
void game_report(void){ int c[4]={0}; for(int i=0;i<g_nm;i++) c[g_m[i].cls]++; int on=0; for(int i=0;i<g_nv;i++) on+=g_v[i].on; LOG("game: %d named values held, %d changed; movers: %d Pikmin, %d captains, %d enemies; timer %08x\n",g_nv,on,c[C_PIK],c[C_CAP],c[C_ENEMY],game_timer_mgr(g_base)); { u32 m=game_data(); if(m) LOG("game: data %08x mode %d sprays %d / %d juice %d areas %02x; Pikmin saved %ld, back to normal %ld\n",m,(i32)gr32(m+0x2F0),(i32)gr32(m+0x880),(i32)gr32(m+0x32A8),(i32)gr32(m+0x18E0),*(u8*)GP(m+0xBF1),g_saved,g_revived); char b[300]; int o=0; b[0]=0; for(int i=0;i<16 && i<g_kill_n;i++) o+=snprintf(b+o,sizeof b-o," %x",g_kill_lr[i]-g_base); LOG("game: Pikmin removals asked from:%s\n",b); } u32 t=game_timer_mgr(g_base); if(t) LOG("game: timer lengths %g %g steps %g %g elapsed %g\n",rf(t+228),rf(t+244),rf(t+232),rf(t+248),rf(t+68)); }

/* ------------------------------------------------------------ the save manager: copies, never overwrites */
static void save_dirs(char* from, char* to, int n){ extern char g_datadir[]; snprintf(from,n,"%ssave\\user",g_datadir); snprintf(to,n,"%ssave\\backups",g_datadir); for(char* p=from;*p;p++) if(*p=='/') *p='\\'; for(char* p=to;*p;p++) if(*p=='/') *p='\\'; }
static int copy_tree(const char* a, const char* b){
  char pat[1200], x[1200], y[1200]; int n=0; CreateDirectoryA(b,NULL); snprintf(pat,sizeof pat,"%s\\*",a); WIN32_FIND_DATAA d; HANDLE h=FindFirstFileA(pat,&d); if(h==INVALID_HANDLE_VALUE) return 0;
  do { if(d.cFileName[0]=='.') continue; snprintf(x,sizeof x,"%s\\%s",a,d.cFileName); snprintf(y,sizeof y,"%s\\%s",b,d.cFileName); if(d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) n+=copy_tree(x,y); else if(CopyFileA(x,y,TRUE)) n++; } while(FindNextFileA(h,&d));
  FindClose(h); return n; }
int ksave_backup(char* name, int n){ char a[1100], b[1100], c[1200]; save_dirs(a,b,sizeof a); CreateDirectoryA(b,NULL); SYSTEMTIME t; GetLocalTime(&t); snprintf(name,n,"%04d-%02d-%02d %02d.%02d.%02d",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond); snprintf(c,sizeof c,"%s\\%s",b,name); int k=copy_tree(a,c); if(!k) RemoveDirectoryA(c); return k; }
int ksave_list(char names[][64], int max){ char a[1100], b[1100], p[1200]; save_dirs(a,b,sizeof a); snprintf(p,sizeof p,"%s\\*",b); int n=0; WIN32_FIND_DATAA d; HANDLE h=FindFirstFileA(p,&d); if(h==INVALID_HANDLE_VALUE) return 0;
  do { if(d.cFileName[0]!='.' && (d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && n<max) snprintf(names[n++],64,"%s",d.cFileName); } while(FindNextFileA(h,&d)); FindClose(h);
  for(int i=0;i<n/2;i++){ char t[64]; memcpy(t,names[i],64); memcpy(names[i],names[n-1-i],64); memcpy(names[n-1-i],t,64); } return n; }
void ksave_open(void){ char a[1100], b[1100]; save_dirs(a,b,sizeof a); CreateDirectoryA(b,NULL); ShellExecuteA(NULL,"open",b,NULL,NULL,SW_SHOWNORMAL); }
