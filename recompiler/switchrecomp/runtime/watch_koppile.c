/* Koppile test aid: a write watchpoint on guest memory (Windows). "watch <guest addr>" through the live-control
   file makes the host page read-only; each write that hits the 4 watched bytes logs which recompiled game
   function did it (host instruction -> nearest function entry), then the write is let through by single-stepping
   it and protecting the page again. "unwatch" stops it. Used to find what the game updates once per frame.
   Part of Koppile (AGPL-3.0). */
#include "rt.h"
#include <windows.h>
#include <stdlib.h>

typedef struct { u64 host, guest; } Ent;
static Ent* g_ents; static u32 g_nents;
static volatile u64 g_wa;           /* watched guest address, 0 = off */
static u8* volatile g_wpage;        /* its host page */
static PVOID g_veh;
static struct { u64 guest; u32 hits; } g_seen[64]; static int g_nseen;
static volatile LONG g_total;
static __thread int t_rearm;
static int g_wread;                 /* "watch r <addr>": reads too (the page made no-access) */

static int ent_cmp(const void* a, const void* b){ u64 x=((const Ent*)a)->host, y=((const Ent*)b)->host; return x<y? -1 : x>y; }

static void build_ents(void){
  if(g_ents) return;
  g_ents=malloc(sizeof(Ent)*(g_mod->nentries?g_mod->nentries:1));
  for(u32 i=0;i<g_mod->nentries;i++){ g_ents[g_nents].host=(u64)(uintptr_t)g_mod->entry_fn[i]; g_ents[g_nents].guest=g_mod->entry_addr[i]; g_nents++; }
  qsort(g_ents,g_nents,sizeof(Ent),ent_cmp); }

static u64 host_to_guest(u64 rip){
  u32 lo=0, hi=g_nents; if(!hi || rip<g_ents[0].host) return 0;
  while(hi-lo>1){ u32 m=(lo+hi)/2; if(g_ents[m].host<=rip) lo=m; else hi=m; }
  return g_ents[lo].guest; }

static LONG CALLBACK veh(PEXCEPTION_POINTERS ep){
  DWORD code=ep->ExceptionRecord->ExceptionCode;
  if(code==EXCEPTION_ACCESS_VIOLATION && g_wpage && ep->ExceptionRecord->NumberParameters>=2 && (ep->ExceptionRecord->ExceptionInformation[0]==1 || (g_wread && ep->ExceptionRecord->ExceptionInformation[0]==0))){
    u8* fa=(u8*)ep->ExceptionRecord->ExceptionInformation[1];
    if(fa>=g_wpage && fa<g_wpage+4096){
      u8* w=GP(g_wa);
      if(fa+8>w && fa<w+4){
        u64 rip=ep->ContextRecord->Rip, gf=host_to_guest(rip); InterlockedIncrement(&g_total);
        int k; for(k=0;k<g_nseen;k++) if(g_seen[k].guest==gf){ g_seen[k].hits++; break; }
        if(k==g_nseen && g_nseen<64){ g_seen[g_nseen].guest=gf; g_seen[g_nseen].hits=1; g_nseen++;
          float f=0; if(!g_wread) memcpy(&f,w,4);   /* the page is no-access while reads are watched */
          LOG("watch: %08llx %s by game function %08llx (main+%llx), host rip %llx, value before %g\n",(unsigned long long)g_wa,g_wread? "read or written" : "written",(unsigned long long)gf,(unsigned long long)(gf-0x8005000ull),(unsigned long long)rip,f);
          KThread* t=(KThread*)tls_thread;
          if(t){ char b[400]; int o=0; for(int r=0;r<15;r++) o+=snprintf(b+o,sizeof b-o," r%d=%08x",r,(u32)t->cpu.x[r]);
            LOG("watch:  %s (registers as last stored, may be stale)\n",b); } } }
      DWORD old; VirtualProtect(g_wpage,4096,PAGE_READWRITE,&old);
      ep->ContextRecord->EFlags|=0x100; t_rearm=1;   /* single-step the write, then protect again */
      return EXCEPTION_CONTINUE_EXECUTION; } }
  if(code==EXCEPTION_SINGLE_STEP && t_rearm){
    t_rearm=0; if(g_wpage){ DWORD old; VirtualProtect(g_wpage,4096,g_wread? PAGE_NOACCESS : PAGE_READONLY,&old); }
    return EXCEPTION_CONTINUE_EXECUTION; }
  return EXCEPTION_CONTINUE_SEARCH; }

