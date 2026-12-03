/* Koppile: the in-game settings menu (F1), drawn over the game's frame through the renderer's overlay (ui.h quads).
   The approved design is docs/settings/settings.html; numbers here are its pixels (a 1280x720 stage). Every shape is
   drawn by menu_draw_koppile.c, nothing comes from the game. Part of Koppile (AGPL-3.0).

   The frontend thread handles input and draws the picture when something changed; the renderer's present takes it as an
   atlas (overlay_draw) and only moves and fades the pieces: the device, the screen's content, the CRT line. */
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "menu_koppile.h"
#include "menu_draw_koppile.h"

/* ------------------------------------------------------------ state */
enum { ST_CLOSED, ST_OPENING, ST_OPEN, ST_CLOSING };
static volatile int g_st; static u64 g_st_t, g_closed_t; static volatile int g_release;   /* waiting for held keys after closing */
static volatile int g_dirty=1; static int g_tab, g_page, g_focus, g_sub, g_kbnav, g_padnav; static float g_scroll, g_maxscroll;
static char g_toast[160]; static u64 g_toast_t;
static float g_mx=-1, g_my=-1; static int g_hover=-1, g_drag=-1;
volatile int g_menu_capture;
enum { POP_NONE, POP_LIST, POP_COLOR, POP_CONFIRM }; static int g_pop, g_pop_row, g_pop_sel; static char g_pop_text[200], g_pop_yes[40], g_pop_key[40];
static int g_pop_id, g_pop_scroll; static float g_hsv[3]; static int g_cdrag;
static Row g_dyn[64]; static int g_ndyn;
static HWND g_wnd;

static const char* const TAB_N[7]={"Display","Graphics","Gameplay","Controls","Cheats","Silly","Extras"};
static const float TAB_X[7]={190,318.5f,457.7f,607.4f,745.4f,871.2f,975.9f}, TAB_W[7]={120.5f,131.2f,141.7f,130,117.8f,96.7f,114.1f};
#define CIRC(cx,cy,r,l,d) "M" cx " " cy "m" l " 0a" r " " r " 0 1 0 " d " 0a" r " " r " 0 1 0 -" d " 0"
static const char* const TAB_I[7]={
  "M5 4h14a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-14a2 2 0 0 1-2-2v-8a2 2 0 0 1 2-2zM8 20h8M12 16v4",
  "M12 3l2.5 5 5.5.8-4 3.9.9 5.5L12 15.6 7.1 18.2 8 12.7 4 8.8 9.5 8z",
  "M12 21c0-6 0-9 0-13M12 13c-3 0-6-2-7-5 3 0 6 2 7 5zM12 9c3 0 6-2 7-5-3 0-6 2-7 5z",
  "M6 8h12a4 4 0 0 1 4 4v1a3 3 0 0 1-5.4 1.8L15 13H9l-1.6 1.8A3 3 0 0 1 2 13v-1a4 4 0 0 1 4-4zM7 10.5v3M5.5 12h3" CIRC("16","11",".6","-.6","1.2") CIRC("18","13",".6","-.6","1.2"),
  "M12 3l7 3v5c0 5-3 8-7 10-4-2-7-5-7-10V6zM9 12l2 2 4-4",
  CIRC("12","12","9","-9","18") "M8 14c1.2 1.6 2.5 2.4 4 2.4s2.8-.8 4-2.4" CIRC("9","10",".7","-.7","1.4") CIRC("15","10",".7","-.7","1.4"),
  "M5 3h4a2 2 0 0 1 2 2v4a2 2 0 0 1-2 2h-4a2 2 0 0 1-2-2v-4a2 2 0 0 1 2-2zM15 3h4a2 2 0 0 1 2 2v4a2 2 0 0 1-2 2h-4a2 2 0 0 1-2-2v-4a2 2 0 0 1 2-2zM5 13h4a2 2 0 0 1 2 2v4a2 2 0 0 1-2 2h-4a2 2 0 0 1-2-2v-4a2 2 0 0 1 2-2zM17 13v8M13 17h8"};
static const char* const EX_N[3]={"Multiplayer","3D Gallery","VR Mode"};
static const char* const EX_I[3]={
  CIRC("34","34","12","-12","24") CIRC("64","38","10","-10","20") "M12 76c2-14 11-22 22-22s20 8 22 22M50 76c1-11 7-18 14-18s13 7 14 18",
  "M48 14l30 16v36L48 82 18 66V30zM18 30l30 16 30-16M48 46v36M30 86c6 4 12 5 18 5s12-1 18-5",
  "M14 34h68a6 6 0 0 1 6 6v18a6 6 0 0 1-6 6H62l-8-10h-12l-8 10H14a6 6 0 0 1-6-6V40a6 6 0 0 1 6-6z" CIRC("30","49","7","-7","14") CIRC("66","49","7","-7","14")};
static const unsigned PRESETS[6]={0x3ad8ff,0x4cf08a,0xffb347,0xff5c8a,0xb98cff,0xffe14a};

typedef struct { float x,y,w,h; int kind, row, idx; } Hit;   /* what the mouse can press, noted while drawing */
enum { H_TAB=1, H_SEG, H_SEL, H_TOG, H_SLD, H_BTN, H_CAP, H_BIND, H_SW, H_CUSTOM, H_ROW, H_POP, H_SV, H_HUE, H_EX };
static Hit g_hit[256]; static int g_nhit;

static unsigned hexval(const char* s){ if(*s=='#') s++; return (unsigned)strtoul(s,NULL,16)&0xFFFFFF; }
static unsigned accent(void){ return hexval(kopt("accent","#3ad8ff")); }
void menu_dirty(void){ g_dirty=1; }
void menu_toast(const char* s){ snprintf(g_toast,sizeof g_toast,"%s",s); g_toast_t=plat_ns(); g_dirty=1; }
int kmenu_open(void){ return g_st!=ST_CLOSED || g_release; }
static volatile int g_focus_lost;
int kmenu_paused(void){ return g_st!=ST_CLOSED || g_focus_lost; }

/* ------------------------------------------------------------ rows */
static int nrows(void){ if(g_page) return g_ndyn; if(g_tab==6) return 3; int n=0; const Row* r=g_tab_rows[g_tab]; if(!r) return 0; while(r[n].t!=R_END) n++; return n; }
static const Row* row(int i){ return g_page? &g_dyn[i] : &g_tab_rows[g_tab][i]; }
static int part(const char* s, int i, char* o, int n){ while(i-->0){ s=strchr(s,'|'); if(!s) return 0; s++; } int k=0; while(*s && *s!='|' && k<n-1) o[k++]=*s++; o[k]=0; return 1; }
static int count(const char* s){ int n=1; while(*s) if(*s++=='|') n++; return n; }
static int rget(const Row* r){
  if(r->get) return r->get();
  if(r->t==R_SLD) return (int)lround(atof(kopt(r->key,r->unit? "0" : "0")));
  const char* v=kopt(r->key,""); if(r->t==R_TOG && !r->vals) return atoi(v)!=0;
  char b[64]; for(int i=0;part(r->vals,i,b,sizeof b);i++) if(!_stricmp(b,v)) return i;
  return -1; }
static void rset(const Row* r, int i){
  if(r->set) r->set(i);
  else if(r->t==R_SLD || (r->t==R_TOG && !r->vals)){ char b[16]; snprintf(b,sizeof b,"%d",i); kopt_set(r->key,b); }
  else { char b[64]; if(part(r->vals,i,b,sizeof b)) kopt_set(r->key,b); }
  if(r->flags&RF_RESTART) menu_toast("Saved. It applies the next time the game starts");
  g_dirty=1; }
static int nsub(const Row* r){ return r->t==R_BTN? count(r->opts) : r->t==R_CAPS? count(r->opts) : 1; }

/* ------------------------------------------------------------ drawing */
#define CX 144.f
#define CY 98.f
#define CW 992.f
#define CH 518.f
static Col AC, AC2, ACD, ACG, WHITE, TXT, DIMT;
static void colors(void){ AC=col_hex(accent(),1); Col w=col_hex(0xffffff,1); AC2=col_mix(AC,w,0.55f); Col z={0,0,0,0}; ACD=col_mix(AC,z,0.30f); ACG=col_mix(AC,z,0.60f); WHITE=w; TXT=col_hex(0xeaf6ff,1); DIMT=col_hex(0xbcd6ea,1); }
static const Col NOC={0,0,0,0};
static void hit(float x, float y, float w, float h, int kind, int r, int i){ if(g_nhit<256){ Hit q={x,y,w,h,kind,r,i}; g_hit[g_nhit++]=q; } }

