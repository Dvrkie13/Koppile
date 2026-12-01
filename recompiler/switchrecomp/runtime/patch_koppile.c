/* Koppile game patches: changes to the game's own data, applied right after each module loads, before the game
   runs. Part of Koppile (AGPL-3.0).

   Patch files (patches/*.txt next to the exe, copied from the repo's patches/ folder) hold groups:
     [fps60]
     main 0148BAF4 3D088889 3C888889   ; module, offset in the module, the 1.1.3 word, the new word
     frames 2                          ; multiply the named values that count frames (frames_koppile.c)
     swap 1                            ; present interval to use instead of the game's
     imm 00C005DC 41F00000 42700000    ; an immediate baked into the code: offset in main of the vmov.f32 #30.0 or
                                       ; of the movt, the old value, the new one (movt: only the top half changes),
                                       ; or 3F800000 and a factor for the sites in a32.py's KSCALE
   A group is on when the .ini turns it on (fps_mode=60 -> [fps60]). Every line checks the old word first: if it
   doesn't match (not 1.1.3), nothing from that group is applied and the log says why. */
#include "rt.h"
#include <ctype.h>
#include <string.h>

int g_fps_mode=30;   /* fps_mode in the .ini: 30 (the game's own), 60 or 120 */
/* immediates: the recompiler emits the game's vmov.f32 #30.0 and some movt as old ^ swr_kimm[instruction index], a
   table the code module exports, all zero unless a patch sets a site ("imm" lines) */
#ifdef _WIN32
#include <windows.h>
static u32* kimm_table(void){
  extern char g_exename[];
  char dll[400]; snprintf(dll,sizeof dll,"%s_code.dll",g_exename);
  HMODULE h=GetModuleHandleA(dll); u32* p= h? (u32*)GetProcAddress(h,"swr_kimm") : NULL;
  if(!p) LOG("patch: %s has no swr_kimm (recompiled before it existed): the imm lines are skipped\n",dll);
  return p; }
#else
static u32* kimm_table(void){ return NULL; }
#endif

typedef struct { char mod[16]; u32 off, old, neu; int imm; } PLine;
#define PL_MAX 1024

static int group_on(const char* g){
  if(!strcmp(g,"fps60")) return g_fps_mode==60 || g_fps_mode==120;
  return 0; }

/* is the instruction at this offset the immediate the line says? */
static int imm_ok(u32 w, u32 old){
  if((w&0x0FBF0FFFu)==0x0EB30A0Eu) return old==0x41F00000u;                        /* vmov.f32 sd, #30.0 */
  if((w&0x0FF00000u)==0x03400000u) return (((w>>4)&0xF000u)|(w&0xFFFu))==old>>16;   /* movt */
  if(old==0x3F800000u) return (w&0x0F300F00u)==0x0D100A00u || (w&0x0FBF0FFFu)==0x0EB70A00u;   /* a scaled site (a32.py KSCALE): vldr sd / vmov.f32 sd, #1.0 */
  return 0; }
static int g_grp_frames;
/* 120: every line of fps60 is a factor of exactly 2 or 1/2, so it's applied a second time over */
static u32 again(u32 old, u32 neu){ if(g_fps_mode!=120) return neu; float a,b; memcpy(&a,&old,4); memcpy(&b,&neu,4); float r=b/a; if(r!=2.f && r!=.5f){ LOG("patch: a factor of %g, not 2 or 1/2: left as at 60\n",r); return neu; } b*=r; memcpy(&neu,&b,4); return neu; }
static void apply_group(const char* file, const char* group, PLine* pl, int n, int swap, const char* modname, u64 base){
  int mine=0; for(int i=0;i<n;i++) if(!strcmp(pl[i].mod,modname)) mine++;
  if(!mine && !swap) return;
  for(int i=0;i<n;i++){ if(strcmp(pl[i].mod,modname)) continue;
    u32 v; memcpy(&v,GP(base+pl[i].off),4);
    if(pl[i].imm? !imm_ok(v,pl[i].old) : (v!=pl[i].old && v!=pl[i].neu)){ LOG("patch [%s] %s: %s+%X is %08X, not %08X: not update 1.1.3, the group is skipped\n",group,file,modname,pl[i].off,v,pl[i].old); return; } }
  u32* tab=NULL; int nimm=0; for(int i=0;i<n;i++) if(pl[i].imm && !strcmp(pl[i].mod,modname)) nimm++;
  if(nimm) tab=kimm_table();
  for(int i=0;i<n;i++){ if(strcmp(pl[i].mod,modname)) continue;
    if(!pl[i].imm) memcpy(GP(base+pl[i].off),&pl[i].neu,4);
    else if(tab && pl[i].off/4<0x440000u) tab[pl[i].off/4]=pl[i].old^pl[i].neu; }
  if(mine) LOG("patch [%s]: %d words and %d immediates in %s\n",group,mine-nimm,tab?nimm:0,modname);
  if(g_fps_mode==120 && g_grp_frames==2) g_grp_frames=4;
  if(g_grp_frames>1 && !strcmp(modname,"main")){ extern void koppile_frames_start(int,u64); koppile_frames_start(g_grp_frames,base); }
  if(swap && !strcmp(modname,"main")){ extern volatile int g_swap_force; g_swap_force=swap; LOG("patch [%s]: present interval %d\n",group,swap); } }

static void apply_file(const char* path, const char* modname, u64 base){
  FILE* f=fopen(path,"rb"); if(!f) return;
  char line[512], group[64]=""; static PLine pl[PL_MAX]; int n=0, swap=0;
  for(;;){
    char* got=fgets(line,sizeof line,f);
    char* c= got? strchr(line,';') : NULL; if(c) *c=0; c= got? strchr(line,'#') : NULL; if(c) *c=0;
    if(!got || line[0]=='['){
      if(group[0] && group_on(group)) apply_group(path,group,pl,n,swap,modname,base);
      if(!got) break;
      char* e=strchr(line,']'); if(e) *e=0; snprintf(group,sizeof group,"%s",line+1); n=0; swap=0; g_grp_frames=0; continue; }
    char m[16]; unsigned off, old, neu; int s;
    if(sscanf(line," swap %d",&s)==1) swap=s;
    else if(sscanf(line," frames %d",&s)==1) g_grp_frames=s;
    else if(sscanf(line," imm %x %x %x",&off,&old,&neu)==3 && n<PL_MAX){ strcpy(pl[n].mod,"main"); pl[n].off=off; pl[n].old=old; pl[n].neu=again(old,neu); pl[n].imm=1; n++; }
    else if(sscanf(line," %15s %x %x %x",m,&off,&old,&neu)==4 && n<PL_MAX){ pl[n].imm=0; snprintf(pl[n].mod,sizeof pl[n].mod,"%s",m); pl[n].off=off; pl[n].old=old; pl[n].neu=again(old,neu); n++; }
  }
  fclose(f); }

void koppile_patches_apply(const char* modname, u64 base){
  /* patches/ next to the exe (the working folder) */
  if(!strcmp(modname,"main")){ extern void koppile_hook_start(u64); koppile_hook_start(base); }
  const char* files[]={"patches/fps60.txt"};
  for(size_t i=0;i<sizeof files/sizeof files[0];i++) apply_file(files[i],modname,base); }
