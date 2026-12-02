/* Koppile test aid: a changed-value memory search over the running game (like Cheat Engine), driven through the
   live-control file (SWR_CTRL). Used to find what the game counts per frame (docs/research.md, "Frame rate").
   Part of Koppile (AGPL-3.0).
     msnap [lo hi]   snapshot every writable guest word in [lo,hi) and note the frame count
     mfil delta      keep u32 words that moved by exactly the frames since the last snapshot/filter (up or down)
     mfil same|changed|inc|dec
     mfil range lo hi | frange lo hi   keep u32 / float values in [lo,hi] (decimal)
     mfil frate      keep floats that moved by a non-zero amount; remember the amount per frame
     mfil frate2     keep floats whose amount per frame is the same as last time (within 2%)
     mlist [n]       log up to n candidates */
#include "rt.h"
#include <math.h>
#include <string.h>

extern volatile u64 g_present_n;   /* svc_vi.c: frames presented */

typedef struct { u32 addr; u32 val; float rate; u32 hi; } Cand;   /* hi: upper word for the double filters */
static int dtest(const char* op, double p, double c){
  if(!isfinite(p)||!isfinite(c)||fabs(c)>1e9||fabs(p)>1e9) return 0;
  if(!strcmp(op,"dinc")) return c>p; if(!strcmp(op,"ddec")) return c<p; if(!strcmp(op,"dsame")) return c==p && c!=0;
  return 0; }
static Cand* g_c; static u64 g_cn, g_ccap; static int g_have;   /* g_have: 0 none, 1 full snapshot pending, 2 list */
static u8* g_snap; static u64 g_snap_lo, g_snap_hi; static u64 g_frames0;
typedef struct { u64 addr, size, off; } Reg;
static Reg g_regs[4096]; static int g_nregs;

static void push(u32 a, u32 v, float r){
  if(g_cn==g_ccap){ u64 nc= g_ccap? g_ccap*2 : (1u<<20); Cand* n=realloc(g_c,nc*sizeof(Cand)); if(!n) return; g_c=n; g_ccap=nc; }
  g_c[g_cn].addr=a; g_c[g_cn].val=v; g_c[g_cn].rate=r; g_c[g_cn].hi=0; g_cn++; }

static double g_rlo, g_rhi;   /* mfil range|frange lo hi: keep u32 / float values in [lo,hi] */

/* "params": the game's named tuning values. each is an object with its name pointer at +0x34 and +0x3C, a pointer to
   itself at +0x48, and value, min, max from +0x54. all of them go to params.txt (local test output, never committed) */
static int pname(u32 a, char* out, int cap){
  if(a<0x08000000u || a>=0x10000000u) return 0;
  int n=0; for(;n<cap-1;n++){ char ch=*(char*)GP(a+n); if(!ch) break; if(ch<32||ch>126) return 0; out[n]=ch; }
  out[n]=0; return n>=2; }
static void params_dump(void){
  FILE* f=fopen("params.txt","w"); if(!f) return; int n=0;
  for(u64 a=0x08000000u; a<0xC0000000ull; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr; p+0x40<=mb.addr+mb.size; p+=4){
        u32 nm=gr32(p); if(nm<0x09000000u || nm>=0x0A000000u || gr32(p+8)!=nm || gr32(p+0x14)!=(u32)(p-0x34)) continue;
        char s[80]; if(!pname(nm,s,sizeof s)) continue;
        u32 o=(u32)p-0x34, v=gr32(o+0x54), lo=gr32(o+0x58), hi=gr32(o+0x5C); float fv,fl,fh; memcpy(&fv,&v,4); memcpy(&fl,&lo,4); memcpy(&fh,&hi,4);
        fprintf(f,"%08x vt %08x owner %08x value@%08x %08x int %d float %g range int %d..%d float %g..%g  %s\n",o,gr32(o),gr32(o+0x4C),o+0x54,v,(i32)v,fv,(i32)lo,(i32)hi,fl,fh,s); n++; }
    a=mb.addr+mb.size; }
  fclose(f); LOG("memscan: %d named values written to params.txt\n",n); }

