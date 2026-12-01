/* Koppile: the menu's Gameplay, Cheats and Silly tabs, and what they do to the running game. Part of Koppile (AGPL-3.0). */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menu_koppile.h"

const Row GAMEPLAY_ROWS[]={
  {R_TOG,"Pause when window loses focus","pause_unfocused"},
  {R_END}};
const Row CHEAT_ROWS[]={
  {R_WARN,"Cheats can affect your save. Back up first.",NULL,"Open save manager"},
  {R_END}};
const Row SILLY_ROWS[]={
  {R_END}};

void game_option(const char* k, const char* v){ (void)k; (void)v; }
void game_button(const char* l){ (void)l; }
void game_confirmed(int id){ (void)id; }
void game_tick(void){}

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