static void draw_device(Cv* c){
  Col black=col_hex(0,1); Rad d=rrad4(120,150,110,130), t=rrad4(96,124,88,108), b=rrad4(78,100,70,86), s=rrad4(66,86,58,72);
  Col trim=col_mix(AC,col_hex(0x1a2a4a,1),0.80f);
  cv_shadow(c,80,40,1120,640,d,0,24,60,col_a(black,.55f));
  Paint p={1,{col_hex(0xfbf3dc,1),col_hex(0xefe2bf,1),col_hex(0xd9c79c,1)},.55f}; cv_rr(c,80,40,1120,640,d,p);
  cv_inset(c,80,40,1120,640,d,0,-10,0,col_hex(0xc4ae80,1)); cv_inset(c,80,40,1120,640,d,0,6,0,col_hex(0xfffaea,1));
  /* LED, grille, notch */
  cv_shadow(c,176,50,12,12,rrad(6),0,0,10,AC); cv_rr(c,176,50,12,12,rrad(6),solid(AC));
  for(int i=0;i<5;i++) cv_rr(c,1080-54+i*12,50,6,6,rrad(3),solid(col_hex(0xbba878,1)));
  cv_rr(c,595,662,90,10,rrad(5),solid(col_hex(0xcdb98a,1))); cv_inset(c,595,662,90,10,rrad(5),0,2,0,col_a(black,.15f));
  Col t2=col_mix(trim,black,.70f); Paint q={1,{trim,col_mix(trim,t2,.5f),t2},.5f}; cv_rr(c,110,66,1060,584,t,q);
  cv_inset(c,110,66,1060,584,t,0,-6,0,col_a(black,.3f)); cv_inset(c,110,66,1060,584,t,0,4,0,col_mix(AC,WHITE,.5f));
  cv_rr(c,130,84,1020,546,b,solid(col_hex(0x0b1424,1))); cv_ring(c,130,84,1020,546,b,3,col_a(WHITE,.06f));
  Paint r={2,{col_hex(0x16305a,1),col_hex(0x0c1c38,1),col_hex(0x08122a,1)},.6f,.5f,.35f}; cv_rr(c,CX,CY,CW,CH,s,r);
  /* the faint grid, then the scanlines, only where the screen is */
  for(int j=0;j<c->H;j++){ float y=c->oy+(j+.5f)/c->k; if(y<CY||y>=CY+CH) continue; u32* l=c->px+(size_t)j*c->stride;
    for(int i=0;i<c->W;i++){ float x=c->ox+(i+.5f)/c->k; if(x<CX||x>=CX+CW) continue;
      float ex=fabsf(x-640)-(CW/2-66), top=y<CY+CH/2, ry=top?86:72, rx=top?66:58, ey=top? CY+ry-y : y-(CY+CH-ry); ex=fabsf(x-640)-(CW/2-rx);
      if(ex>0 && ey>0 && (ex/rx)*(ex/rx)+(ey/ry)*(ey/ry)>=1) continue;
      float a= fmodf(y-CY,26)<1? 1 : 0, b2= fmodf(x-CX,26)<1? 1 : 0, g=(a+b2>1? 1-(1-.30f)*(1-.30f) : (a+b2)*.30f)*.22f;
      u32 v=l[i]; float R=v&255, G=(v>>8)&255, B=(v>>16)&255;
      if(g>0){ R+=(AC.r*255-R)*g; G+=(AC.g*255-G)*g; B+=(AC.b*255-B)*g; }
      if(fmodf(y-CY,3)<1){ R*=.88f; G*=.88f; B*=.88f; }
      l[i]=(u32)(R+.5f)|((u32)(G+.5f)<<8)|((u32)(B+.5f)<<16)|(v&0xFF000000u); } } }

static void focus_ring(Cv* c, float x, float y, float w, float h, float r){ cv_ring(c,x-5,y-5,w+10,h+10,rrad(r+5),3,WHITE); }

static void draw_seg(Cv* c, const Row* r, int ri, float cy, int foc){
  int n=count(r->opts), v=rget(r); float w[12], tot=4; char b[64];
  for(int i=0;i<n&&i<12;i++){ part(r->opts,i,b,sizeof b); w[i]=cv_text_w(F_BODY,15,b,0,c->k)+28+(i? 1.5f : 0); tot+=w[i]; }
  float x=1038-tot, y=cy-21; cv_ring(c,x,y,tot,42,rrad(12),2,ACD); float px=x+2;
  for(int i=0;i<n&&i<12;i++){ part(r->opts,i,b,sizeof b); int on=i==v;
    if(on){ Rad q= rrad(0); if(n==1) q=rrad(10); Cv k=*c; float a0=fmaxf(k.c0,px),b0=px+w[i]; if(a0<k.c1){ if(b0<k.c1) k.c1=b0; k.c0=a0; (void)q; cv_rr(&k,x+2,y+2,tot-4,38,rrad(10),solid(AC)); } }
    if(i) cv_rr(c,px,y+2,1.5f,38,rrad(0),solid(ACD));
    cv_text(c,F_BODY,15,b,px+(i?1.5f:0)+14,cy,0,on? col_hex(0x06162c,1) : DIMT,0,NOC,0); hit(px,y,w[i],42,H_SEG,ri,i); px+=w[i]; }
  if(foc) focus_ring(c,x,y,tot,42,12); }
static void draw_chev(Cv* c, float x, float y, Col q){ cv_line(c,x-4,y-2,x,y+2,1.8f,q); cv_line(c,x,y+2,x+4,y-2,1.8f,q); }
static void sel_text(const Row* r, char* b, int n){ int v=rget(r); if(v<0 || !part(r->opts,v,b,n)) snprintf(b,n,"%s",kopt(r->key? r->key : "","")); }

static void draw_row(Cv* c, const Row* r, int i, float y, float h){
  float cy=y+h*.5f; int hov= g_hover==i && g_pop==POP_NONE && !g_kbnav, foc= g_kbnav && g_focus==i && g_pop==POP_NONE;
  if(r->t==R_WARN){
    Col o=col_hex(0xffb347,1); cv_rr(c,218,y,834,68,rrad(16),solid(col_hex(0xffaa3c,.1f))); cv_ring(c,218,y,834,68,rrad(16),2,o);
    cv_path(c,"M12 3l10 18H2zM12 10v5M12 18v.5",236,y+21,26/24.f,2.2f*26/24,o);
    cv_text(c,F_BODY,16,r->label,276,y+34,0,col_hex(0xffe2b8,1),0,NOC,0);
    float w=cv_text_w(F_BODY,15,r->opts,0,c->k)+36, x=1034-w; Rad q=rrad(14); cv_inset(c,x,y+14,w,40,q,0,0,10,ACD); if(g_hover==i) cv_rr(c,x,y+14,w,40,q,solid(ACD)); cv_ring(c,x,y+14,w,40,q,2,AC);
    cv_text(c,F_BODY,15,r->opts,x+18,y+34,0,WHITE,0,NOC,0); hit(x,y+14,w,40,H_BTN,i,0); if(foc) focus_ring(c,x,y+14,w,40,14); return; }
  hit(218,y,834,h,H_ROW,i,0);
  if(hov) cv_rr(c,218,y,834,h,rrad(14),solid(col_a(WHITE,.04f)));
  float lw=cv_text(c,F_BODY,17,r->label,232,cy,0,TXT,0,NOC,0);
  if(r->flags&RF_RESTART) cv_text(c,F_BODY,12,"after restart",232+lw+10,cy+1,0,col_a(AC2,.75f),0,NOC,0);
  char b[128];
  switch(r->t){
    case R_SEG: draw_seg(c,r,i,cy,foc); break;
    case R_SEL: { sel_text(r,b,sizeof b); float w=cv_text_w(F_BODY,15,b,0,c->k)+52; if(w<240) w=240; float x=1038-w;
      cv_rr(c,x,cy-20,w,40,rrad(12),solid(col_hex(0x0a1e3c,.9f))); cv_ring(c,x,cy-20,w,40,rrad(12),2,ACD); cv_text(c,F_BODY,15,b,x+18,cy,0,TXT,0,NOC,0);
      draw_chev(c,x+w-16,cy,TXT); hit(x,cy-20,w,40,H_SEL,i,0); if(foc) focus_ring(c,x,cy-20,w,40,12); break; }
    case R_TOG: { int on=rget(r)>0; float x=980, t=cy-16;
      cv_rr(c,x,t,58,32,rrad(16),solid(on? col_mix(AC,col_hex(0x0a1e3c,1),.35f) : col_hex(0x0a1e3c,.9f))); cv_ring(c,x,t,58,32,rrad(16),2,on? AC : ACD);
      float kx=x+5+(on?26:0); if(on) cv_shadow(c,kx,t+5,22,22,rrad(11),0,0,8,AC); cv_rr(c,kx,t+5,22,22,rrad(11),solid(on? AC : col_hex(0x9fb6c8,1)));
      hit(x,t,58,32,H_TOG,i,0); if(foc) focus_ring(c,x,t,58,32,16); break; }
    case R_SLD: { int v=rget(r); float f=(float)(v-r->lo)/(float)(r->hi-r->lo); if(f<0) f=0; if(f>1) f=1; float x=728, kx=x+8+f*224;
      cv_rr(c,x,cy-4,240,8,rrad(4),solid(col_hex(0x3b3b3b,1))); cv_ring(c,x,cy-4,240,8,rrad(4),1,col_hex(0x858585,1)); cv_rr(c,x,cy-4,kx-x,8,rrad(4),solid(AC)); cv_rr(c,kx-8,cy-8,16,16,rrad(8),solid(AC));
      snprintf(b,sizeof b,"%d%s",v,r->unit? r->unit : ""); cv_text(c,F_BODY,16,b,1038,cy,2,AC2,0,NOC,0); hit(x-6,cy-16,252,32,H_SLD,i,0); if(foc) focus_ring(c,x,cy-10,240,20,10); break; }
    case R_BTN: { int n=count(r->opts); float x=1038; float ws[6]; for(int k=0;k<n&&k<6;k++){ part(r->opts,k,b,sizeof b); ws[k]=cv_text_w(F_BODY,15,b,0,c->k)+36; x-=ws[k]+(k?8:0); }
      for(int k=0;k<n&&k<6;k++){ part(r->opts,k,b,sizeof b); Rad q=rrad(14); cv_inset(c,x,cy-20,ws[k],40,q,0,0,10,ACD);
        if(g_my>=cy-20&&g_my<cy+20&&g_mx>=x&&g_mx<x+ws[k]&&!g_kbnav) cv_rr(c,x,cy-20,ws[k],40,q,solid(ACD));
        cv_ring(c,x,cy-20,ws[k],40,q,2,AC); cv_text(c,F_BODY,15,b,x+18,cy,0,WHITE,0,NOC,0); hit(x,cy-20,ws[k],40,H_BTN,i,k); if(foc && g_sub==k) focus_ring(c,x,cy-20,ws[k],40,14); x+=ws[k]+8; }
      break; }
    case R_CAPS: { int n=count(r->opts); float ws[8], x=1038; for(int k=0;k<n&&k<8;k++){ part(r->opts,k,b,sizeof b); ws[k]=fmaxf(44,cv_text_w(F_BODY,15,b,0,c->k)); x-=ws[k]+(k?10:0); }
      for(int k=0;k<n&&k<8;k++){ char kk[48], vv[16]; part(r->opts,k,b,sizeof b); part(r->vals,k,kk,sizeof kk); snprintf(vv,sizeof vv,"%s",kopt(kk,"#808080")); cv_text(c,F_BODY,15,b,x+ws[k]/2,cy-21,1,DIMT,0,NOC,0);
        float bx=x+ws[k]/2-22; cv_ring(c,bx,cy-4,44,36,rrad(10),2,ACD); cv_rr(c,bx+6,cy+2,32,24,rrad(2),solid(col_hex(0x777777,1))); cv_rr(c,bx+7,cy+3,30,22,rrad(1),solid(col_hex(hexval(vv),1))); hit(bx,cy-4,44,36,H_CAP,i,k);
        if(foc && g_sub==k) focus_ring(c,bx,cy-4,44,36,10); x+=ws[k]+10; }
      break; }
    case R_BIND: case R_TEXT: { const char* s=menu_row_text(r,i); int cap=g_menu_capture && g_focus==i; if(cap) s= g_menu_capture==1? "Press a key..." : "Press a button...";
      float w=cv_text_w(F_BODY,15,s,0,c->k)+36; if(w<150) w=150; float x=1038-w;
      if(r->t==R_TEXT){ cv_text(c,F_BODY,15,s,1038,cy,2,DIMT,0,NOC,0); break; }
      cv_rr(c,x,cy-20,w,40,rrad(12),solid(cap? AC : col_hex(0x0a1e3c,.9f))); cv_ring(c,x,cy-20,w,40,rrad(12),2,cap? AC : ACD); cv_text(c,F_BODY,15,s,x+w/2,cy,1,cap? col_hex(0x06162c,1) : TXT,0,NOC,0); hit(x,cy-20,w,40,H_BIND,i,0); if(foc) focus_ring(c,x,cy-20,w,40,12); break; }
  } }
