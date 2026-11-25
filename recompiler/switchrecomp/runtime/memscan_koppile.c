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
void memscan_cmd(const char* line){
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
