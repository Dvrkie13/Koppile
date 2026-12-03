/* Koppile: the settings menu's rasterizer (menu_draw_koppile.h). Part of Koppile (AGPL-3.0). */
#include <windows.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include "menu_draw_koppile.h"
#include "menu_fonts_koppile.h"
typedef uint8_t u8; typedef uint32_t u32;

static float clamp01(float v){ return v<0? 0 : v>1? 1 : v; }
Col col_hex(unsigned v, float a){ Col c={((v>>16)&255)/255.f,((v>>8)&255)/255.f,(v&255)/255.f,a}; return c; }
Col col_a(Col c, float a){ c.a*=a; return c; }
static float s2l(float c){ return c<=0.04045f? c/12.92f : powf((c+0.055f)/1.055f,2.4f); }
static float l2s(float c){ c=clamp01(c); return c<=0.0031308f? c*12.92f : 1.055f*powf(c,1/2.4f)-0.055f; }
static void to_lab(Col c, float o[3]){
  float r=s2l(c.r), g=s2l(c.g), b=s2l(c.b);
  float l=cbrtf(0.4122214708f*r+0.5363325363f*g+0.0514459929f*b), m=cbrtf(0.2119034982f*r+0.6806995451f*g+0.1073969566f*b), s=cbrtf(0.0883024619f*r+0.2817188376f*g+0.6299787005f*b);
  o[0]=0.2104542553f*l+0.7936177850f*m-0.0040720468f*s; o[1]=1.9779984951f*l-2.4285922050f*m+0.4505937099f*s; o[2]=0.0259040371f*l+0.7827717662f*m-0.8086757660f*s; }
Col col_mix(Col a, Col b, float t){   /* t of a */
  float p[3], q[3]; to_lab(a,p); to_lab(b,q); float al=a.a*t+b.a*(1-t); if(al<=0){ Col z={0,0,0,0}; return z; }
  float L[3]; for(int i=0;i<3;i++) L[i]=(p[i]*a.a*t+q[i]*b.a*(1-t))/al;
  float l=L[0]+0.3963377774f*L[1]+0.2158037573f*L[2], m=L[0]-0.1055613458f*L[1]-0.0638541728f*L[2], s=L[0]-0.0894841775f*L[1]-1.2914855480f*L[2];
  l=l*l*l; m=m*m*m; s=s*s*s;
  Col c={l2s(4.0767416621f*l-3.3077115913f*m+0.2309699292f*s),l2s(-1.2684380046f*l+2.6097574011f*m-0.3413193965f*s),l2s(-0.0041960863f*l-0.7034186147f*m+1.7076147010f*s),al};
  return c; }
Paint solid(Col c){ Paint p; memset(&p,0,sizeof p); p.c[0]=c; return p; }
Rad rrad(float r){ Rad q={r,r,r,r}; return q; }
Rad rrad4(float xt, float yt, float xb, float yb){ Rad q={xt,yt,xb,yb}; return q; }

void cv_init(Cv* c, u32* px, int W, int H, int stride, float k, float ox, float oy){ c->px=px; c->W=W; c->H=H; c->stride=stride; c->k=k; c->ox=ox; c->oy=oy; cv_noclip(c); }
void cv_noclip(Cv* c){ c->c0=c->ox; c->d0=c->oy; c->c1=c->ox+c->W/c->k; c->d1=c->oy+c->H/c->k; }
void cv_clip(Cv* c, float x, float y, float w, float h){ cv_noclip(c);
  if(x>c->c0) c->c0=x; if(y>c->d0) c->d0=y; if(x+w<c->c1) c->c1=x+w; if(y+h<c->d1) c->d1=y+h; }

static inline void put(u32* d, float r, float g, float b, float a){   /* straight color over premultiplied bytes */
  if(a<=0.0015f) return; if(a>1) a=1;
  u32 v=*d; float ia=1-a;
  float R=(v&255)*ia+r*a*255, G=((v>>8)&255)*ia+g*a*255, B=((v>>16)&255)*ia+b*a*255, A=(v>>24)*ia+a*255;
  *d=(u32)(R+0.5f)|((u32)(G+0.5f)<<8)|((u32)(B+0.5f)<<16)|((u32)(A+0.5f)<<24); }