/* "trace <guest addr>": wrap a function reached through the dispatch table (PLT/import calls, indirect calls) and
   log its arguments and its return value (r0). Direct calls between recompiled functions don't go through it */
#define TR_MAX 16
static struct { u64 a; GuestFn f; u32 n, max; int count; u32 lr[48], hits[48], r0[48]; } g_tr[TR_MAX]; static int g_ntr;
static u32 g_tr_r0;   /* tracevt: only log calls on this object */
static void tr_fn(CPU* RESTRICT c, u64 entry){
  GuestFn f=NULL; int k; for(k=0;k<g_ntr;k++) if(g_tr[k].a==entry){ f=g_tr[k].f; break; }
  if(!f){ c->pc=c->x[14]; return; }
  u32 a0=(u32)c->x[0], a1=(u32)c->x[1], a2=(u32)c->x[2], a3=(u32)c->x[3], lr=(u32)c->x[14];
  u32 r4=(u32)c->x[4], r5=(u32)c->x[5], r6=(u32)c->x[6], r7=(u32)c->x[7];   /* the caller's saved registers */
  u32 m1[4]={0}; if(a1>=0x08000000u && a1<0xFFFFFFF0u){ MemBlock mb; mem_query(a1,&mb); if(mb.size && mb.state!=MS_FREE && mb.state!=MS_IO) memcpy(m1,GP(a1),16); }
  f(c,entry);
  if(g_tr[k].count){   /* "trace c <addr>": only count the calls per caller ("trace dump" lists them) */
    for(int q=0;q<48;q++){ if(g_tr[k].lr[q]==lr){ g_tr[k].hits[q]++; return; } if(!g_tr[k].lr[q]){ g_tr[k].lr[q]=lr; g_tr[k].r0[q]=a0; g_tr[k].hits[q]=1; return; } }
    return; }
  if(g_tr_r0 && a0!=g_tr_r0) return; if(g_tr_r0){ static u32 seen[64]; static int ns; int q; for(q=0;q<ns;q++) if(seen[q]==lr) break; if(q<ns) return; if(ns<64) seen[ns++]=lr; }
  if(g_tr[k].n++<(g_tr_r0? 4u : g_tr[k].max? g_tr[k].max : 40u)){ extern u64 g_code_lo, g_code_hi;
    KThread* kt=(KThread*)tls_thread;
    if(g_tr[k].max){   /* "trace <addr> <max>": short lines, r1 as a string when it is one (names looked up by name) */
      char s[48]={0}; u32 sa[2]={a1,a0};
      for(int w=0;w<2 && !s[0];w++){ u32 p=sa[w]; if(p>=0x08000000u && p<0xFFFFFFC0u){ MemBlock mb; mem_query(p,&mb); if(mb.size && mb.state!=MS_FREE && mb.state!=MS_IO){ memcpy(s,GP(p),47); for(int q=0;q<47 && s[q];q++) if(s[q]<32||s[q]>126){ s[0]=0; break; } } } }
      LOG("trace: %08llx(%08x, %08x \"%s\") from %08x returned %08x\n",(unsigned long long)entry,a0,a1,s,lr,(u32)c->x[0]); return; }
    LOG("trace: %08llx(%08x, %08x, %08x, %08x) from %08x returned %08x (thread %llu); caller r4-r7 %08x %08x %08x %08x; [r1] %08x %08x %08x %08x\n",(unsigned long long)entry,a0,a1,a2,a3,lr,(u32)c->x[0],(unsigned long long)(kt? kt->id : 0),r4,r5,r6,r7,m1[0],m1[1],m1[2],m1[3]);
    /* rough backtrace: words on the guest stack that look like code addresses (saved return addresses) */
    char b[600]; int o=0, m=0; u32 sp=(u32)c->x[13];
    for(u32 a=sp; a<sp+0x1000 && m<16 && o<(int)sizeof b-12; a+=4){ u32 v; memcpy(&v,GP(a),4);
      if(v>=g_code_lo && v<g_code_hi && !(v&3)){ o+=snprintf(b+o,sizeof b-o," %08x",v); m++; } }
    LOG("trace:   stack code words from %08x:%s\n",sp,b); } }