static float row_h(const Row* r){ return r->t==R_WARN? 68 : r->t==R_CAPS? 71 : 56; }
static float row_y(int i){ float y=237; for(int k=0;k<i;k++){ const Row* r=row(k); y+=row_h(r)+6+(r->t==R_WARN? 10 : 0); } if(row(i)->t==R_WARN) y+=2; return y; }

static Col hsv(float h, float s, float v){ float r=0,g=0,b=0; h*=6; int i=(int)h%6; float f=h-floorf(h),p=v*(1-s),q=v*(1-f*s),t=v*(1-(1-f)*s);
  if(i==0){r=v;g=t;b=p;}else if(i==1){r=q;g=v;b=p;}else if(i==2){r=p;g=v;b=t;}else if(i==3){r=p;g=q;b=v;}else if(i==4){r=t;g=p;b=v;}else{r=v;g=p;b=q;} Col c={r,g,b,1}; return c; }
static void to_hsv(unsigned x){ float r=((x>>16)&255)/255.f,g=((x>>8)&255)/255.f,b=(x&255)/255.f,mx=fmaxf(r,fmaxf(g,b)),mn=fminf(r,fminf(g,b)),d=mx-mn,h=0;
  if(d>0){ if(mx==r) h=fmodf((g-b)/d+6,6); else if(mx==g) h=(b-r)/d+2; else h=(r-g)/d+4; } g_hsv[0]=h/6; g_hsv[1]= mx>0? d/mx : 0; g_hsv[2]=mx; }
static void pop_box(Cv* c, float x, float y, float w, float h){ cv_shadow(c,x,y,w,h,rrad(18),0,6,30,col_hex(0,.6f)); cv_rr(c,x,y,w,h,rrad(18),solid(col_hex(0x0e2244,1))); cv_ring(c,x,y,w,h,rrad(18),2.5f,AC); }

static void list_rect(const Row* r, float k, float* x, float* y, float* w, float* h, int* vis){
  char b[96]; int n=count(r->opts); float W=240; for(int i=0;i<n;i++){ part(r->opts,i,b,sizeof b); float t=cv_text_w(F_BODY,15,b,0,k)+52; if(t>W) W=t; }
  int v=n>8? 8 : n; *vis=v; *w=W; *h=v*36+12; *x=1038-W; float ry=row_y(g_pop_row)-g_scroll+row_h(r)/2+24; if(ry+*h>600) ry=600-*h; if(ry<110) ry=110; *y=ry; }

