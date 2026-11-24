/* Koppile game patches: changes to the game's own data, applied right after each module loads, before the game
   runs. Part of Koppile (AGPL-3.0).

   Patch files (patches/*.txt next to the exe, copied from the repo's patches/ folder) hold groups:
     [fps60]
     main 0148BAF4 3D088889 3C888889   ; module, offset in the module, the 1.1.3 word, the new word
     swap 1                            ; present interval to use instead of the game's
   A group is on when the .ini turns it on (fps_mode=60 -> [fps60]). Every line checks the old word first: if it
   doesn't match (not 1.1.3), nothing from that group is applied and the log says why. */
#include "rt.h"
#include <ctype.h>
#include <string.h>

int g_fps_mode=30;   /* fps_mode in the .ini: 30 (the game's own) or 60 */

typedef struct { char mod[16]; u32 off, old, neu; } PLine;

static int group_on(const char* g){
  if(!strcmp(g,"fps60")) return g_fps_mode==60;
  return 0; }

static void apply_group(const char* file, const char* group, PLine* pl, int n, int swap, const char* modname, u64 base){
  int mine=0; for(int i=0;i<n;i++) if(!strcmp(pl[i].mod,modname)) mine++;
  if(!mine && !swap) return;
  for(int i=0;i<n;i++){ if(strcmp(pl[i].mod,modname)) continue;
    u32 v; memcpy(&v,GP(base+pl[i].off),4);
    if(v!=pl[i].old && v!=pl[i].neu){ LOG("patch [%s] %s: %s+%X is %08X, not %08X: not update 1.1.3, the group is skipped\n",group,file,modname,pl[i].off,v,pl[i].old); return; } }
  for(int i=0;i<n;i++){ if(strcmp(pl[i].mod,modname)) continue; memcpy(GP(base+pl[i].off),&pl[i].neu,4); }
  if(mine) LOG("patch [%s]: %d words in %s\n",group,mine,modname);
  if(swap && !strcmp(modname,"main")){ extern volatile int g_swap_force; g_swap_force=swap; LOG("patch [%s]: present interval %d\n",group,swap); } }

static void apply_file(const char* path, const char* modname, u64 base){
  FILE* f=fopen(path,"rb"); if(!f) return;
  char line[512], group[64]=""; PLine pl[256]; int n=0, swap=0;
  for(;;){
    char* got=fgets(line,sizeof line,f);
    char* c= got? strchr(line,';') : NULL; if(c) *c=0; c= got? strchr(line,'#') : NULL; if(c) *c=0;
    if(!got || line[0]=='['){
      if(group[0] && group_on(group)) apply_group(path,group,pl,n,swap,modname,base);
      if(!got) break;
      char* e=strchr(line,']'); if(e) *e=0; snprintf(group,sizeof group,"%s",line+1); n=0; swap=0; continue; }
    char m[16]; unsigned off, old, neu; int s;
    if(sscanf(line," swap %d",&s)==1) swap=s;
    else if(sscanf(line," %15s %x %x %x",m,&off,&old,&neu)==4 && n<256){ snprintf(pl[n].mod,sizeof pl[n].mod,"%s",m); pl[n].off=off; pl[n].old=old; pl[n].neu=neu; n++; }
  }
  fclose(f); }

void koppile_patches_apply(const char* modname, u64 base){
  /* patches/ next to the exe (the working folder) */
  const char* files[]={"patches/fps60.txt"};
  for(size_t i=0;i<sizeof files/sizeof files[0];i++) apply_file(files[i],modname,base); }