/* the pixels a box in design units touches, inside the clip */
static int span(Cv* c, float x, float y, float w, float h, int* x0, int* y0, int* x1, int* y1){
  if(x<c->c0){ w-=c->c0-x; x=c->c0; } if(y<c->d0){ h-=c->d0-y; y=c->d0; }
  if(x+w>c->c1) w=c->c1-x; if(y+h>c->d1) h=c->d1-y; if(w<=0 || h<=0) return 0;
  *x0=(int)floorf((x-c->ox)*c->k); *y0=(int)floorf((y-c->oy)*c->k); *x1=(int)ceilf((x+w-c->ox)*c->k); *y1=(int)ceilf((y+h-c->oy)*c->k);
  if(*x0<0) *x0=0; if(*y0<0) *y0=0; if(*x1>c->W) *x1=c->W; if(*y1>c->H) *y1=c->H; return *x0<*x1 && *y0<*y1; }
/* how much of the pixel the clip box lets through: whole pixels, so scrolled rows end on a clean edge */

static Rad fit(Rad r, float w, float h){
  float f=1; if(r.xt*2>w) f=w/(r.xt*2); if(r.xb*2*f>w) f=w/(r.xb*2); if((r.yt+r.yb)*f>h) f=h/(r.yt+r.yb);
  r.xt*=f; r.yt*=f; r.xb*=f; r.yb*=f; return r; }
/* signed distance to a rounded box (negative inside), elliptical corners */
static inline float sd(float px, float py, float x, float y, float w, float h, const Rad* r){
  float cx=x+w*0.5f, cy=y+h*0.5f, qx=fabsf(px-cx), qy=fabsf(py-cy), hw=w*0.5f, hh=h*0.5f;
  int top=py<cy; float rx= top? r->xt : r->xb, ry= top? r->yt : r->yb;
  float ex=qx-(hw-rx), ey=qy-(hh-ry);
  if(ex>0 && ey>0 && rx>0 && ry>0){
    if(rx==ry) return sqrtf(ex*ex+ey*ey)-rx;
    float nx=ex/rx, ny=ey/ry, l=sqrtf(nx*nx+ny*ny); if(l<1e-4f) return -(rx<ry?rx:ry);
    float gx=ex/(rx*rx), gy=ey/(ry*ry), g=sqrtf(gx*gx+gy*gy); return l*(l-1)/g; }
  float dx=qx-hw, dy=qy-hh;
  if(dx>0 && dy>0) return sqrtf(dx*dx+dy*dy);
  return dx>dy? dx : dy; }
static Col grad(const Paint* p, float t){
  float m=p->mid; if(t<=0) return p->c[0]; if(t>=1) return p->c[2];
  Col a,b; float f; if(t<m){ a=p->c[0]; b=p->c[1]; f=t/m; } else { a=p->c[1]; b=p->c[2]; f=(t-m)/(1-m); }
  Col c={a.r+(b.r-a.r)*f,a.g+(b.g-a.g)*f,a.b+(b.b-a.b)*f,a.a+(b.a-a.a)*f}; return c; }

void cv_rr(Cv* c, float x, float y, float w, float h, Rad r, Paint p){
  int x0,y0,x1,y1; if(!span(c,x-1,y-1,w+2,h+2,&x0,&y0,&x1,&y1)) return; r=fit(r,w,h); float ik=1/c->k;
  float gx=0,gy=0,rx=1,ry=1;
  if(p.kind==2){ gx=x+w*p.fx; gy=y+h*p.fy; float ax=p.fx>0.5f? p.fx : 1-p.fx, ay=p.fy>0.5f? p.fy : 1-p.fy; rx=w*ax*1.41421356f; ry=h*ay*1.41421356f; }
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride; Col q=p.c[0]; if(p.kind==1) q=grad(&p,(py-y)/h);
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik, v=clamp01(0.5f-sd(px,py,x,y,w,h,&r)*c->k); if(v<=0) continue;
      if(p.kind==2){ float ux=(px-gx)/rx, uy=(py-gy)/ry; q=grad(&p,sqrtf(ux*ux+uy*uy)); }
      put(d+i,q.r,q.g,q.b,q.a*v); } } }