static void draw_content(Cv* c){
  g_nhit=0; char b[160];
  /* banner */
  for(int side=0;side<2;side++){ float bx= side? 730.5f : 531.5f, m= side? -1 : 1, x0= side? bx+18 : bx;
    for(int k=0;k<2;k++){ float ox=x0+m*(k? 10 : 4); Col q=k? col_a(AC,.5f) : AC;   /* a 12 px square's two sides, turned 45 degrees */
      float ccx=ox+m*9.5f, ccy=124.5f+15+(0), r=15*0.70710678f*0.5f*1.4142f, hh=9.1f; (void)r;
      float tipx=ccx-m*hh, topx=ccx;
      if(!k) cv_glow(c,tipx-1,ccy-hh,hh,hh*2,rrad(5),8,col_a(AC,.35f));
      cv_line(c,topx,ccy-hh+1,tipx+m*1,ccy,3,q); cv_line(c,tipx+m*1,ccy,topx,ccy+hh-1,3,q); } }
  cv_shadow(c,559.5f,120,161,43,rrad(12),0,0,12,ACG); cv_rr(c,559.5f,120,161,43,rrad(12),solid(col_hex(0x081428,.7f))); cv_inset(c,562,122.5f,156,38,rrad(9.5f),0,0,10,ACD); cv_ring(c,559.5f,120,161,43,rrad(12),2.5f,AC);
  cv_text(c,F_HEAD,24,"Settings",640.5f,141.5f,1,WHITE,1,ACG,8);
  /* panel (under the tabs' edge) */
  for(int i=0;i<7;i++){ int on=i==g_tab; float x=TAB_X[i], w=TAB_W[i], y=on? 177 : 175; int hov=!on && g_my>=y&&g_my<219&&g_mx>=x&&g_mx<x+w&&!g_kbnav&&g_pop==POP_NONE;
    Rad r=rrad4(14,14,0,0); if(on) cv_shadow(c,x,y,w,44,r,0,-4,14,ACD);
    cv_rr(c,x,y,w,44,r,solid(on? col_hex(0x0e2244,1) : col_hex(0x0a1830,.85f)));
    Cv k=*c; cv_clip(&k,x-2,y-2,w+4,46); cv_ring(&k,x,y,w,60,r,2,on? AC : hov? ACG : ACD);
    Col tc=on||hov? WHITE : col_hex(0xcfe8f8,1); cv_path(c,TAB_I[i],x+18,y+12,20/24.f,2*20/24.f,tc); cv_text(c,F_HEAD,17,TAB_N[i],x+46,y+22,0,tc,0,NOC,0); hit(x,y,w,44,H_TAB,i,0); }
  Rad pr=rrad(28); cv_shadow(c,190,219,900,329,pr,0,0,18,ACD); cv_rr(c,190,219,900,329,pr,solid(col_hex(0x08142a,.78f))); cv_inset(c,190,219,900,329,pr,0,0,24,col_hex(0,.35f)); cv_ring(c,190,219,900,329,pr,2.5f,AC);
  int n=nrows();
  if(g_tab==6 && !g_page){ static const float ex[3]={226,509.3f,792.7f};
    for(int i=0;i<3;i++){ float x=ex[i]; cv_rr(c,x,251,261.3f,265,rrad(24),solid(col_hex(0x0a1c38,.7f))); cv_ring(c,x,251,261.3f,265,rrad(24),2.5f,ACD);
      cv_path(c,EX_I[i],x+82.7f,295.5f,1,2.2f,col_a(col_mix(AC,col_hex(0x5a6a80,1),.55f),.7f));
      cv_text(c,F_HEAD,22,EX_N[i],x+130.6f,418.5f,1,col_hex(0x9fb6c8,1),0,NOC,0);
      cv_rr(c,x+62.4f,445.5f,136.6f,26,rrad(13),solid(col_mix(AC,col_hex(0x88aaaa,1),.70f))); cv_text(c,F_BODY,13,"COMING SOON",x+131.5f,458.5f,1,col_hex(0x06162c,1),1.5f,NOC,0); hit(x,251,261.3f,265,H_EX,i,0);
      if(g_kbnav && g_focus==i) focus_ring(c,x,251,261.3f,265,24); } }
  else {
    float bottom=237; if(n) bottom=row_y(n-1)+row_h(row(n-1))+18; g_maxscroll=bottom-546; if(g_maxscroll<0) g_maxscroll=0; if(g_scroll>g_maxscroll) g_scroll=g_maxscroll; if(g_scroll<0) g_scroll=0;
    cv_clip(c,192,221.5f,896,324);
    for(int i=0;i<n;i++){ float y=row_y(i)-g_scroll, h=row_h(row(i)); if(y+h<215 || y>552) continue; draw_row(c,row(i),i,y,h); }
    if(!n) cv_text(c,F_BODY,17,"Nothing here yet",640,383,1,DIMT,0,NOC,0);
    if(g_maxscroll>0){ float H=306*324/(324+g_maxscroll), y=231+(306-H)*g_scroll/g_maxscroll; cv_rr(c,1080,y,5,H,rrad(2),solid(AC)); }
    cv_noclip(c); }
  /* footer */
  cv_text(c,F_BODY,14,"Accent",190,575,0,DIMT,0,NOC,0); unsigned ac=accent();
  for(int i=0;i<6;i++){ float x=245.3f+i*36; int on=PRESETS[i]==ac; if(on){ cv_shadow(c,x,561,28,28,rrad(14),0,0,10,AC); cv_ring(c,x-2,559,32,32,rrad(16),2,AC); } cv_rr(c,x,561,28,28,rrad(14),solid(col_hex(PRESETS[i],1))); cv_ring(c,x,561,28,28,rrad(14),2,on? WHITE : col_a(WHITE,.5f)); hit(x-3,558,34,34,H_SW,-1,i);
    if(g_kbnav && g_focus==n && g_sub==i && g_pop==POP_NONE) focus_ring(c,x,561,28,28,14); }
  cv_ring(c,463.3f,560,40,30,rrad(8),2,col_a(WHITE,.5f)); cv_rr(c,468,565,30,20,rrad(2),solid(col_hex(0x777777,1))); cv_rr(c,469,566,28,18,rrad(1),solid(col_hex(ac,1))); hit(461,558,44,34,H_CUSTOM,-1,6);
  if(g_kbnav && g_focus==n && g_sub==6 && g_pop==POP_NONE) focus_ring(c,463.3f,560,40,30,8);
  { const char* k1[4]={g_padnav?"Hold - +":"F1",g_padnav?"LB":"Q",g_padnav?"RB":"E",g_padnav?"B":"Esc"}; const char* l[4]={"Close",NULL,"Change tab",g_page?"Back":"Back"};
    float x=1090; for(int i=3;i>=0;i--){ if(l[i]){ float w=cv_text_w(F_BODY,13,l[i],0,c->k); x-=w; cv_text(c,F_BODY,13,l[i],x,575,0,DIMT,0,NOC,0); } x-=5;
      float bw=fmaxf(32,cv_text_w(F_BODY,12,k1[i],0,c->k)+14); x-=bw; cv_rr(c,x,564,bw,22,rrad(11),solid(col_hex(0xe8f2fa,1))); cv_text(c,F_BODY,12,k1[i],x+bw/2,575,1,col_hex(0x0b1a30,1),0,NOC,0); x-= i==2? 0 : 14; } }
  if(g_toast[0]){ float w=cv_text_w(F_BODY,16,g_toast,0,c->k)+32; cv_rr(c,640-w/2,492,w,38,rrad(12),solid(AC)); cv_text(c,F_BODY,16,g_toast,640,511,1,col_hex(0x06162c,1),0,NOC,0); }
  /* popups take the mouse alone */
  if(g_pop!=POP_NONE){ g_nhit=0; if(g_pop!=POP_LIST) cv_rr(c,192,221.5f,896,324,rrad(26),solid(col_hex(0x040a14,.6f))); }
  if(g_pop==POP_LIST){ const Row* r=row(g_pop_row); float x,y,w,h; int vis, cnt=count(r->opts), cur=rget(r); list_rect(r,c->k,&x,&y,&w,&h,&vis); pop_box(c,x,y,w,h);
    if(g_pop_sel<g_pop_scroll) g_pop_scroll=g_pop_sel; if(g_pop_sel>=g_pop_scroll+vis) g_pop_scroll=g_pop_sel-vis+1;
    for(int i=0;i<vis&&i+g_pop_scroll<cnt;i++){ int o=i+g_pop_scroll; float ry=y+6+i*36; part(r->opts,o,b,sizeof b); if(o==g_pop_sel) cv_rr(c,x+6,ry,w-12,36,rrad(10),solid(AC)); cv_text(c,F_BODY,15,b,x+18,ry+18,0,o==g_pop_sel? col_hex(0x06162c,1) : o==cur? AC2 : TXT,0,NOC,0); hit(x+6,ry,w-12,36,H_POP,g_pop_row,o); } }
  else if(g_pop==POP_COLOR){ float x=500,y=232,w=280,h=290; pop_box(c,x,y,w,h);
    Col hue=hsv(g_hsv[0],1,1);   /* saturation across, value up, then the hue bar */
    int x0=(int)((x+20-c->ox)*c->k), y0=(int)((y+20-c->oy)*c->k), x1=(int)((x+w-20-c->ox)*c->k), y1=(int)((y+190-c->oy)*c->k);
    for(int j=y0;j<y1&&j<c->H;j++) for(int i=x0;i<x1&&i<c->W;i++){ float s=(float)(i-x0)/(x1-x0), v=1-(float)(j-y0)/(y1-y0); u32 R=(u32)((1+(hue.r-1)*s)*v*255), G=(u32)((1+(hue.g-1)*s)*v*255), B=(u32)((1+(hue.b-1)*s)*v*255); c->px[(size_t)j*c->stride+i]=R|G<<8|B<<16|0xFF000000u; }
    int h0=(int)((y+204-c->oy)*c->k), h1=(int)((y+224-c->oy)*c->k); for(int j=h0;j<h1&&j<c->H;j++) for(int i=x0;i<x1&&i<c->W;i++){ Col q=hsv((float)(i-x0)/(x1-x0)*.9999f,1,1); c->px[(size_t)j*c->stride+i]=(u32)(q.r*255)|(u32)(q.g*255)<<8|(u32)(q.b*255)<<16|0xFF000000u; }
    cv_ring(c,x+20+g_hsv[1]*240-7,y+20+(1-g_hsv[2])*170-7,14,14,rrad(7),2.5f,WHITE); cv_ring(c,x+20+g_hsv[0]*240-5,y+200,10,28,rrad(5),2.5f,WHITE);
    Col q=hsv(g_hsv[0],g_hsv[1],g_hsv[2]); cv_rr(c,x+20,y+240,60,32,rrad(8),solid(q)); cv_ring(c,x+20,y+240,60,32,rrad(8),2,col_a(WHITE,.5f)); snprintf(b,sizeof b,"#%02x%02x%02x",(int)(q.r*255+.5f),(int)(q.g*255+.5f),(int)(q.b*255+.5f)); cv_text(c,F_BODY,15,b,x+92,y+256,0,TXT,0,NOC,0);
    cv_ring(c,x+w-100,y+238,80,36,rrad(14),2,AC); cv_text(c,F_BODY,15,"Done",x+w-60,y+256,1,WHITE,0,NOC,0); hit(x+w-100,y+238,80,36,H_POP,0,0); hit(x+14,y+14,w-28,182,H_SV,0,0); hit(x+14,y+198,w-28,32,H_HUE,0,0); }
  else if(g_pop==POP_CONFIRM){ float w=560,h=170,x=640-w/2,y=300; pop_box(c,x,y,w,h); char l[200]; snprintf(l,sizeof l,"%s",g_pop_text); char* nl=strchr(l,'\n'); if(nl) *nl++=0; cv_text(c,F_BODY,17,l,640,y+(nl? 40 : 52),1,WHITE,0,NOC,0); if(nl) cv_text(c,F_BODY,15,nl,640,y+68,1,DIMT,0,NOC,0);
    const char* t[2]={g_pop_yes,"Cancel"}; for(int i=g_pop_yes[0]? 0 : 1;i<2;i++){ float bx=x+ (!g_pop_yes[0]? 180 : i? 292 : 68); int s=g_pop_sel==i; if(s) cv_rr(c,bx,y+108,200,42,rrad(14),solid(AC)); cv_ring(c,bx,y+108,200,42,rrad(14),2,AC); cv_text(c,F_BODY,15,t[i],bx+100,y+129,1,s? col_hex(0x06162c,1) : WHITE,0,NOC,0); hit(bx,y+108,200,42,H_POP,0,i); } }
  /* the scanlines go over everything on the screen */
  for(int j=0;j<c->H;j++){ float y=c->oy+(j+.5f)/c->k; if(fmodf(y-CY,3)>=1) continue; u32* l=c->px+(size_t)j*c->stride;
    for(int i=0;i<c->W;i++){ u32 v=l[i]; if(v>>24) l[i]=(v&0xFF000000u)|((((v>>16)&255)*225>>8)<<16)|((((v>>8)&255)*225>>8)<<8)|((v&255)*225>>8); } }
}