/* "movers": after "agents", each mover with its body's owner (class table relative to main), scale and speed, to movers.txt */
static u32 g_ag[1024]; static int g_nag;
static void movers_dump(void){ FILE* f=fopen("movers.txt","w"); if(!f) return; extern u64 g_code_lo;
  for(int i=0;i<g_nag;i++){ u32 m=g_ag[i], b=gr32(m+0x98), ow=0, vt=0; if(b){ MemBlock q; mem_query(b+0x160,&q); if(q.state!=MS_FREE && q.state!=MS_IO) ow=gr32(b+0x160); }
    if(ow){ MemBlock q; mem_query(ow,&q); if(q.state!=MS_FREE && q.state!=MS_IO && q.size) vt=gr32(ow); }
    if(vt==0x8005000+0x16E3160){ u32 fs=gr32(ow+0x6C0), st=0, sv=0; MemBlock q; mem_query(fs,&q); if(fs && q.state!=MS_FREE && q.state!=MS_IO && q.size){ st=gr32(fs+0x44); mem_query(st,&q); if(st && q.state!=MS_FREE && q.state!=MS_IO && q.size) sv=gr32(st)-0x8005000; } fprintf(f,"P%d fsm %08x state %08x table %x life %g stick %08x flags %08x %08x\n",i,fs,st,sv,*(float*)GP(ow+0x3A8),gr32(ow+0x294),gr32(ow+0x8F8),gr32(ow+0x820));
      if(i<14){ for(int o=0x10;o<0xE30;o+=4){ u32 pp=gr32(ow+o); MemBlock z; if(pp<0x10000000u || (pp&3)) continue; mem_query(pp,&z); if(!z.size || z.state==MS_FREE || z.state==MS_IO || pp+0x80>z.addr+z.size) continue; u32 v=gr32(pp)-0x8005000; if(v<0x16E3000 || v>=0x16F4000) continue; fprintf(f,"   +%x -> %08x table %x", o, pp, v); for(int k=0x20;k<0x70;k+=4){ u32 w=gr32(pp+k); if(w==ow) fprintf(f," [%x]=me",k); else if(w>0x10000000u && !(w&3)){ mem_query(w,&z); if(z.size && z.state!=MS_FREE && z.state!=MS_IO && w+0x60<z.addr+z.size){ u32 u=gr32(w)-0x8005000; if(u>=0x16E3000 && u<0x16F4000) fprintf(f," [%x]->%x",k,u); } } } fprintf(f,"\n"); } } }
    fprintf(f,"%d mover %08x vt %x body %08x owner %08x ovt %x rel %x scale %g %g speed %g pos %.0f %.0f %.0f\n",i,m,gr32(m)-0x8005000,b,ow,vt?vt-0x8005000:0,m-ow,*(float*)GP(m+0x64),*(float*)GP(m+0x68),*(float*)GP(m+0x70),*(float*)GP(m+0x40),*(float*)GP(m+0x50),*(float*)GP(m+0x60)); }
  fclose(f); LOG("memscan: movers.txt written\n"); }

/* "sgp": the game's progress objects (SingleGameParams): 49 fruit kinds in the order found, at +0x658, all different */
static void sgp_find(void){ int n=0;
  for(u64 a=0x08000000u; a<0xC0000000ull; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr+0x658; p+196<=mb.addr+mb.size && n<24; p+=4){ u64 seen=0; int k, ok=0; for(k=0;k<49;k++){ u32 w=gr32(p+k*4); if(w==0xFFFFFFFFu) continue; if(w>=64 || (seen>>w&1)) break; seen|=1ull<<w; ok++; }
        if(k<49 || ok<8) continue; u32 o=(u32)p-0x658; if((u64)o+0x1600>mb.addr+mb.size || gr32(o+0x588)>999 || gr32(o+0x58C)>999 || gr32(o+0x15E8)>200 || gr32(o+0x57C)>20) continue; LOG("memscan: progress object %08x: area %d, DopingNum %d, TsuyuNum %d, energy %g, fridge %d, open areas %02x seen %02x, fruit kinds %d, [0] %08x\n",o,(i32)gr32(o+0x57C),(i32)gr32(o+0x588),(i32)gr32(o+0x58C),*(float*)GP(o+0x590),(i32)gr32(o+0x15E8),*(u8*)GP(o+0x8F9),*(u8*)GP(o+0x8FA),ok,gr32(o)); n++; p+=196; }
    a=mb.addr+mb.size; }
  LOG("memscan: %d progress objects\n",n); }
