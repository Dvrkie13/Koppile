/* Koppile mods: folders in mods/ next to the exe, each with a romfs/ inside, laid over the game's own RomFS when it's
   built. mods/mods.txt holds the order (the launcher writes it): "on|name" lines, the top one wins. Nothing of the game's
   own data is changed. Included by svc_fs.c only, after its folder and file lists (dn, fn). Part of Koppile (AGPL-3.0). */
#include <windows.h>
static struct { char pre[1100]; size_t len; } g_mods[128]; static int g_nmods; static int g_modfiles, g_modnew;

static int mods_dir(int parent, const char* name){        /* the folder called name in parent, made if it isn't there */
  int last=-1; for(int c=dn[parent].first_child;c>=0;c=dn[c].next_sib){ if(!_stricmp(dn[c].name,name)) return c; last=c; }
  int d=add_dir(name,parent); if(last<0) dn[parent].first_child=d; else dn[last].next_sib=d; return d; }
static void mods_file(int parent, const char* name, u64 size, const char* host){
  int last=-1; for(int f=dn[parent].first_file;f>=0;f=fn[f].next_sib){ if(!_stricmp(fn[f].name,name)){ free(fn[f].host); fn[f].host=strdup(host); fn[f].size=size; g_modfiles++; return; } last=f; }
  int f=add_file(name,parent,size,host); if(last<0) dn[parent].first_file=f; else fn[last].next_sib=f; g_modfiles++; g_modnew++; }
static void mods_scan(const char* host, int di, int depth){
  PDir d; if(depth>16 || plat_dir_open(&d,host)) return; char p[2048];
  while(plat_dir_next(&d)){ if(snprintf(p,sizeof p,"%s/%s",host,d.name)>=(int)sizeof p) continue;
    if(d.is_dir) mods_scan(p,mods_dir(di,d.name),depth+1); else mods_file(di,d.name,d.size,p); }
  plat_dir_close(&d); }

static void mods_apply(void){
  extern char g_exedir[]; char p[1200], l[600]; snprintf(p,sizeof p,"%smods/mods.txt",g_exedir);
  FILE* f=fopen(p,"rb"); if(!f) return; static char names[128][300]; int n=0;
  while(n<128 && fgets(l,sizeof l,f)){ l[strcspn(l,"\r\n")]=0; if(strncmp(l,"on|",3)) continue; const char* q=l+3;
    if(!*q || strpbrk(q,"/\\:") || !strcmp(q,"..")) continue;
    /* the list is UTF-8, the runtime's file functions use the system's code page */
    wchar_t w[300]; if(MultiByteToWideChar(CP_UTF8,0,q,-1,w,300) && WideCharToMultiByte(CP_ACP,0,w,-1,names[n],300,NULL,NULL)) n++; }
  fclose(f);
  for(int i=n-1;i>=0;i--){                                  /* lowest first, so the top of the list ends up on top */
    snprintf(g_mods[g_nmods].pre,sizeof g_mods[0].pre,"%smods/%s/romfs",g_exedir,names[i]);
    if(!plat_is_dir(g_mods[g_nmods].pre)){ LOG("mods: %s has no romfs folder, nothing to do\n",names[i]); continue; }
    g_mods[g_nmods].len=strlen(g_mods[g_nmods].pre); g_modfiles=g_modnew=0; mods_scan(g_mods[g_nmods].pre,0,0); g_nmods++;
    LOG("mods: %s: %d files (%d new)\n",names[i],g_modfiles,g_modnew); } }

/* a file's path inside the RomFS, wherever it comes from */
static const char* mods_rel(const char* path){
  for(int i=0;i<g_nmods;i++) if(!strncmp(path,g_mods[i].pre,g_mods[i].len) && path[g_mods[i].len]=='/') return path+g_mods[i].len;
  return strlen(path)>=g_romdir_len? path+g_romdir_len : path; }