/* ------------------------------------------------------------ the atlas and the quads */
typedef struct { float x,y,w,h; u16 u,v,uw,vh; u32 rgba; u8 turn, sharp; } UiQuad; typedef struct { UiQuad* q; int n, max; } UiList;
static u32* g_buf[2]; static int g_front, g_aw, g_ah; static float g_ak; static volatile u32 g_ver=1; static int g_winw, g_winh; static u32 g_dev_ac=~0u; static float g_dev_k;
static int g_have;   /* a picture exists */
extern void ui_lock(void); extern void ui_unlock(void);
static const u32 g_px1[1]={0};
/* the SwitchRECOMP startup screen (NOTICE.txt, AGPL section 7 terms: kept, shown at startup). The OpenGL renderer plays
   it in gpu_gl.c; with the Vulkan renderer it is drawn here, through the same overlay, as gpu_gl.c's splash_play(1.0)
   does it: the logo and notice on black, fading in, then fading out while growing a little, over the first second */
#include "splash_img.h"
static u32* g_spl; static int g_spl_st; static u64 g_spl_t0;   /* 0 not yet, 1 showing, 2 done */
const u32* ui_atlas(int* w, int* h, u32* version){
  if(g_spl_st<2){ if(!g_spl){ u8* a=malloc(SPLASH_W*SPLASH_H); g_spl=a? malloc((size_t)SPLASH_W*SPLASH_H*4) : NULL;
      if(!g_spl){ free(a); g_spl_st=2; LOG("menu: no memory for the startup screen\n"); }
      else { splash_unpack(a); for(int i=0;i<SPLASH_W*SPLASH_H;i++) g_spl[i]=a[i]*0x010101u|0xFF000000u; free(a); } }
    if(g_spl){ *w=SPLASH_W; *h=SPLASH_H; *version=0x80000001u; return g_spl; } }
  if(!g_have){ *w=*h=1; *version=1; return g_px1; } *w=g_aw; *h=g_ah; *version=g_ver; return g_buf[g_front]; }
void ui_atlas_done(void){}

/* the performance overlay's strip (perf_koppile.c draws the card on its own thread): rows g_ph0.. of the atlas, as wide
   as the atlas. Only its rectangle is uploaded when it changes (ui.c's ui_atlas_part), 8 times a second at most */
static int g_ph0, g_ph, g_pw_used, g_ph_used; static float g_pps; static volatile int g_ppart;
#define PERF_DESIGN_H 440   /* the Detailed card with its shadow's margin, in stage pixels */
void menu_win_size(int* w, int* h){ *w=g_winw; *h=g_winh; }
float menu_perf_max_scale(void){ return g_ak>0? 1.5f*g_ak : 1.5f; }
/* the card's picture, ps image pixels a stage pixel: into the strip of both buffers (a menu redraw keeps it) */
void menu_perf_put(const u32* px, int w, int h, float ps){
  ui_lock();
  if(g_buf[0] && g_buf[1] && w<=g_aw && h<=g_ph){
    for(int b=0;b<2;b++) for(int y=0;y<h;y++){ u32* d=g_buf[b]+(size_t)(g_ph0+y)*g_aw; memcpy(d,px+(size_t)y*w,(size_t)w*4); if(g_pw_used>w) memset(d+w,0,(size_t)(g_pw_used-w)*4); }
    for(int b=0;b<2;b++) for(int y=h;y<g_ph_used;y++) memset(g_buf[b]+(size_t)(g_ph0+y)*g_aw,0,(size_t)(g_pw_used>w? g_pw_used : w)*4);
    int pw=g_pw_used>w? g_pw_used : w, ph=g_ph_used>h? g_ph_used : h; g_pw_used=w; g_ph_used=h; g_pps=ps; g_ppart= pw | ph<<16; }
  ui_unlock(); }
/* the renderer, under ui_lock: the strip's rectangle when only it changed */
const u32* ui_atlas_part(int* x, int* y, int* w, int* h, int* stride){
  if(!g_ppart || !g_have || g_spl_st<2) return NULL;
  *x=0; *y=g_ph0; *w=g_ppart&0xFFFF; *h=g_ppart>>16; *stride=g_aw; return g_buf[g_front]+(size_t)g_ph0*g_aw; }
void ui_atlas_part_done(void){ g_ppart=0; }

/* atlas: the device 1280x720 at the top, the content 992x518 under it, then (right of the content) a white block, the
   CRT line and dot, and the frame counter's digits; under all of it the performance overlay's strip */
static void render(void){
  float k=g_winw&&g_winh? fminf(g_winw/1280.f,g_winh/720.f) : 1; if(k<1) k=1; if(k>2) k=2;
  k=floorf(k*1280+.5f)/1280; int W=(int)(1280*k), H1=(int)(720*k), H2=(int)(CH*k)+2, H3=(int)ceilf(PERF_DESIGN_H*1.5f*k)+2, H=H1+H2+H3;
  if(W!=g_aw || H!=g_ah || !g_buf[0]){ ui_lock(); free(g_buf[0]); free(g_buf[1]); g_buf[0]=calloc((size_t)W*H,4); g_buf[1]=calloc((size_t)W*H,4); g_have=0; g_aw=W; g_ah=H; g_ak=k; g_dev_k=0; g_ph0=H1+H2; g_ph=H3; g_pw_used=g_ph_used=0; ui_unlock(); if(!g_buf[0]||!g_buf[1]) return; }
  colors(); int bk=!g_front; u32* p=g_buf[bk]; Cv c;
  if(g_dev_ac!=accent() || g_dev_k!=k){ memset(p,0,(size_t)W*H1*4); cv_init(&c,p,W,H1,W,k,0,0); draw_device(&c);
    int cx=(int)(CW*k)+8; for(int y=H1;y<H;y++) memset(p+(size_t)y*W+cx,0,(size_t)(W-cx)*4);
    cv_init(&c,p+(size_t)H1*W+cx,W-cx,H2,W,k,0,0);
    cv_rr(&c,2,2,12,12,rrad(0),solid(WHITE));
    cv_glow(&c,30,40,180,4,rrad(2),40,AC); cv_glow(&c,30,40,180,4,rrad(2),14,AC); cv_rr(&c,20,40,200,4,rrad(0),solid(AC2));   /* the middle of the line, stretched */
    cv_ellipse_glow(&c,40,110,140,26,WHITE,AC2,.4f,.72f);
    static const char* dg="0123456789 FPS"; (void)dg; for(int i=0;i<10;i++){ char s[2]={(char)('0'+i),0}; cv_text(&c,F_BODY,22,s,20+i*20,170,1,WHITE,0,col_hex(0,1),4); } cv_text(&c,F_BODY,22,"FPS",30,205,1,WHITE,0,col_hex(0,1),4);
    ui_lock(); memcpy(g_buf[!bk],p,(size_t)(H1+H2)*W*4); ui_unlock(); g_dev_ac=accent(); g_dev_k=k; }
  for(int y=0;y<H2;y++) memset(p+(size_t)(H1+y)*W,0,(size_t)(CW*k)*4+16);
  cv_init(&c,p+(size_t)H1*W,(int)(CW*k),(int)(CH*k),W,k,CX,CY); draw_content(&c);
  ui_lock(); g_front=bk; g_ver++; g_have=1; ui_unlock(); }

static float bez(float p1x, float p1y, float p2x, float p2y, float x){ float lo=0,hi=1,t=x; for(int i=0;i<24;i++){ t=(lo+hi)/2; float u=1-t, v=3*u*u*t*p1x+3*u*t*t*p2x+t*t*t; if(v<x) lo=t; else hi=t; } float u=1-t; return 3*u*u*t*p1y+3*u*t*t*p2y+t*t*t; }
static float c01(float v){ return v<0?0:v>1?1:v; }
static float lerp(float a, float b, float t){ return a+(b-a)*t; }
static void quad(UiList* l, float x, float y, float w, float h, float u, float v, float uw, float vh, u32 rgb, float a){
  if(l->n>=l->max || a<=0) return; UiQuad q; memset(&q,0,sizeof q); q.x=x; q.y=y; q.w=w; q.h=h; q.u=(u16)u; q.v=(u16)v; q.uw=(u16)uw; q.vh=(u16)vh; q.rgba=(rgb&0xFFFFFF)|((u32)(c01(a)*255+.5f)<<24); l->q[l->n++]=q; }