void cv_ring(Cv* c, float x, float y, float w, float h, Rad r, float t, Col q){
  int x0,y0,x1,y1; if(!span(c,x-1,y-1,w+2,h+2,&x0,&y0,&x1,&y1)) return; r=fit(r,w,h); float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik, s=sd(px,py,x,y,w,h,&r); if(s<-t-ik){ float skip=-s-t-ik; int n=(int)(skip*c->k)-1; if(n>0 && px<x+w*0.5f) { i+=n-1; continue; } continue; }
      float v=clamp01(0.5f-s*c->k)-clamp01(0.5f-(s+t)*c->k); if(v>0) put(d+i,q.r,q.g,q.b,q.a*v); } } }
static inline float gauss(float s, float sigma){ /* how much of a blurred half plane covers a point s outside its edge */
  float t=s/(sigma*1.41421356f); return 0.5f*erfcf(t); }
void cv_shadow(Cv* c, float x, float y, float w, float h, Rad r, float dx, float dy, float blur, Col q){
  float sig=blur*0.5f; if(sig<0.01f) sig=0.01f; int x0,y0,x1,y1; if(!span(c,x+dx-blur*1.3f,y+dy-blur*1.3f,w+blur*2.6f,h+blur*2.6f,&x0,&y0,&x1,&y1)) return; r=fit(r,w,h); float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik, o=clamp01(0.5f+sd(px,py,x,y,w,h,&r)*c->k); if(o<=0) continue;
      put(d+i,q.r,q.g,q.b,q.a*o*gauss(sd(px-dx,py-dy,x,y,w,h,&r),sig)); } } }
void cv_glow(Cv* c, float x, float y, float w, float h, Rad r, float blur, Col q){
  float sig=blur*0.5f; if(sig<0.01f) sig=0.01f; int x0,y0,x1,y1; if(!span(c,x-blur*1.3f,y-blur*1.3f,w+blur*2.6f,h+blur*2.6f,&x0,&y0,&x1,&y1)) return; r=fit(r,w,h); float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik; put(d+i,q.r,q.g,q.b,q.a*gauss(sd(px,py,x,y,w,h,&r),sig)); } } }
void cv_inset(Cv* c, float x, float y, float w, float h, Rad r, float dx, float dy, float blur, Col q){
  float sig=blur*0.5f; int x0,y0,x1,y1; if(!span(c,x-1,y-1,w+2,h+2,&x0,&y0,&x1,&y1)) return; r=fit(r,w,h); float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik, in=clamp01(0.5f-sd(px,py,x,y,w,h,&r)*c->k); if(in<=0) continue;
      float s=sd(px-dx,py-dy,x,y,w,h,&r), v= sig<0.05f? clamp01(0.5f+s*c->k) : 1-gauss(s,sig); if(v>0.002f) put(d+i,q.r,q.g,q.b,q.a*in*v); } } }
void cv_ellipse_glow(Cv* c, float x, float y, float w, float h, Col a, Col b, float m, float end){
  int x0,y0,x1,y1; if(!span(c,x,y,w,h,&x0,&y0,&x1,&y1)) return; float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=(c->oy+(j+0.5f)*ik-y)/h*2-1; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=(c->ox+(i+0.5f)*ik-x)/w*2-1, l=sqrtf(px*px+py*py); if(l>=1) continue; l/=1.41421356f;   /* farthest corner */
      Col q=a; if(l>m){ float f=(l-m)/(end-m); if(f>=1) continue; q=b; q.a*=1-f; } else { float f=l/m; q.r=a.r+(b.r-a.r)*f; q.g=a.g+(b.g-a.g)*f; q.b=a.b+(b.b-a.b)*f; }
      put(d+i,q.r,q.g,q.b,q.a); } } }