/* "pown <name>": every named value with that name, and the strings its owner's fields point at. "mem <addr> <n>": words */
static void pown(const char* line){
  char name[80]; if(sscanf(line,"%*s %79s",name)!=1) return; FILE* f=fopen("pown.txt","w"); if(!f) return;
  for(u64 a=0x08000000u; a<0xC0000000ull; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr; p+0x40<=mb.addr+mb.size; p+=4){
        u32 nm=gr32(p); if(nm<0x09000000u || nm>=0x0A000000u || gr32(p+8)!=nm || gr32(p+0x14)!=(u32)(p-0x34)) continue;
        char t[80]; if(!pname(nm,t,sizeof t) || strcmp(t,name)) continue;
        u32 o=(u32)p-0x34, ow=gr32(o+0x4C); u32 v=gr32(o+0x54); float fv; memcpy(&fv,&v,4); fprintf(f,"%08x own %08x v %g/%d:",o,ow,fv,(i32)v);
        for(int rel=-0x100; rel<0x140 && ow>0x1000; rel+=4){ MemBlock q; mem_query(ow+rel,&q); if(q.state==MS_FREE||!q.size) break; u32 w=gr32(ow+rel); if(w<0x08000000u||w>=0xC0000000u) continue; MemBlock q2; mem_query(w,&q2); if(q2.state==MS_FREE||q2.state==MS_IO||w+32>q2.addr+q2.size) continue;
          char u[64]; int n=0; for(;n<60;n++){ char c=*(char*)GP(w+n); if(c<33||c>126) break; u[n]=c; } u[n]=0; if(n>=3 && !*(char*)GP(w+n)) fprintf(f," %+x=%s",rel,u); }
        fprintf(f,"\n"); }
    a=mb.addr+mb.size; }
  fclose(f); LOG("memscan: pown.txt written\n"); }
static void memdump(const char* line){ unsigned long long a=0; int n=64; if(sscanf(line,"%*s %llx %d",&a,&n)<1) return; FILE* f=fopen("mem.txt","w"); if(!f) return;
  for(int i=0;i<n;i++){ if(i%8==0) fprintf(f,"%s%08llx:",i?"\n":"",a+i*4); MemBlock q; mem_query(a+i*4,&q); if(q.state==MS_FREE||q.state==MS_IO){ fprintf(f," ????????"); continue; } fprintf(f," %08x",gr32(a+i*4)); } fprintf(f,"\n"); fclose(f); LOG("memscan: mem.txt written\n"); }

/* "pset <name> <value>": sets every named tuning value with that name (its vtable says int or float: an int value is
   taken as float when the current one looks like one). a test of what a value does, not a patch */
static void param_set(const char* line){
  char name[80]; double val; if(sscanf(line,"%*s %79s %lf",name,&val)!=2) return; int n=0;
  for(u64 a=0x08000000u; a<0xC0000000ull; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr; p+0x40<=mb.addr+mb.size; p+=4){
        u32 nm=gr32(p); if(nm<0x09000000u || nm>=0x0A000000u || gr32(p+8)!=nm || gr32(p+0x14)!=(u32)(p-0x34)) continue;
        char s[80]; if(!pname(nm,s,sizeof s) || strcmp(s,name)) continue;
        u32 o=(u32)p-0x34, v=gr32(o+0x54); int isf= v>=0x3A000000u || v==0; u32 w; if(isf && v){ float f=(float)val; memcpy(&w,&f,4); } else w=(u32)(i32)val;
        memcpy(GP(o+0x54),&w,4); n++; LOG("memscan: %s at %08x: %08x -> %08x\n",name,o,v,w); }
    a=mb.addr+mb.size; }
  LOG("memscan: %s set in %d places\n",name,n); }
/* "agents" finds the leaders' and Pikmin's movers (position +0x40 +0x50 +0x60, speed +0x70, dt +0x80);
   "agrec <ms> <file>" records their positions each frontend frame for that long, with the real time */