/* the frame counter: frames the game presented, over half a second */
static int fps_now(void){ extern volatile u64 g_present_n; static u64 t0,n0; static int v; u64 t=plat_ns(); if(!t0){ t0=t; n0=g_present_n; }
  if(t-t0>=500000000ull){ v=(int)((g_present_n-n0)*1e9/(double)(t-t0)+.5); t0=t; n0=g_present_n; } return v; }

void overlay_draw(void* lp, int sw, int sh){   /* the presenting thread, under ui_lock */
  UiList* l=lp; g_winw=sw; g_winh=sh;
  if(g_spl_st<2 && g_spl){ u64 n=plat_ns(); if(!g_spl_st){ g_spl_st=1; g_spl_t0=n; LOG("menu: SwitchRECOMP startup screen\n"); }
    float t=(n-g_spl_t0)/1e9f, a= t<.12f? t/.12f : t<.55f? 1 : 1-(t-.55f)/.45f, g= t<.55f? 1 : 1+.06f*(t-.55f)/.45f;
    float s=fminf(sw/1280.f,sh/720.f)*g, w=1280*s, h=720*s;
    quad(l,0,0,sw,sh,0,0,1,1,0xFFFFFF,1);   /* the corner texel is black: the whole window */
    if(t<1.0f) quad(l,(sw-w)/2,(sh-h)/2,w,h,0,0,SPLASH_W,SPLASH_H,0xFFFFFF,c01(a));
    else { g_spl_st=2; free(g_spl); g_spl=NULL; g_ver++; }   /* then the menu's atlas again (a new version: uploaded anew) */
    return; }
  if(!g_have) return;
  float k=g_ak, s=fminf(sw/1280.f,sh/720.f), ox=(sw-1280*s)/2, oy=(sh-720*s)/2, H1=floorf(720*k), ex=(int)(CW*k)+8;
  (void)fps_now; (void)ex;
  /* the performance overlay (perf_koppile.c): its card from the strip, in a corner of the game's picture, hidden while
     the menu is on screen */
  if(g_st==ST_CLOSED && g_pw_used && g_pps>0){ extern int kperf_place(float s, float* sz, int* corner, float* alpha); float sz, a; int corner;
    if(kperf_place(s,&sz,&corner,&a)){ float f=s*sz/g_pps, w=g_pw_used*f, h=g_ph_used*f, m=(16-24)*s*sz;   /* 16 from the edge; the picture has a 24 margin */
      float x= corner&1? ox+1280*s-w-m : ox+m, y= corner&2? oy+720*s-h-m : oy+m;
      quad(l,x,y,w,h,0,g_ph0,g_pw_used,g_ph_used,0xFFFFFF,a); } }
  if(g_st==ST_CLOSED) { float dt=(plat_ns()-g_closed_t)/1e9f; if(!g_closed_t || dt>.3f) return; }
  float t=(plat_ns()-g_st_t)/1e9f, dim=1, da=1, dsc=1, dty=0, cs=1, cx=1, la=0, lx=1, dota=0; int st=g_st;
  if(st==ST_OPENING || st==ST_OPEN){
    dim=c01(t/.3f); da=c01(t/.25f); float e=bez(.2f,.8f,.3f,1.15f,c01(t/.35f)); dsc=lerp(.94f,1,e); dty=40*(1-e);
    float p=c01(t/.55f); if(p<.35f) cs=.004f; else if(p<.75f) cs=lerp(.004f,1.04f,bez(.2f,.8f,.3f,1,(p-.35f)/.4f)); else cs=lerp(1.04f,1,bez(.2f,.8f,.3f,1,(p-.75f)/.25f));
    float q=p; la= q<.18f? q/.18f : q<.45f? 1 : q<.70f? 1-(q-.45f)/.25f : 0; lx= q<.18f? lerp(.05f,1,q/.18f) : 1;
    dota= q<.12f? q/.12f : q<.5f? lerp(1,.9f,(q-.12f)/.38f) : q<.8f? lerp(.9f,0,(q-.5f)/.3f) : 0; }
  else if(st==ST_CLOSING){ float p=c01(t/.4f); if(p<.55f) cs=lerp(1,.004f,bez(.42f,0,1,1,p/.55f)); else { cs=.004f; cx=lerp(1,0,bez(.42f,0,1,1,(p-.55f)/.45f)); } la= p<.5f? p*2 : 1; lx= p<.5f? 1 : lerp(1,0,(p-.5f)*2); }
  else { float dt=(plat_ns()-g_closed_t)/1e9f; dim=1-c01(dt/.3f); da=1-c01(dt/.25f); float e=bez(.2f,.8f,.3f,1.15f,c01(dt/.35f)); dsc=lerp(1,.94f,e); dty=40*e; cs=.004f; cx=0; }
  quad(l,0,0,sw,sh,ex+4*k,H1+4*k,6*k,6*k,0x140a04,.55f*dim);   /* rgba is R lowest: 4,10,20 */
  float z=s*dsc, bx=ox+(640-640*dsc)*s, by=oy+(360+dty-360*dsc)*s;
  quad(l,bx,by,1280*z,720*z,0,0,1280*k,H1,0xFFFFFF,da);
  float mx=640, my=CY+CH/2, w=CW*cx, h=CH*cs; if(w>1) quad(l,bx+(mx-w/2)*z,by+(my-h/2)*z,w*z,h*z,0,H1,(int)(CW*k),(int)(CH*k),0xFFFFFF,da);
  if(la>0){ float lw=CW*lx; quad(l,bx+(mx-lw/2)*z,by+(my-40)*z,lw*z,80*z,ex+100*k,H1+2*k,20*k,80*k,0xFFFFFF,la*da); }
  if(dota>0) quad(l,bx+(mx-70)*z,by+(my-13)*z,140*z,26*z,ex+40*k,H1+110*k,140*k,26*k,0xFFFFFF,dota*da); }

/* ------------------------------------------------------------ actions */
static void ensure_visible(void){ int n=nrows(); if(g_focus<0||g_focus>=n||(g_tab==6&&!g_page)) return; float y=row_y(g_focus), h=row_h(row(g_focus)); if(y-g_scroll<237) g_scroll=y-237; if(y+h-g_scroll>530) g_scroll=y+h-530; }
static void set_tab(int i){ g_tab=(i+7)%7; g_page=0; g_focus=0; g_sub=0; g_scroll=0; g_pop=POP_NONE; char b[8]; snprintf(b,sizeof b,"%d",g_tab); kopt_set("menu_tab",b); g_dirty=1; }
void menu_page(int pg){ g_page=pg; g_focus=0; g_sub=0; g_scroll=0; g_pop=POP_NONE; if(pg) g_ndyn=menu_dyn_rows(pg,g_dyn,64); g_dirty=1; }
void menu_confirm(int id, const char* text, const char* yes){ g_pop=POP_CONFIRM; g_pop_id=id; g_pop_sel=1; snprintf(g_pop_text,sizeof g_pop_text,"%s",text); snprintf(g_pop_yes,sizeof g_pop_yes,"%s",yes); g_dirty=1; }
#define CF_PADS 50
int menu_asking(void){ return g_st!=ST_CLOSED && g_st!=ST_CLOSING && g_pop==POP_CONFIRM && g_pop_id==CF_PADS; }
void menu_capture_done(void){ g_menu_capture=0; if(g_page) g_ndyn=menu_dyn_rows(g_page,g_dyn,64); g_dirty=1; }
static void color_open(const char* key, const char* def){ snprintf(g_pop_key,sizeof g_pop_key,"%s",key); to_hsv(hexval(kopt(key,def))); g_pop=POP_COLOR; g_dirty=1; }
static void color_apply(void){ Col q=hsv(g_hsv[0]>=1? .9999f : g_hsv[0],g_hsv[1],g_hsv[2]); char b[16]; snprintf(b,sizeof b,"#%02x%02x%02x",(int)(q.r*255+.5f),(int)(q.g*255+.5f),(int)(q.b*255+.5f)); kopt_set(g_pop_key,b); g_dirty=1; }
static void accent_pick(int i){ if(i<6){ char b[16]; snprintf(b,sizeof b,"#%06x",PRESETS[i]); kopt_set("accent",b); g_dirty=1; } else color_open("accent","#3ad8ff"); }
static void activate(int ri, int idx){   /* Enter, A or a click on a row's control */
  int n=nrows(); if(ri==n){ accent_pick(idx); return; } if(ri<0||ri>n) return;
  if(g_tab==6 && !g_page){ char b[64]; snprintf(b,sizeof b,"%s is coming soon",EX_N[ri]); menu_toast(b); return; }
  const Row* r=row(ri); char b[64];
  switch(r->t){ case R_SEG: if(idx>=0) rset(r,idx); else rset(r,(rget(r)+1)%count(r->opts)); break;
    case R_TOG: rset(r,rget(r)>0? 0 : 1); break;
    case R_SEL: g_pop=POP_LIST; g_pop_row=ri; g_pop_sel=rget(r); if(g_pop_sel<0) g_pop_sel=0; g_pop_scroll=0; g_dirty=1; break;
    case R_BTN: case R_WARN: part(r->opts,idx<0? 0 : idx,b,sizeof b); menu_button(b,idx); g_dirty=1; break;
    case R_CAPS: { char k[48]; if(part(r->vals,idx<0? 0 : idx,k,sizeof k)) color_open(k,"#808080"); break; }
    case R_BIND: g_focus=ri; menu_bind(g_page,ri); g_dirty=1; break; } }
