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
  if(code==EXCEPTION_ACCESS_VIOLATION && g_wpage && ep->ExceptionRecord->NumberParameters>=2 && ep->ExceptionRecord->ExceptionInformation[0]==1){
    u8* fa=(u8*)ep->ExceptionRecord->ExceptionInformation[1];
    if(fa>=g_wpage && fa<g_wpage+4096){
      u8* w=GP(g_wa);
      if(fa+8>w && fa<w+4){
        u64 rip=ep->ContextRecord->Rip, gf=host_to_guest(rip); InterlockedIncrement(&g_total);
        int k; for(k=0;k<g_nseen;k++) if(g_seen[k].guest==gf){ g_seen[k].hits++; break; }
        if(k==g_nseen && g_nseen<64){ g_seen[g_nseen].guest=gf; g_seen[g_nseen].hits=1; g_nseen++;
          float f; memcpy(&f,w,4);
          LOG("watch: %08llx written by game function %08llx (main+%llx), host rip %llx, value before %g\n",(unsigned long long)g_wa,(unsigned long long)gf,(unsigned long long)(gf-0x8005000ull),(unsigned long long)rip,f);
          KThread* t=(KThread*)tls_thread;
          if(t){ char b[400]; int o=0; for(int r=0;r<15;r++) o+=snprintf(b+o,sizeof b-o," r%d=%08x",r,(u32)t->cpu.x[r]);
            LOG("watch:  %s (registers as last stored, may be stale)\n",b); } } }
      DWORD old; VirtualProtect(g_wpage,4096,PAGE_READWRITE,&old);
      ep->ContextRecord->EFlags|=0x100; t_rearm=1;   /* single-step the write, then protect again */
      return EXCEPTION_CONTINUE_EXECUTION; } }
  if(code==EXCEPTION_SINGLE_STEP && t_rearm){
    t_rearm=0; if(g_wpage){ DWORD old; VirtualProtect(g_wpage,4096,PAGE_READONLY,&old); }
    return EXCEPTION_CONTINUE_EXECUTION; }
  return EXCEPTION_CONTINUE_SEARCH; }

void watch_cmd(const char* line){
  unsigned long long a=0;
  if(!strncmp(line,"unwatch",7)){ u8* p=g_wpage; g_wpage=NULL; if(p){ DWORD old; VirtualProtect(p,4096,PAGE_READWRITE,&old); }
    LOG("watch: off after %ld writes; writers:\n",g_total); for(int k=0;k<g_nseen;k++) LOG("watch:   %08llx (main+%llx) %u writes\n",(unsigned long long)g_seen[k].guest,(unsigned long long)(g_seen[k].guest-0x8005000ull),g_seen[k].hits); return; }
  if(sscanf(line,"watch %llx",&a)!=1) return;
  build_ents(); if(!g_veh) g_veh=AddVectoredExceptionHandler(1,veh);
  g_nseen=0; g_total=0; g_wa=a; u8* p=(u8*)((uintptr_t)GP(a)&~(uintptr_t)4095); g_wpage=p;
  DWORD old; if(!VirtualProtect(p,4096,PAGE_READONLY,&old)){ LOG("watch: can't protect %08llx (error %lu)\n",a,GetLastError()); g_wpage=NULL; return; }
  LOG("watch: watching %08llx\n",a); }