/* ------------------------------------------------------------ strokes */
#define SEGS 1024
static float g_sg[SEGS][4]; static int g_sn;
static void seg(float a, float b, float c, float d){ if(g_sn<SEGS){ g_sg[g_sn][0]=a; g_sg[g_sn][1]=b; g_sg[g_sn][2]=c; g_sg[g_sn][3]=d; g_sn++; } }
static void stroke(Cv* c, float t, Col q){
  if(!g_sn) return; float ax=1e9f,ay=1e9f,bx=-1e9f,by=-1e9f;
  for(int i=0;i<g_sn;i++) for(int e=0;e<4;e+=2){ float x=g_sg[i][e], y=g_sg[i][e+1]; if(x<ax) ax=x; if(x>bx) bx=x; if(y<ay) ay=y; if(y>by) by=y; }
  float ht=t*0.5f; int x0,y0,x1,y1; if(!span(c,ax-ht-1,ay-ht-1,bx-ax+t+2,by-ay+t+2,&x0,&y0,&x1,&y1)) return; float ik=1/c->k;
  for(int j=y0;j<y1;j++){ float py=c->oy+(j+0.5f)*ik; u32* d=c->px+(size_t)j*c->stride;
    for(int i=x0;i<x1;i++){ float px=c->ox+(i+0.5f)*ik, best=1e18f;
      for(int s=0;s<g_sn;s++){ float* g=g_sg[s]; float vx=g[2]-g[0], vy=g[3]-g[1], wx=px-g[0], wy=py-g[1], L=vx*vx+vy*vy, u= L>0? (wx*vx+wy*vy)/L : 0; u=clamp01(u);
        float ex=wx-vx*u, ey=wy-vy*u, e=ex*ex+ey*ey; if(e<best) best=e; }
      float v=clamp01(0.5f-(sqrtf(best)-ht)*c->k); if(v>0) put(d+i,q.r,q.g,q.b,q.a*v); } } }
void cv_line(Cv* c, float x0, float y0, float x1, float y1, float t, Col q){ g_sn=0; seg(x0,y0,x1,y1); stroke(c,t,q); }

static const char* num(const char* p, float* v){ while(*p==' '||*p==',') p++; char* e; *v=strtof(p,&e);
  /* strtof takes "0.5.5" as 0.5 and stops at the second dot, as SVG wants */ return e; }
static int flag(const char** p){ while(**p==' '||**p==',') (*p)++; int f= **p=='1'; (*p)++; return f; }
static int isnum(const char* p){ while(*p==' '||*p==',') p++; return (*p>='0'&&*p<='9')||*p=='-'||*p=='.'||*p=='+'; }
static void arc(float x0, float y0, float rx, float ry, int large, int sweep, float x1, float y1, float ox, float oy, float s){
  float dx=(x0-x1)/2, dy=(y0-y1)/2, l=dx*dx/(rx*rx)+dy*dy/(ry*ry); if(l>1){ rx*=sqrtf(l); ry*=sqrtf(l); }
  float n=rx*rx*ry*ry-rx*rx*dy*dy-ry*ry*dx*dx, dn=rx*rx*dy*dy+ry*ry*dx*dx, f= dn>0? sqrtf(fmaxf(0,n/dn)) : 0; if(large==sweep) f=-f;
  float cxp=f*rx*dy/ry, cyp=-f*ry*dx/rx, cx=cxp+(x0+x1)/2, cy=cyp+(y0+y1)/2;
  float a0=atan2f((dy-cyp)/ry,(dx-cxp)/rx), a1=atan2f((-dy-cyp)/ry,(-dx-cxp)/rx), da=a1-a0; if(sweep && da<0) da+=6.2831853f; if(!sweep && da>0) da-=6.2831853f;
  int N=(int)(fabsf(da)*8)+2; float lx=x0, ly=y0; for(int i=1;i<=N;i++){ float a=a0+da*i/N, qx=cx+rx*cosf(a), qy=cy+ry*sinf(a); seg(ox+lx*s,oy+ly*s,ox+qx*s,oy+qy*s); lx=qx; ly=qy; } }