#define AG_MAX 1024
static FILE* g_agf; static u64 g_ag_t0, g_ag_end, g_ag_f0;
static void ag_pos(int i, float* v){ u32 b=g_ag[i]; v[0]=*(float*)GP(b+0x40); v[1]=*(float*)GP(b+0x50); v[2]=*(float*)GP(b+0x60); }
static void agents_find(const char* line){
  g_nag=0;
  for(u64 a=0x10000000u; a<0xC0000000ull && g_nag<AG_MAX; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr; p+0x20<=mb.addr+mb.size && g_nag<AG_MAX; p+=4){
        if(gr32(p)!=0x3E99999Au) continue; u32 dt=gr32(p+4); if(dt!=0x3D088889u && dt!=0x3C888889u && dt!=0x3C088889u) continue;
        if((u32)p<0x7C || *(float*)GP(p-0xC)<1.f || *(float*)GP(p-0xC)>1000.f) continue;   /* speed +0x70 (Pikmin 120-170; others keep the default 2) */
        g_ag[g_nag++]=(u32)p-0x7C; }
    a=mb.addr+mb.size; }
  LOG("memscan: %d movement records\n",g_nag);
  int only=-1; const char* sp=strchr(line,' '); if(sp) only=atoi(sp);   /* "agents N": just mover N, with its body */
  for(int i=0;i<g_nag && (i<24 || only>=0);i++){ if(only>=0 && i!=only) continue; float v[3]; ag_pos(i,v); u32 bd=gr32(g_ag[i]+0x98); if(only>=0 && bd) LOG("memscan:   body %08x velocity@%08x (%g %g %g)\n",bd,bd+0x11C,*(float*)GP(bd+0x11C),*(float*)GP(bd+0x120),*(float*)GP(bd+0x124)); LOG("memscan:   %08x (%g %g %g) speed %g dt %g\n",g_ag[i],v[0],v[1],v[2],*(float*)GP(g_ag[i]+0x70),*(float*)GP(g_ag[i]+0x80)); } }
/* "dts": every stored 1/30 or 1/60 in writable memory with the 10 words before and 4 after, to dts.txt (local output) */
static void dts_dump(void){
  FILE* f=fopen("dts.txt","w"); if(!f) return; int n=0;
  for(u64 a=0x10000000u; a<0xC0000000ull; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W))
      for(u64 p=mb.addr+0x28; p+0x14<=mb.addr+mb.size && n<100000; p+=4){
        u32 dt=gr32(p); if(dt!=0x3D088889u && dt!=0x3C888889u) continue;
        fprintf(f,"%08x:",(u32)p);
        for(int k=-10;k<=4;k++){ u32 w=gr32(p+4*k); float v; memcpy(&v,&w,4); fprintf(f," %08x/%.4g",w,v); }
        fprintf(f,"\n"); n++; }
    a=mb.addr+mb.size; }
  fclose(f); LOG("memscan: %d stored time steps written to dts.txt\n",n); }
/* "anih": floats that advance by exactly 0.5 or 1.0 per presented frame (animation positions are in 30 FPS frames: 1.0 a
   frame at 30, so they should be 0.5 at 60). lists the first ones of each */
static u8* g_ah; static Reg g_ahr[4096]; static int g_nahr; static u64 g_ah_f;
static void anih_start(const char* line){
  unsigned long long lo=0x3F000000, hi=0x56000000; sscanf(line,"%*s %llx %llx",&lo,&hi); u64 tot=0; g_nahr=0;
  for(u64 a=lo; a<hi && g_nahr<4096; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break; u64 e=mb.addr+mb.size>hi? hi : mb.addr+mb.size, st=mb.addr<lo? lo : mb.addr;
    if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W) && e>st){ g_ahr[g_nahr].addr=st; g_ahr[g_nahr].size=e-st; g_ahr[g_nahr].off=tot; tot+=e-st; g_nahr++; }
    a=mb.addr+mb.size; }
  g_ah=malloc(tot? tot : 1); if(!g_ah) return; g_ah_f=g_present_n;
  for(int i=0;i<g_nahr;i++) memcpy(g_ah+g_ahr[i].off,GP(g_ahr[i].addr),g_ahr[i].size);
  LOG("memscan: anih %d regions, %llu MB, taken over %llu frames\n",g_nahr,(unsigned long long)(tot>>20),(unsigned long long)(g_present_n-g_ah_f)); }