void watch_cmd(const char* line){
  { unsigned ob, o1, o2;   /* "tracevt <object> <first> <last>": trace its virtual functions from table offset first to last (hex) */
    if(sscanf(line,"tracevt %x %x %x",&ob,&o1,&o2)==3){ extern GuestFn* g_disp; extern u64 g_code_lo, g_code_hi; g_tr_r0=ob; u32 vt=gr32(ob);
      for(u32 o=o1;o<=o2 && g_ntr<TR_MAX;o+=4){ u64 fa=gr32(vt+o); if(fa<g_code_lo || fa>=g_code_hi) continue; GuestFn* d=&g_disp[(fa-g_code_lo)/4]; if(!*d || *d==tr_fn) continue;
        g_tr[g_ntr].a=fa; g_tr[g_ntr].f=*d; g_tr[g_ntr].n=0; g_ntr++; *d=tr_fn; LOG("trace: vt+%x = %08llx\n",o,(unsigned long long)fa); } return; } }
  if(!strncmp(line,"trace dump",10)){ for(int k=0;k<g_ntr;k++) if(g_tr[k].count){ LOG("trace: %08llx callers:\n",(unsigned long long)g_tr[k].a);
      for(int q=0;q<48 && g_tr[k].lr[q];q++) LOG("trace:   from %08x (main+%x) %u calls, first r0 %08x\n",g_tr[k].lr[q],g_tr[k].lr[q]-0x8005000u,g_tr[k].hits[q],g_tr[k].r0[q]); } return; }
  { unsigned long long ca=0; if(sscanf(line,"trace c %llx",&ca)==1){ extern GuestFn* g_disp; extern u64 g_code_lo, g_code_hi;
      if(ca<g_code_lo || ca>=g_code_hi || g_ntr>=TR_MAX) return; GuestFn* d=&g_disp[(ca-g_code_lo)/4]; if(!*d || *d==tr_fn) return;
      memset(&g_tr[g_ntr],0,sizeof g_tr[0]); g_tr[g_ntr].a=ca; g_tr[g_ntr].f=*d; g_tr[g_ntr].count=1; g_ntr++; *d=tr_fn; LOG("trace: counting calls to %08llx\n",ca); return; } }
  unsigned long long ta=0; unsigned tmax=0;
  if(sscanf(line,"trace %llx %u",&ta,&tmax)>=1){ extern GuestFn* g_disp; extern u64 g_code_lo, g_code_hi;
    if(ta<g_code_lo || ta>=g_code_hi || g_ntr>=TR_MAX){ LOG("trace: can't trace %08llx\n",ta); return; }
    GuestFn* d=&g_disp[(ta-g_code_lo)/4]; if(!*d || *d==tr_fn){ LOG("trace: no function at %08llx\n",ta); return; }
    g_tr[g_ntr].a=ta; g_tr[g_ntr].f=*d; g_tr[g_ntr].n=0; g_tr[g_ntr].max=tmax; g_ntr++; *d=tr_fn; LOG("trace: tracing %08llx\n",ta); return; }
  unsigned long long a=0;
  if(!strncmp(line,"unwatch",7)){ u8* p=g_wpage; g_wpage=NULL; if(p){ DWORD old; VirtualProtect(p,4096,PAGE_READWRITE,&old); }
    LOG("watch: off after %ld writes; writers:\n",g_total); for(int k=0;k<g_nseen;k++) LOG("watch:   %08llx (main+%llx) %u writes\n",(unsigned long long)g_seen[k].guest,(unsigned long long)(g_seen[k].guest-0x8005000ull),g_seen[k].hits); return; }
  g_wread=0; if(sscanf(line,"watch r %llx",&a)==1) g_wread=1; else if(sscanf(line,"watch %llx",&a)!=1) return;
  build_ents(); if(!g_veh) g_veh=AddVectoredExceptionHandler(1,veh);
  g_nseen=0; g_total=0; g_wa=a; u8* p=(u8*)((uintptr_t)GP(a)&~(uintptr_t)4095); g_wpage=p;
  DWORD old; if(!VirtualProtect(p,4096,g_wread? PAGE_NOACCESS : PAGE_READONLY,&old)){ LOG("watch: can't protect %08llx (error %lu)\n",a,GetLastError()); g_wpage=NULL; return; }
  LOG("watch: watching %08llx\n",a); }