static void cubic(float x0,float y0,float x1,float y1,float x2,float y2,float x3,float y3,float ox,float oy,float s){
  float lx=x0, ly=y0; for(int i=1;i<=12;i++){ float t=i/12.f, u=1-t, qx=u*u*u*x0+3*u*u*t*x1+3*u*t*t*x2+t*t*t*x3, qy=u*u*u*y0+3*u*u*t*y1+3*u*t*t*y2+t*t*t*y3; seg(ox+lx*s,oy+ly*s,ox+qx*s,oy+qy*s); lx=qx; ly=qy; } }
void cv_path(Cv* c, const char* p, float ox, float oy, float s, float t, Col q){
  g_sn=0; float x=0,y=0,sx=0,sy=0,px=0,py=0; char cmd=0;
  while(*p){ while(*p==' '||*p==',') p++; if(!*p) break;
    if((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')) cmd=*p++; else if(!isnum(p)) break;
    int rel= cmd>='a'; float a,b,d,e,f,g; char C= rel? cmd-32 : cmd; float bx= rel? x : 0, by= rel? y : 0;
    if(C=='Z'){ seg(ox+x*s,oy+y*s,ox+sx*s,oy+sy*s); x=sx; y=sy; continue; }
    if(C=='M'){ p=num(p,&a); p=num(p,&b); x=sx=bx+a; y=sy=by+b; cmd= rel? 'l' : 'L'; px=x; py=y; continue; }
    if(C=='L'){ p=num(p,&a); p=num(p,&b); seg(ox+x*s,oy+y*s,ox+(bx+a)*s,oy+(by+b)*s); x=bx+a; y=by+b; }
    else if(C=='H'){ p=num(p,&a); seg(ox+x*s,oy+y*s,ox+(bx+a)*s,oy+y*s); x=bx+a; }
    else if(C=='V'){ p=num(p,&a); seg(ox+x*s,oy+y*s,ox+x*s,oy+(by+a)*s); y=by+a; }
    else if(C=='C'){ p=num(p,&a); p=num(p,&b); p=num(p,&d); p=num(p,&e); p=num(p,&f); p=num(p,&g); cubic(x,y,bx+a,by+b,bx+d,by+e,bx+f,by+g,ox,oy,s); px=bx+d; py=by+e; x=bx+f; y=by+g; continue; }
    else if(C=='S'){ p=num(p,&d); p=num(p,&e); p=num(p,&f); p=num(p,&g); cubic(x,y,2*x-px,2*y-py,bx+d,by+e,bx+f,by+g,ox,oy,s); px=bx+d; py=by+e; x=bx+f; y=by+g; continue; }
    else if(C=='A'){ p=num(p,&a); p=num(p,&b); p=num(p,&d); int lf=flag(&p), sw=flag(&p); p=num(p,&f); p=num(p,&g); arc(x,y,a,b,lf,sw,bx+f,by+g,ox,oy,s); x=bx+f; y=by+g; }
    else break;
    px=x; py=y; }
  stroke(c,t,q); }

/* ------------------------------------------------------------ text (GDI's glyph outlines as gray bitmaps) */
typedef struct { int font, px; u32 cp; int w, h, x, y, adv; u8* bits; } Glyph;
#define GC 4096
static Glyph* g_gl[GC];
typedef struct { int font, px; HFONT f; int asc, desc; } Face;
static Face g_face[64]; static int g_nface; static HDC g_tdc;
static void fonts_load(void){
  static int done; if(done) return; done=1; DWORD n;
  AddFontMemResourceEx((void*)menu_font_head,sizeof menu_font_head,NULL,&n); AddFontMemResourceEx((void*)menu_font_body,sizeof menu_font_body,NULL,&n);
  g_tdc=CreateCompatibleDC(NULL); }
static Face* face(int font, int px){   /* font 2: the system's own, for letters the two don't have (Japanese) */
  fonts_load(); for(int i=0;i<g_nface;i++) if(g_face[i].font==font && g_face[i].px==px) return &g_face[i];
  if(g_nface==64) return &g_face[0];
  Face* f=&g_face[g_nface++]; f->font=font; f->px=px;
  f->f=CreateFontW(-px,0,0,0,font==2? 700 : 400,0,0,0,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,font==F_HEAD? L"Koppile Head" : font==F_BODY? L"Koppile Body" : L"Yu Gothic UI");
  SelectObject(g_tdc,f->f); TEXTMETRICW tm; GetTextMetricsW(g_tdc,&tm); f->asc=tm.tmAscent; f->desc=tm.tmDescent; return f; }
static Glyph* glyph(int font, int px, u32 cp){
  if(cp>0x17F && !(cp>=0x2013 && cp<=0x2026) && font!=2) font=2;
  u32 k=(cp*2654435761u^(u32)px*40503u^(u32)font*97u)&(GC-1); for(int t=0;t<GC;t++){ Glyph* g=g_gl[k]; if(!g) break; if(g->font==font && g->px==px && g->cp==cp) return g; k=(k+1)&(GC-1); }
  Face* f=face(font,px); SelectObject(g_tdc,f->f);
  MAT2 m={{0,1},{0,0},{0,0},{0,1}}; GLYPHMETRICS gm; memset(&gm,0,sizeof gm);
  DWORD n=GetGlyphOutlineW(g_tdc,cp,GGO_GRAY8_BITMAP|GGO_UNHINTED,&gm,0,NULL,&m);
  Glyph* g=calloc(1,sizeof *g); if(!g) return NULL; g->font=font; g->px=px; g->cp=cp;
  if(n==GDI_ERROR){ GetGlyphOutlineW(g_tdc,cp,GGO_METRICS,&gm,0,NULL,&m); n=0; }
  g->adv=gm.gmCellIncX; g->x=gm.gmptGlyphOrigin.x; g->y=gm.gmptGlyphOrigin.y;
  if(n){ g->bits=malloc(n); GetGlyphOutlineW(g_tdc,cp,GGO_GRAY8_BITMAP|GGO_UNHINTED,&gm,n,g->bits,&m); g->w=gm.gmBlackBoxX; g->h=gm.gmBlackBoxY; }
  if(!g_gl[k]) g_gl[k]=g; return g; }
static const char* utf8(const char* s, u32* cp){ const u8* p=(const u8*)s; if(*p<0x80){ *cp=*p; return s+1; }
  if(*p<0xE0){ *cp=(p[0]&31)<<6|(p[1]&63); return s+2; } *cp=(p[0]&15)<<12|(p[1]&63)<<6|(p[2]&63); return s+3; }
static float textpx(int font, int px, const char* s, float sp){ float w=0; while(*s){ u32 cp; s=utf8(s,&cp); Glyph* g=glyph(font,px,cp); if(g) w+=g->adv+sp; } return w; }
/* the glyph cache and GDI's DC are shared: the menu (frontend thread) and the performance overlay (its own thread) */
static SRWLOCK g_tlk=SRWLOCK_INIT;
float cv_text_w(int font, float size, const char* s, float sp, float k){ AcquireSRWLockExclusive(&g_tlk); float r=textpx(font,(int)(size*k+0.5f),s,sp*k)/k; ReleaseSRWLockExclusive(&g_tlk); return r; }
static float cv_text_(Cv* c, int font, float size, const char* s, float x, float y, int align, Col q, float sp, Col gl, float blur);
float cv_text(Cv* c, int font, float size, const char* s, float x, float y, int align, Col q, float sp, Col gl, float blur){
  AcquireSRWLockExclusive(&g_tlk); float r=cv_text_(c,font,size,s,x,y,align,q,sp,gl,blur); ReleaseSRWLockExclusive(&g_tlk); return r; }
static float cv_text_(Cv* c, int font, float size, const char* s, float x, float y, int align, Col q, float sp, Col gl, float blur){
  int px=(int)(size*c->k+0.5f); Face* f=face(font,px); float w=textpx(font,px,s,sp*c->k), X=(x-c->ox)*c->k, Y=(y-c->oy)*c->k+(f->asc-f->desc)*0.5f;
  if(align==1) X-=w*0.5f; else if(align==2) X-=w;
  int cx0=(int)floorf((c->c0-c->ox)*c->k), cy0=(int)floorf((c->d0-c->oy)*c->k), cx1=(int)ceilf((c->c1-c->ox)*c->k), cy1=(int)ceilf((c->d1-c->oy)*c->k);
  if(cx0<0) cx0=0; if(cy0<0) cy0=0; if(cx1>c->W) cx1=c->W; if(cy1>c->H) cy1=c->H;
  int by=(int)floorf(Y+0.5f);
  for(int pass= blur>0? 0 : 1; pass<2; pass++){
    float bx=X; const char* p=s;
    if(!pass){   /* the glow: the text's coverage, blurred with three boxes */
      int R=(int)(blur*c->k+0.5f), W=(int)w+R*4+4, H=f->asc+f->desc+R*4; float* m=calloc((size_t)W*H,sizeof *m), *t=malloc(sizeof(float)*(W>H?W:H)); if(!m||!t){ free(m); free(t); continue; }
      float gx=R*2; while(*p){ u32 cp; p=utf8(p,&cp); Glyph* g=glyph(font,px,cp); if(!g) continue;
        for(int j=0;j<g->h;j++) for(int i=0;i<g->w;i++){ int dx=(int)gx+g->x+i, dy=R*2+f->asc-g->y+j; if(dx>=0&&dy>=0&&dx<W&&dy<H){ float v=g->bits[j*((g->w+3)&~3)+i]/64.f; if(v>m[dy*W+dx]) m[dy*W+dx]=v; } } gx+=g->adv+sp*c->k; }
      int r=(R+2)/3; if(r<1) r=1; float n=1.f/(2*r+1);
      for(int it=0;it<3;it++){
        for(int j=0;j<H;j++){ float* l=m+(size_t)j*W, a=0; for(int i=-r;i<W;i++){ if(i+r<W) a+=l[i+r]; if(i-r-1>=0) a-=l[i-r-1]; if(i>=0) t[i]=a*n; } memcpy(l,t,sizeof(float)*W); }
        for(int i=0;i<W;i++){ float a=0; for(int j=-r;j<H;j++){ if(j+r<H) a+=m[(size_t)(j+r)*W+i]; if(j-r-1>=0) a-=m[(size_t)(j-r-1)*W+i]; if(j>=0) t[j]=a*n; } for(int j=0;j<H;j++) m[(size_t)j*W+i]=t[j]; } }
      for(int j=0;j<H;j++) for(int i=0;i<W;i++){ int dx=(int)X-R*2+i, dy=by-f->asc-R*2+j; if(dx>=cx0&&dy>=cy0&&dx<cx1&&dy<cy1) put(c->px+(size_t)dy*c->stride+dx,gl.r,gl.g,gl.b,gl.a*clamp01(m[(size_t)j*W+i])); }
      free(m); free(t); continue; }
    while(*p){ u32 cp; p=utf8(p,&cp); Glyph* g=glyph(font,px,cp); if(!g) continue; int gx=(int)floorf(bx+0.5f)+g->x, gy=by-g->y;
      for(int j=0;j<g->h;j++){ int dy=gy+j; if(dy<cy0||dy>=cy1) continue; const u8* l=g->bits+(size_t)j*((g->w+3)&~3); u32* d=c->px+(size_t)dy*c->stride;
        for(int i=0;i<g->w;i++){ int dx=gx+i; if(dx>=cx0&&dx<cx1&&l[i]) put(d+dx,q.r,q.g,q.b,q.a*l[i]/64.f); } }
      bx+=g->adv+sp*c->k; } }
  return w/c->k; }