static void anih_tick(void){
  if(!g_ah || g_present_n<g_ah_f+16) return; u64 fr=g_present_n-g_ah_f;
  /* steps per presented frame: animations count 30 FPS frames, particle effects usually 60 FPS frames */
  static const float ST[5]={0.25f,0.5f,1.0f,2.0f,4.0f}; int nn[5]={0}; static u32 ex[5][40];
  FILE* f=fopen("anih.txt","w");
  for(int r=0;r<g_nahr;r++) for(u64 o=0;o+4<=g_ahr[r].size;o+=4){ float p, c; memcpy(&p,g_ah+g_ahr[r].off+o,4); memcpy(&c,GP(g_ahr[r].addr+o),4);
    if(!(p>=0.f && p<100000.f && c>p && c<100000.f)) continue; float d=(c-p)/(float)fr; u32 a=(u32)(g_ahr[r].addr+o);
    for(int k=0;k<5;k++) if(fabsf(d-ST[k])<ST[k]*0.06f){ if(nn[k]<40) ex[k][nn[k]]=a; nn[k]++; if(f) fprintf(f,"%g %08x %g %g\n",ST[k],a,p,c); break; } }
  if(f) fclose(f);
  LOG("memscan: anih over %llu frames: per frame 0.25: %d, 0.5: %d, 1.0: %d, 2.0: %d, 4.0: %d (all in anih.txt)\n",(unsigned long long)fr,nn[0],nn[1],nn[2],nn[3],nn[4]);
  free(g_ah); g_ah=NULL; }
#ifdef KOPPILE_PGO_TRAIN
extern int __llvm_profile_write_file(void);   /* the training build (tools/pgo.py): the counts are written every 15 s, the runtime's exit doesn't */
static void pgo_tick(void){ static u64 t; u64 n=plat_ns(); if(!t) t=n; if(n-t>15000000000ull){ t=n; LOG("pgo: counts written (%d)\n",__llvm_profile_write_file()); } }
#else
#define pgo_tick() ((void)0)
#endif
void memscan_tick(void){ pgo_tick();
  anih_tick(); }
/* "agrec obj <addr> <frames> <file>": an object, the blocks it points to and the blocks those point to, recorded every game
   frame as the words that changed (a debugging aid: finds per-creature counters). file: regions, first copy, then per
   frame 0xFFFFFFFF, count, (word index, value) pairs */
#define OR_MAX 4096
static FILE* g_orf; static u32 g_or_a[OR_MAX], g_or_n[OR_MAX], g_or_off[OR_MAX]; static int g_nor; static u32* g_or_prev; static u32 g_or_words; static int g_or_left;
static int or_ok(u32 a, u32 n){ MemBlock q; mem_query(a,&q); return a>=0x10000000u && !(a&3) && q.size && q.state!=MS_FREE && q.state!=MS_IO && (q.perm&PERM_W) && a+n<=q.addr+q.size; }
static void or_add(u32 a, u32 n){ if(g_nor>=OR_MAX || !or_ok(a,n)) return; for(int i=0;i<g_nor;i++) if(g_or_a[i]==a) return; g_or_a[g_nor]=a; g_or_n[g_nor]=n; g_or_off[g_nor]=g_or_words; g_or_words+=n/4; g_nor++; }
static void objrec_start(const char* line){
  unsigned long long a=0; int fr=1800; char fn[100]="objrec.bin"; if(sscanf(line,"%*s %llx %d %99s",&a,&fr,fn)<1 || g_orf) return;
  g_nor=0; g_or_words=0; or_add((u32)a,0x1000);
  for(int depth=0, from=0; depth<2; depth++){ int to=g_nor;
    for(int r=from;r<to;r++) for(u32 o=0;o<g_or_n[r];o+=4) or_add(gr32(g_or_a[r]+o), depth? 0x200 : 0x400);
    from=to; }
  g_or_prev=malloc(g_or_words*4ull); g_orf=fopen(fn,"wb"); if(!g_or_prev || !g_orf){ if(g_orf) fclose(g_orf); g_orf=NULL; return; }
  fwrite(&g_nor,4,1,g_orf); for(int i=0;i<g_nor;i++){ fwrite(&g_or_a[i],4,1,g_orf); fwrite(&g_or_n[i],4,1,g_orf); }
  for(int i=0;i<g_nor;i++) memcpy(g_or_prev+g_or_off[i],GP(g_or_a[i]),g_or_n[i]);
  fwrite(g_or_prev,4,g_or_words,g_orf); g_or_left=fr;
  LOG("memscan: objrec %d blocks, %u words, %d frames\n",g_nor,g_or_words,fr); }