static void change(int dir){   /* left / right on the focused row */
  int n=nrows(); if(g_focus==n){ g_sub=(g_sub+dir+7)%7; g_dirty=1; return; } if(g_tab==6&&!g_page){ g_focus=(g_focus+dir+3)%3; g_dirty=1; return; } if(g_focus<0||g_focus>=n) return;
  const Row* r=row(g_focus); int v;
  switch(r->t){ case R_SEG: case R_SEL: v=rget(r)+dir; if(v>=0 && v<count(r->opts)) rset(r,v); break;
    case R_TOG: rset(r,dir>0); break;
    case R_SLD: { int st=(r->hi-r->lo)>120? 5 : (r->hi-r->lo)>50? 2 : 1; v=rget(r)+dir*st; if(v<r->lo) v=r->lo; if(v>r->hi) v=r->hi; rset(r,v); break; }
    default: { int m=nsub(r); if(m>1){ g_sub=(g_sub+dir+m)%m; g_dirty=1; } } } }
static void move(int dir){ int n=nrows(); g_kbnav=1; if(g_tab==6&&!g_page){ g_focus= dir>0? n : (g_focus>=n? 0 : g_focus); g_sub=0; g_dirty=1; return; } g_focus+=dir; if(g_focus<0) g_focus=0; if(g_focus>n) g_focus=n; g_sub=0; ensure_visible(); g_dirty=1; }
static void pop_pick(int i){
  if(g_pop==POP_LIST){ const Row* r=row(g_pop_row); g_pop=POP_NONE; rset(r,i); }
  else if(g_pop==POP_CONFIRM){ g_pop=POP_NONE; if(g_pop_id==CF_PADS){ extern void kpads_yes(void); if(i==0) kpads_yes(); } else if(i==0) menu_confirmed(g_pop_id); }
  else g_pop=POP_NONE;
  g_dirty=1; }
static void pop_nav(int dx, int dy){
  if(g_pop==POP_LIST){ int c=count(row(g_pop_row)->opts); g_pop_sel+=dy; if(g_pop_sel<0) g_pop_sel=0; if(g_pop_sel>=c) g_pop_sel=c-1; }
  else if(g_pop==POP_CONFIRM){ if(dx) g_pop_sel= dx>0 || !g_pop_yes[0]; }
  else if(g_pop==POP_COLOR){ g_hsv[1]=c01(g_hsv[1]+dx*.04f); g_hsv[2]=c01(g_hsv[2]-dy*.04f); color_apply(); }
  g_dirty=1; }
static void hue_nav(int d){ g_hsv[0]=fmodf(g_hsv[0]+d*.03f+1,1); color_apply(); }

void kmenu_toggle(void){ extern int g_snxvk_on; if(!g_snxvk_on) return;
  if(g_st==ST_CLOSED){ g_tab=kopt_i("menu_tab",0); if(g_tab<0||g_tab>6) g_tab=0; g_page=0; g_pop=POP_NONE; g_focus=0; g_kbnav=g_padnav; g_menu_capture=0; g_dirty=1; g_release=0; g_st_t=plat_ns(); g_st=ST_OPENING; }
  else if(g_st!=ST_CLOSING){ g_menu_capture=0; g_pop=POP_NONE; g_st_t=plat_ns(); g_st=ST_CLOSING; } }
void kmenu_close(void){ if(g_st==ST_OPENING || g_st==ST_OPEN) kmenu_toggle(); }
/* the controllers question (pads_koppile.c): the menu on its Controls tab with the question over it */
void menu_ask_pads(const char* text, const char* yes){ if(g_st==ST_CLOSED || g_st==ST_CLOSING){ g_st=ST_CLOSED; kmenu_toggle(); } g_tab=3; g_page=0; g_focus=0; g_scroll=0; menu_confirm(CF_PADS,text,yes); g_pop_sel= yes[0]? 0 : 1; }
static void back(void){ g_dirty=1; if(g_menu_capture){ menu_capture_done(); return; } if(g_pop!=POP_NONE){ g_pop=POP_NONE; return; } if(g_page){ menu_page(0); return; } kmenu_toggle(); }

/* ------------------------------------------------------------ input: the window thread queues, the tick handles */
typedef struct { int kind; int a, b; } Ev; enum { E_KEY=1, E_MOVE, E_DOWN, E_UP, E_WHEEL, E_F1 };
#define EVN 256
static Ev g_ev[EVN]; static volatile LONG g_eh, g_et;
static void ev(int k, int a, int b){ LONG h=g_eh; if(h-g_et>=EVN) return; Ev e={k,a,b}; g_ev[h%EVN]=e; MemoryBarrier(); g_eh=h+1; }
int kmenu_wndmsg(void* hw, unsigned m, u64 w, i64 l){
  extern int g_snxvk_on; if(!g_snxvk_on) return 0; g_wnd=hw;
  if(m==WM_KEYDOWN && w==VK_F1){ if(!(l&(1<<30))) ev(E_F1,0,0); return 1; }
  if(m==WM_APP+9){ static int shown; if((int)w!=shown){ shown=(int)w; ShowCursor(shown); } return 1; }
  if(g_st==ST_CLOSED) return 0;
  switch(m){
    case WM_KEYDOWN: if(w==VK_F11||w==VK_F3||w==VK_F8) return 0; ev(E_KEY,(int)w,(l>>30)&1); return 1;
    case WM_KEYUP: return 0;
    case WM_MOUSEMOVE: ev(E_MOVE,GET_X_LPARAM(l),GET_Y_LPARAM(l)); return 1;
    case WM_LBUTTONDOWN: SetCapture(hw); ev(E_DOWN,GET_X_LPARAM(l),GET_Y_LPARAM(l)); return 1;
    case WM_LBUTTONUP: ReleaseCapture(); ev(E_UP,GET_X_LPARAM(l),GET_Y_LPARAM(l)); return 1;
    case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: if(g_menu_capture==1) ev(E_KEY,m==WM_RBUTTONDOWN? VK_RBUTTON : m==WM_MBUTTONDOWN? VK_MBUTTON : GET_XBUTTON_WPARAM(w)==1? VK_XBUTTON1 : VK_XBUTTON2,0); return 1;
    case WM_MOUSEWHEEL: ev(E_WHEEL,GET_WHEEL_DELTA_WPARAM(w),0); return 1;
    case WM_SETCURSOR: if(LOWORD(l)==HTCLIENT){ SetCursor(LoadCursor(NULL,IDC_ARROW)); return 1; } return 0; }
  return 0; }
static void mouse_at(int px, int py){ float s=fminf(g_winw/1280.f,g_winh/720.f); if(s<=0) return; g_mx=(px-(g_winw-1280*s)/2)/s; g_my=(py-(g_winh-720*s)/2)/s; }
static Hit* hit_at(void){ for(int i=g_nhit-1;i>=0;i--){ Hit* h=&g_hit[i]; if(g_mx>=h->x&&g_mx<h->x+h->w&&g_my>=h->y&&g_my<h->y+h->h){ if(h->row>=0 && h->kind!=H_TAB && h->kind!=H_POP && h->kind!=H_SV && h->kind!=H_HUE && h->kind!=H_EX && (g_my<221||g_my>546)) continue; return h; } } return NULL; }
static void slide(int ri){ const Row* r=row(ri); float f=c01((g_mx-736)/224); int v=r->lo+(int)lroundf(f*(r->hi-r->lo)); if(v!=rget(r)) rset(r,v); }
static void color_drag(void){ if(g_cdrag==1){ g_hsv[1]=c01((g_mx-520)/240); g_hsv[2]=1-c01((g_my-252)/170); } else g_hsv[0]=c01((g_mx-520)/240)*.9999f; color_apply(); }
extern int menu_capture_key(int vk);   /* menu_rows_koppile.c */
extern int menu_capture_pad(u64 b);
static void on_key(int vk, int rep){
  g_padnav=0;
  if(g_menu_capture==1){ if(rep) return; if(vk==VK_ESCAPE) menu_capture_done(); else if(menu_capture_key(vk)) menu_capture_done(); return; }
  if(g_menu_capture) { if(vk==VK_ESCAPE) menu_capture_done(); return; }
  if(vk==VK_ESCAPE){ if(!rep) back(); return; }
  g_kbnav=1; g_dirty=1;
  if(g_pop!=POP_NONE){ switch(vk){ case VK_UP: pop_nav(0,-1); break; case VK_DOWN: pop_nav(0,1); break; case VK_LEFT: pop_nav(-1,0); break; case VK_RIGHT: pop_nav(1,0); break; case 'Q': if(g_pop==POP_COLOR) hue_nav(-1); break; case 'E': if(g_pop==POP_COLOR) hue_nav(1); break; case VK_RETURN: case VK_SPACE: if(!rep) pop_pick(g_pop==POP_COLOR? 1 : g_pop_sel); break; } return; }
  switch(vk){ case 'Q': if(!rep) set_tab(g_tab-1); break; case 'E': if(!rep) set_tab(g_tab+1); break;
    case VK_UP: case 'W': move(-1); break; case VK_DOWN: case 'S': move(1); break; case VK_TAB: move((GetKeyState(VK_SHIFT)&0x8000)? -1 : 1); break;
    case VK_LEFT: case 'A': change(-1); break; case VK_RIGHT: case 'D': change(1); break;
    case VK_PRIOR: for(int i=0;i<5;i++) move(-1); break; case VK_NEXT: for(int i=0;i<5;i++) move(1); break;
    case VK_RETURN: case VK_SPACE: if(!rep) activate(g_focus,g_focus==nrows()||nsub(g_focus<nrows()&&!(g_tab==6&&!g_page)? row(g_focus) : &(Row){0})>1? g_sub : -1); break; } }
