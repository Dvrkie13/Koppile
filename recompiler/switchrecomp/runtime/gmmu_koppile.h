/* Koppile: an index for gmmu_aliases (which GPU ranges show these guest bytes). It went through every mapped run on each
   of the tens of thousands of questions a frame asks: 46% of the GPU thread in two-player Story. The runs' starts and ends
   cut guest memory into intervals; each interval lists the runs over all of it, so a question looks up its first interval
   by bisection and reads a few entries. Rebuilt on the first question after a mapping changed. The answers are the same,
   in another order (nothing depends on it). Included by nvdrv.c only, under g_runs_lk. Part of Koppile (AGPL-3.0). */
static int g_al_stale=1; static u64* g_al_bound; static u32 *g_al_first, *g_al_cover, *g_al_seen; static u32 g_al_nb, g_al_q, g_al_capb, g_al_capc, g_al_caps; static int g_al_bad;
static u32 g_al_builds;
static int al_cmp(const void* a, const void* b){ u64 x=*(const u64*)a, y=*(const u64*)b; return x<y? -1 : x>y; }
static u32 al_find(u64 a){   /* the last bound <= a; bound[0] <= a */
  u32 lo=0, hi=g_al_nb; while(hi-lo>1){ u32 m=(lo+hi)/2; if(g_al_bound[m]<=a) lo=m; else hi=m; } return lo; }
static void al_build(void){
  g_al_stale=0; g_al_bad=0; g_al_builds++; g_al_nb=0; if(!g_nruns) return;
  if(2*g_nruns+1>g_al_capb){ g_al_capb=4*g_nruns+64; g_al_bound=realloc(g_al_bound,g_al_capb*sizeof(u64)); g_al_first=realloc(g_al_first,(g_al_capb+1)*sizeof(u32)); }
  if(g_nruns>g_al_caps){ g_al_caps=2*g_nruns+64; g_al_seen=realloc(g_al_seen,g_al_caps*sizeof(u32)); }
  if(!g_al_bound || !g_al_first || !g_al_seen){ g_al_bad=1; return; }
  memset(g_al_seen,0,g_nruns*sizeof(u32)); g_al_q=0;
  u32 n=0; for(u32 i=0;i<g_nruns;i++){ g_al_bound[n++]=g_runs[i].cpu; g_al_bound[n++]=g_runs[i].cpu+g_runs[i].size; }
  qsort(g_al_bound,n,sizeof(u64),al_cmp); u32 m=0; for(u32 i=0;i<n;i++) if(!m || g_al_bound[m-1]!=g_al_bound[i]) g_al_bound[m++]=g_al_bound[i]; g_al_nb=m;
  memset(g_al_first,0,(m+1)*sizeof(u32));
  u64 tot=0;   /* how many runs cover each interval, then where its list starts */
  for(u32 i=0;i<g_nruns;i++){ u32 a=al_find(g_runs[i].cpu), b=al_find(g_runs[i].cpu+g_runs[i].size); tot+=b-a; if(tot>4000000){ g_al_bad=1; return; } for(u32 k=a;k<b;k++) g_al_first[k+1]++; }
  for(u32 k=0;k<m;k++) g_al_first[k+1]+=g_al_first[k];
  if(tot>g_al_capc){ g_al_capc=(u32)tot*2+256; g_al_cover=realloc(g_al_cover,g_al_capc*sizeof(u32)); if(!g_al_cover){ g_al_capc=0; g_al_bad=1; return; } }
  for(u32 i=g_nruns;i-->0;){ u32 a=al_find(g_runs[i].cpu), b=al_find(g_runs[i].cpu+g_runs[i].size); for(u32 k=a;k<b;k++) g_al_cover[--g_al_first[k+1]]=i; }
  /* each list's start moved down by its own length: first[k+1] is now list k's start */
  for(u32 k=0;k<m;k++) g_al_first[k]=g_al_first[k+1]; g_al_first[m]=(u32)tot; }
/* test aid: SWR_ALIAS_CHECK=1 answers each question both ways and compares */
typedef struct { void (*fn)(void*,u64,u64); void* ctx; u64 n, sum; } AlChk;
static void al_chk_fn(void* c, u64 g, u64 n){ AlChk* a=c; a->n++; a->sum+=g*31+n; a->fn(a->ctx,g,n); }
static int al_query_(u64 cpu, u64 size, void (*fn)(void*,u64,u64), void* ctx);
static int al_query(u64 cpu, u64 size, void (*fn)(void*,u64,u64), void* ctx){
  static int on=-1; if(on<0) on=getenv("SWR_ALIAS_CHECK")!=NULL; if(!on) return al_query_(cpu,size,fn,ctx);
  AlChk a={fn,ctx,0,0}; int r=al_query_(cpu,size,al_chk_fn,&a); if(!r) return 0;
  u64 n=0, sum=0, e=cpu+size; for(u32 i=0;i<g_nruns;i++){ const GRun* q=&g_runs[i]; u64 lo= q->cpu>cpu? q->cpu : cpu, hi= q->cpu+q->size<e? q->cpu+q->size : e; if(lo<hi){ n++; sum+=(q->gva+(lo-q->cpu))*31+(hi-lo); } }
  static u64 tot, bad; tot++; if(n!=a.n || sum!=a.sum) bad++; if(tot%2000000==0) LOG("gmmu: %llu questions checked, %llu wrong, %u runs, %u intervals, %u builds\n",(unsigned long long)tot,(unsigned long long)bad,g_nruns,g_al_nb,g_al_builds);
  return r; }
static int al_query_(u64 cpu, u64 size, void (*fn)(void*,u64,u64), void* ctx){   /* 0: no index, the caller goes through the runs */
  if(g_al_stale) al_build(); if(g_al_bad) return 0; u64 e=cpu+size; if(!g_al_nb || e<=g_al_bound[0]) return 1;
  if(++g_al_q==0){ memset(g_al_seen,0,g_nruns*sizeof(u32)); g_al_q=1; }
  u32 k= cpu<=g_al_bound[0]? 0 : al_find(cpu);
  for(;k+1<g_al_nb && g_al_bound[k]<e;k++) for(u32 j=g_al_first[k];j<g_al_first[k+1];j++){ u32 i=g_al_cover[j]; if(g_al_seen[i]==g_al_q) continue; g_al_seen[i]=g_al_q;
    const GRun* r=&g_runs[i]; u64 lo= r->cpu>cpu? r->cpu : cpu, hi= r->cpu+r->size<e? r->cpu+r->size : e; if(lo<hi) fn(ctx,r->gva+(lo-r->cpu),hi-lo); }
  return 1; }