static void objrec_frame(void){
  if(!g_orf) return; static u32 buf[2*65536]; int n=0;
  for(int i=0;i<g_nor;i++){ u32* p=(u32*)GP(g_or_a[i]); u32* q=g_or_prev+g_or_off[i];
    for(u32 k=0;k<g_or_n[i]/4;k++) if(p[k]!=q[k]){ q[k]=p[k]; if(n<65536){ buf[2*n]=g_or_off[i]+k; buf[2*n+1]=p[k]; n++; } } }
  u32 h[2]={0xFFFFFFFFu,(u32)n}; fwrite(h,4,2,g_orf); fwrite(buf,8,n,g_orf);
  if(--g_or_left<=0){ fclose(g_orf); g_orf=NULL; free(g_or_prev); g_or_prev=NULL; LOG("memscan: objrec done\n"); } }
/* "agrec watch <addr>": a hardware write breakpoint on one guest word in every thread; each write logs the code DLL
   address (at its preferred base 0x180000000, for llvm-nm) and the new value, up to 64 times */
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
static u64 g_w_host; static volatile LONG g_w_n; static u64 g_w_mod;
static LONG CALLBACK w_handler(EXCEPTION_POINTERS* e){
  if(e->ExceptionRecord->ExceptionCode!=EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6&1)) return EXCEPTION_CONTINUE_SEARCH;
  e->ContextRecord->Dr6=0; LONG n=InterlockedIncrement(&g_w_n);
  if(n<=64){ u64 r=e->ContextRecord->Rip; char st[200]; int sl=0; u64* sp=(u64*)e->ContextRecord->Rsp;   /* code addresses on the stack: likely callers */
    for(int i=0,k=0;i<400 && k<8;i++){ u64 v=sp[i]; if(v>g_w_mod && v<g_w_mod+0x40000000ull){ sl+=snprintf(st+sl,sizeof st-sl," %llx",(unsigned long long)(v-g_w_mod+0x180000000ull)); k++; } }
    st[sl]=0; LOG("watch: write %ld at %llx value %u stack%s\n",n,(unsigned long long)(r-g_w_mod+0x180000000ull),*(u32*)g_w_host,st); }
  if(n==64){ e->ContextRecord->Dr7&=~3ull; }
  return EXCEPTION_CONTINUE_EXECUTION; }
static void watch_start(const char* line){
  unsigned long long a=0; if(sscanf(line,"%*s %llx",&a)!=1) return; extern char g_exename[];
  char dll[400]; snprintf(dll,sizeof dll,"%s_code.dll",g_exename); g_w_mod=(u64)GetModuleHandleA(dll);
  g_w_host=(u64)GP(a); g_w_n=0; static int vh; if(!vh){ AddVectoredExceptionHandler(1,w_handler); vh=1; }
  HANDLE s=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0); THREADENTRY32 t; t.dwSize=sizeof t; int n=0;
  for(BOOL ok=Thread32First(s,&t); ok; ok=Thread32Next(s,&t)){
    if(t.th32OwnerProcessID!=GetCurrentProcessId() || t.th32ThreadID==GetCurrentThreadId()) continue;
    HANDLE h=OpenThread(THREAD_GET_CONTEXT|THREAD_SET_CONTEXT|THREAD_SUSPEND_RESUME,FALSE,t.th32ThreadID); if(!h) continue;
    SuspendThread(h); CONTEXT c; memset(&c,0,sizeof c); c.ContextFlags=CONTEXT_DEBUG_REGISTERS;
    if(GetThreadContext(h,&c)){ c.Dr0=g_w_host; c.Dr7=(c.Dr7&~0xF0003ull)|1ull|(1ull<<16)|(3ull<<18); if(SetThreadContext(h,&c)) n++; }
    ResumeThread(h); CloseHandle(h); }
  CloseHandle(s); LOG("watch: %08llx (host %llx) in %d threads\n",a,(unsigned long long)g_w_host,n); }
#else
static void watch_start(const char* line){ (void)line; }
#endif
/* one line per game frame, on the game's own thread as it hands the frame over (present_koppile.c) */
void memscan_frame(void){
  objrec_frame();
  if(!g_agf) return; u64 now=plat_ns();
  fprintf(g_agf,"%.5f",(now-g_ag_t0)*1e-9);
  for(int i=0;i<g_nag;i++){ float v[3]; ag_pos(i,v); fprintf(g_agf,",%.3f,%.3f,%.3f",v[0],v[1],v[2]); }
  fprintf(g_agf,"\n");
  if(now>=g_ag_end){ fclose(g_agf); g_agf=NULL; LOG("memscan: recording done, %.1f frames a second presented\n",(double)(g_present_n-g_ag_f0)/((now-g_ag_t0)*1e-9)); } }