static void on_down(void){
  if(g_menu_capture==1){ if(menu_capture_key(VK_LBUTTON)) menu_capture_done(); return; } if(g_menu_capture) return;
  Hit* h=hit_at(); g_kbnav=0; g_padnav=0; g_dirty=1;
  if(!h){ if(g_pop==POP_LIST || g_pop==POP_COLOR) g_pop=POP_NONE; return; }
  switch(h->kind){ case H_TAB: set_tab(h->row); break; case H_SW: accent_pick(h->idx); break; case H_CUSTOM: accent_pick(6); break; case H_POP: pop_pick(h->idx); break;
    case H_SLD: g_drag=h->row; slide(h->row); break; case H_SV: g_cdrag=1; color_drag(); break; case H_HUE: g_cdrag=2; color_drag(); break; case H_ROW: break;
    default: g_focus=h->row; g_sub=h->idx; activate(h->row,h->idx); } }
static void on_move(void){ if(g_drag>=0){ slide(g_drag); return; } if(g_cdrag){ color_drag(); return; }
  Hit* h=hit_at(); int nh= h && (h->kind==H_ROW || h->row>=0) && h->kind!=H_TAB? h->row : -1; if(g_pop==POP_LIST && h && h->kind==H_POP && g_pop_sel!=h->idx){ g_pop_sel=h->idx; g_dirty=1; }
  static const Hit* last; static int ln; if(h!=last || g_nhit!=ln || nh!=g_hover || g_kbnav){ last=h; ln=g_nhit; g_hover=nh; g_kbnav=0; g_dirty=1; } }

/* controller: A presses, B goes back, LB / RB change tab, hold Minus + Plus opens and closes */
static void pad_tick(void){
  extern int kin_menu_pad(u64* b, i32* lx, i32* ly); static u64 prev, rep_t; static int combo, rep_d; u64 b; i32 lx,ly; if(!kin_menu_pad(&b,&lx,&ly)) b=0, lx=ly=0;
  if((b&(1u<<10)) && (b&(1u<<11))){ if(++combo==30) { g_padnav=1; kmenu_toggle(); } prev=b; return; } combo=0;
  if(g_st==ST_CLOSED || g_st==ST_CLOSING){ prev=b; return; }
  u64 dn=b&~prev; prev=b;
  if(g_menu_capture==2){ if(dn && menu_capture_pad(dn)) menu_capture_done(); return; }
  int d=0; if((b>>13&1)||ly>18000) d=1; else if((b>>15&1)||ly<-18000) d=2; else if((b>>12&1)||lx<-18000) d=3; else if((b>>14&1)||lx>18000) d=4;
  u64 now=plat_ns(); int go=0; if(d!=rep_d){ rep_d=d; go=d!=0; rep_t=now+380000000ull; } else if(d && now>=rep_t){ go=1; rep_t=now+90000000ull; }
  if(dn||go){ g_padnav=1; g_kbnav=1; g_dirty=1; }
  if(g_pop!=POP_NONE){ if(go) pop_nav(d==3?-1:d==4?1:0,d==1?-1:d==2?1:0); if(g_pop==POP_COLOR){ if(dn>>6&1) hue_nav(-1); if(dn>>7&1) hue_nav(1); } if(dn&1) pop_pick(g_pop==POP_COLOR? 1 : g_pop_sel); else if(dn>>1&1) back(); return; }
  if(go){ if(d==1) move(-1); else if(d==2) move(1); else change(d==3? -1 : 1); }
  if(dn>>6&1) set_tab(g_tab-1); if(dn>>7&1) set_tab(g_tab+1);
  if(dn&1) on_key(VK_RETURN,0), g_padnav=1; else if(dn>>1&1) back(); }

void kmenu_tick(void){
  extern int g_snxvk_on; if(!g_snxvk_on) return;
  static int first=1; if(first){ first=0; g_dirty=1; extern void menu_rows_init(void); menu_rows_init(); { extern void kperf_start(void); kperf_start(); } { extern void kdisplay_place(HWND,int); extern HWND backend_hwnd(void); if(kopt_i("monitor",0)>0 || kopt_i("window_native",0)) PostMessageA(backend_hwnd(),WM_APP+11,0,0); } }
  { extern void game_tick(void); game_tick(); extern void kpads_tick(void); kpads_tick(); }
  for(; g_et!=g_eh; g_et++){ Ev e=g_ev[g_et%EVN];
    if(e.kind==E_F1){ kmenu_toggle(); continue; } if(g_st==ST_CLOSED || g_st==ST_CLOSING) continue;
    switch(e.kind){ case E_KEY: on_key(e.a,e.b); break; case E_MOVE: mouse_at(e.a,e.b); on_move(); break; case E_DOWN: mouse_at(e.a,e.b); on_down(); break; case E_UP: g_drag=-1; g_cdrag=0; break;
      case E_WHEEL: if(g_menu_capture==1){ if(menu_capture_key(e.a>0? 0x1000 : 0x1001)) menu_capture_done(); break; } if(g_pop==POP_LIST) pop_nav(0,e.a>0? -1 : 1); else if(g_pop==POP_NONE){ g_scroll-=e.a*.5f; g_dirty=1; } break; } }
  pad_tick();
  u64 now=plat_ns();
  if(g_st==ST_OPENING && now-g_st_t>600000000ull) g_st=ST_OPEN;
  if(g_st==ST_CLOSING && now-g_st_t>=400000000ull){ g_closed_t=now; g_st=ST_CLOSED; g_release=1; }
  if(g_release){   /* what closed the menu isn't also a press in the game */
    int held=0; for(int v=1;v<256;v++) if(GetAsyncKeyState(v)&0x8000){ held=1; break; } extern int kin_menu_pad(u64*,i32*,i32*); u64 b; i32 x,y; if(kin_menu_pad(&b,&x,&y) && b) held=1; if(!held && now-g_closed_t>60000000ull) g_release=0; if(now-g_closed_t>1500000000ull) g_release=0; }
  { static int was; int o=g_st!=ST_CLOSED; if(o!=was && g_wnd){ was=o; extern int backend_fullscreen(void); PostMessageA(g_wnd,WM_APP+9,o && backend_fullscreen(),0); } }
  { /* the game waits while its window isn't the active one (an option; never before it was active once) */
    static int seen; extern int backend_focused(void); int f=backend_focused(); if(f) seen=1; static int off=-1; if(off<0) off=getenv("SWR_NO_FOCUS_PAUSE")!=NULL; g_focus_lost= seen && !f && !off && kopt_i("pause_unfocused",1); }
  if(g_toast[0] && now-g_toast_t>1600000000ull){ g_toast[0]=0; g_dirty=1; }
  static int lw,lh; if(g_winw!=lw||g_winh!=lh){ lw=g_winw; lh=g_winh; g_dirty=1; }
  int need= g_st!=ST_CLOSED || kopt_i("show_fps",0); if(g_dirty && need && g_winw>0){ g_dirty=0; render(); } }

/* test aid (SWR_CTRL "menu ..."): open/close, a key, a mouse click in stage pixels, the picture to a file */
void kmenu_test(const char* line){ char c[16]; int a=0,b=0; if(sscanf(line,"%*s %15s %d %d",c,&a,&b)<1) return;
  if(!strcmp(c,"toggle")) ev(E_F1,0,0); else if(!strcmp(c,"key")) ev(E_KEY,a,0);
  else if(!strcmp(c,"click")||!strcmp(c,"move")){ float s=fminf(g_winw/1280.f,g_winh/720.f); int x=(int)((g_winw-1280*s)/2+a*s), y=(int)((g_winh-720*s)/2+b*s); ev(E_MOVE,x,y); if(*c=='c'){ ev(E_DOWN,x,y); ev(E_UP,x,y); } }
  else if(!strcmp(c,"wheel")) ev(E_WHEEL,a,0);
  else if(!strcmp(c,"f7")){ extern void kperf_cycle(void); kperf_cycle(); } }   /* what F7 does: the overlay's next mode */