void memscan_cmd(const char* line){
  if(!strncmp(line,"hfr",3)){ extern void interp_cmd(const char*); interp_cmd(line); return; }
  if(!strncmp(line,"params",6)){ params_dump(); return; }
  if(!strncmp(line,"pset",4)){ param_set(line); return; }
  if(!strncmp(line,"anih",4)){ anih_start(line); return; }
  if(!strncmp(line,"dts",3)){ dts_dump(); return; }
  if(!strncmp(line,"agents",6)){ agents_find(line); return; }
  if(!strncmp(line,"sgp",3)){ sgp_find(); return; }
  if(!strncmp(line,"game",4)){ extern void game_report(void); game_report(); return; }
  if(!strncmp(line,"movers",6)){ movers_dump(); return; }
  if(!strncmp(line,"agrec obj ",10)){ objrec_start(line+6); return; }
  if(!strncmp(line,"agrec watch ",12)){ watch_start(line+6); return; }   /* "agrec obj <addr> <frames> <file>" */
  if(!strncmp(line,"pown",4)){ pown(line); return; } if(!strncmp(line,"mem ",4)){ memdump(line); return; }
  if(!strncmp(line,"agrec",5)){ unsigned ms=3000; char fn[100]="agents.csv"; sscanf(line,"%*s %u %99s",&ms,fn); if(g_agf) return;
    g_ag_f0=g_present_n; g_agf=fopen(fn,"w"); g_ag_t0=plat_ns(); g_ag_end=g_ag_t0+ms*1000000ull; return; }
  char cmd[16]={0}, op[16]={0};
  if(sscanf(line,"%15s %15s",cmd,op)<1) return;
  if(!strcmp(op,"range")||!strcmp(op,"frange")) sscanf(line,"%*s %*s %lf %lf",&g_rlo,&g_rhi);
  if(!strcmp(cmd,"msnap")){
    unsigned long long lo=0x08000000, hi=0xC0000000ull; sscanf(line,"%*s %llx %llx",&lo,&hi);
    free(g_snap); g_snap=NULL; g_nregs=0; u64 total=0;
    for(u64 a=lo; a<hi && g_nregs<4096; ){ MemBlock mb; mem_query(a,&mb); if(!mb.size) break;
      u64 s= mb.addr<lo? lo : mb.addr, e= mb.addr+mb.size>hi? hi : mb.addr+mb.size;
      if(mb.state!=MS_FREE && mb.state!=MS_IO && (mb.perm&PERM_W) && e>s){ g_regs[g_nregs].addr=s; g_regs[g_nregs].size=e-s; g_regs[g_nregs].off=total; total+=e-s; g_nregs++; }
      a=mb.addr+mb.size; }
    g_snap=malloc(total? total : 1); if(!g_snap){ LOG("memscan: no memory for %llu MB\n",(unsigned long long)(total>>20)); return; }
    for(int i=0;i<g_nregs;i++) memcpy(g_snap+g_regs[i].off,GP(g_regs[i].addr),g_regs[i].size);
    g_snap_lo=lo; g_snap_hi=hi; g_frames0=g_present_n; g_have=1; g_cn=0;
    LOG("memscan: snapshot of %d regions, %llu MB\n",g_nregs,(unsigned long long)(total>>20)); return; }
  if(!strcmp(cmd,"mfil")){
    u64 fr=g_present_n-g_frames0; g_frames0=g_present_n; u64 kept=0;
    u64 slack= g_have==1? 400 : 3;   /* the first pass reads gigabytes while the game keeps running */
    #define TEST(prev,cur,prate,keep,nrate) do{ \
      u32 p_=(prev), c_=(cur); float pf_, cf_; memcpy(&pf_,&p_,4); memcpy(&cf_,&c_,4); float r_=0; int k_=0; \
      if(!strcmp(op,"delta")){ u32 up_=c_-p_, dn_=p_-c_; k_= (up_+3>=fr && up_<=fr+slack) || (dn_+3>=fr && dn_<=fr+slack); } \
      else if(!strcmp(op,"same")) k_= c_==p_; else if(!strcmp(op,"changed")) k_= c_!=p_; \
      else if(!strcmp(op,"inc")) k_= c_>p_; else if(!strcmp(op,"dec")) k_= c_<p_; \
      else if(!strcmp(op,"range")) k_= c_>=g_rlo && c_<=g_rhi; \
      else if(!strcmp(op,"frange")) k_= isfinite(cf_) && cf_>=g_rlo && cf_<=g_rhi; \
      else if(!strcmp(op,"frate")){ if(isfinite(pf_)&&isfinite(cf_)&&cf_!=pf_&&fr){ r_=(cf_-pf_)/(float)fr; k_= fabsf(r_)>1e-7f && fabsf(r_)<1e3f; } } \
      else if(!strcmp(op,"frate2")){ if(isfinite(pf_)&&isfinite(cf_)&&fr){ r_=(cf_-pf_)/(float)fr; k_= (prate)!=0 && fabsf(r_-(prate))<=fabsf(prate)*0.02f; } } \
      keep=k_; nrate=r_; }while(0)
    if(op[0]=='d' && op[1]!='e'){   /* dinc / ddec / dsame: 8-byte aligned doubles */
      if(g_have==1){ g_cn=0;
        for(int i=0;i<g_nregs;i++) for(u64 o=(g_regs[i].addr&4)? 4 : 0; o+8<=g_regs[i].size; o+=8){ double pv, cv; memcpy(&pv,g_snap+g_regs[i].off+o,8); memcpy(&cv,GP(g_regs[i].addr+o),8);
          if(dtest(op,pv,cv)){ u32 w2[2]; memcpy(w2,&cv,8); push((u32)(g_regs[i].addr+o),w2[0],0); g_c[g_cn-1].hi=w2[1]; } }
        free(g_snap); g_snap=NULL; g_have=2; kept=g_cn; }
      else if(g_have==2){ u64 w=0;
        for(u64 i=0;i<g_cn;i++){ double pv, cv; u32 w2[2]={g_c[i].val,g_c[i].hi}; memcpy(&pv,w2,8); memcpy(&cv,GP(g_c[i].addr),8);
          if(dtest(op,pv,cv)){ g_c[w]=g_c[i]; memcpy(w2,&cv,8); g_c[w].val=w2[0]; g_c[w].hi=w2[1]; w++; } }
        g_cn=w; kept=w; }
      LOG("memscan: %s over %llu frames: %llu candidates\n",op,(unsigned long long)fr,(unsigned long long)kept); return; }
    if(g_have==1){
      g_cn=0;
      for(int i=0;i<g_nregs;i++) for(u64 o=0;o+4<=g_regs[i].size;o+=4){ u32 pv; memcpy(&pv,g_snap+g_regs[i].off+o,4); u32 cv=gr32(g_regs[i].addr+o);
        int k; float nr; TEST(pv,cv,0.0f,k,nr); if(k){ push((u32)(g_regs[i].addr+o),cv,nr); } }
      free(g_snap); g_snap=NULL; g_have=2; kept=g_cn; }
    else if(g_have==2){
      u64 w=0; for(u64 i=0;i<g_cn;i++){ u32 cv=gr32(g_c[i].addr); int k; float nr; TEST(g_c[i].val,cv,g_c[i].rate,k,nr);
        if(k){ g_c[w]=g_c[i]; g_c[w].val=cv; if(!strcmp(op,"frate")||!strcmp(op,"frate2")) g_c[w].rate=nr; w++; } }
      g_cn=w; kept=w; }
    LOG("memscan: %s over %llu frames: %llu candidates\n",op,(unsigned long long)fr,(unsigned long long)kept); return; }
  if(!strcmp(cmd,"mlist")){ int n=40; sscanf(line,"%*s %d",&n);
    for(u64 i=0;i<g_cn && i<(u64)n;i++){ float f; memcpy(&f,&g_c[i].val,4); double d; u32 w2[2]={g_c[i].val,g_c[i].hi}; memcpy(&d,w2,8);
      LOG("memscan: %08x = %08x (%u, %g) rate %g double %.9g\n",g_c[i].addr,g_c[i].val,g_c[i].val,f,g_c[i].rate,d); }
    return; }
}
