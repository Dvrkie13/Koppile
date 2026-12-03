/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* vi + the nvnflinger buffer queue. QueueBuffer presents right away, there's no compositor */
#include "rt.h"
#include "present_koppile.h"

typedef struct { int used; u32 afmt; u32 nvmap_id; u32 w, h, stride, fmt, layout, bhl, pitch, offset; u64 size; u8 raw[0x16C]; u32 rawsize; int queued; } Slot;

static Slot slots[64];
static KEvent* g_vsync_ev; static KEvent* g_bufavail_ev;
volatile u64 g_present_n;   /* frames the game has presented (memscan counts frames with it) */
volatile int g_swap_force;   /* 0: the game's own swap interval; 1-4: this one instead */
static PMutex g_vilock; static int g_connected;
static int g_width=1280, g_height=720;
static u64 g_present_count;
static PCond g_free_cv;

/* ============================================================ parcels */
typedef struct { u8* d; u32 size, pos; } PR;

static u32 pr_u32(PR* p){ u32 v=0; if(p->pos+4<=p->size) memcpy(&v,p->d+p->pos,4); p->pos+=4; return v; }

static void pr_skip_token(PR* p){ pr_u32(p); i32 n=(i32)pr_u32(p); if(n>0) p->pos+=((u32)(n+1)*2+3)&~3u; }

typedef struct { u8 d[0x800]; u32 n; } PW;

static void pw_u32(PW* w, u32 v){ memcpy(w->d+w->n,&v,4); w->n+=4; }

static void pw_bytes(PW* w, const void* p, u32 n){ memcpy(w->d+w->n,p,n); w->n+=(n+3)&~3u; }

static void pw_flat(PW* w, const void* p, u32 n){ pw_u32(w,n); pw_u32(w,0); pw_bytes(w,p,n); }

static void pw_out(PW* w, u64 addr, u64 size){
  u8* o=GP(addr); u32 hdr[4]={w->n,0x10,0,0x10+w->n}; if(size<0x10+w->n) return;
  memcpy(o,hdr,16); memcpy(o+0x10,w->d,w->n); }

/* ============================================================ present */
void gpu_present_slot(Slot* s);

static void present_slot(int i){
  Slot* s=&slots[i]; if(!s->used) return;
  extern void vi_show_buffer(u32 nvmap_id, u32 offset, u32 w, u32 h, u32 pitch, u32 layout, u32 bhl, u32 fmt);
  vi_show_buffer(s->nvmap_id,s->offset,s->w,s->h,s->pitch,s->layout,s->bhl,s->afmt);
  g_present_count++; { extern void kperf_present(void); kperf_present(); }   /* Koppile: the overlay */
}

/* Koppile, on the presenter thread: the frame is shown and its buffer is free again */
void vi_job_show(const VpJob* j){
  extern volatile i32 g_vi_crop[4]; extern volatile u32 g_vi_transform;
  for(int i=0;i<4;i++) g_vi_crop[i]=j->crop[i]; g_vi_transform=j->transform;
  extern void vi_show_buffer(u32 nvmap_id, u32 offset, u32 w, u32 h, u32 pitch, u32 layout, u32 bhl, u32 fmt);
  vi_show_buffer(j->nvmap_id,j->offset,j->w,j->h,j->pitch,j->layout,j->bhl,j->fmt); g_present_count++;
  vi_job_release(j); }
/* Koppile: its buffer is free again (frame_mode=interp frees it once it is copied, interp_koppile.c) */
void vi_job_release(const VpJob* j){
  pm_lock(&g_vilock); slots[j->slot].queued=0; pc_broadcast(&g_free_cv); pm_unlock(&g_vilock);
  kevent_signal(g_bufavail_ev); }

static void vi_job_show_again(const VpJob* j){ extern void vi_show_buffer(u32,u32,u32,u32,u32,u32,u32,u32); vi_show_buffer(j->nvmap_id,j->offset,j->w,j->h,j->pitch,j->layout,j->bhl,j->fmt); }
/* SWR_FRAMETIME=1: where each frame's time goes, averaged and logged every 10 s (Koppile) */
static int ft_on(void){ static int on=-1; if(on<0) on=getenv("SWR_FRAMETIME")!=NULL; return on; }
static u64 ft_ns[8], ft_max[8], ft_t; static u32 ft_n, ft_late;
static u64 ft_mark(int k){ u64 now=plat_ns(), d=now-ft_t; if(ft_t){ ft_ns[k]+=d; if(d>ft_max[k]) ft_max[k]=d; } ft_t=now; return d; }
static void ft_frame(void){
  static u64 t0; u64 now=plat_ns(); static u64 lf; if(lf && now-lf>18000000ull) ft_late++; lf=now; ft_n++; if(!t0) t0=now;
  if(now-t0<10000000000ull) return;
  LOG("frametime: %u frames, %u over 18 ms; avg/max ms: game %.2f/%.1f, gpu fence %.2f/%.1f, present+limit %.2f/%.1f, pace %.2f/%.1f\n",ft_n,ft_late,
    ft_ns[0]/1e6/ft_n,ft_max[0]/1e6,ft_ns[1]/1e6/ft_n,ft_max[1]/1e6,ft_ns[2]/1e6/ft_n,ft_max[2]/1e6,ft_ns[3]/1e6/ft_n,ft_max[3]/1e6);
  memset(ft_ns,0,sizeof ft_ns); memset(ft_max,0,sizeof ft_max); ft_n=ft_late=0; t0=now; }

static int binder_transact(u32 id, u32 code, PR* in, PW* out){
  (void)id;
  switch(code){
    case 10: { /* CONNECT */
      g_connected=1; u32 qo[4]={(u32)g_width,(u32)g_height,0,0}; pw_bytes(out,qo,16); pw_u32(out,0); return 0; }
    case 11: vp_drain(); g_connected=0; pw_u32(out,0); return 0;
    case 14: { /* SET_PREALLOCATED_BUFFER */
      i32 slot=(i32)pr_u32(in); u32 has=pr_u32(in); vp_drain();
      if(slot>=0 && slot<64){ Slot* s=&slots[slot]; memset(s,0,sizeof *s);
        if(has){ u32 len=pr_u32(in); pr_u32(in); u8* g=in->d+in->pos;
          if(g_verbose>=2){ LOG("graphicbuffer len=%x:",len); for(int k=0;k<0x60;k+=4){ u32 q; memcpy(&q,g+k,4); LOG(" %x",q);} LOG("\n"); } if(len>sizeof s->raw) len=sizeof s->raw; memcpy(s->raw,g,len); s->rawsize=len;
          /* NvGraphicBuffer layout: hdr(12) unk0 nvmap_id unk2 magic pid type usage format ext_format stride total_size num_planes unk12 planes[] */
          /* GraphicBuffer: 'GBFR' + 10 words, followed by the NvGraphicBuffer minus its NativeHandle */
          u8* nb=g+0x1C; memcpy(&s->afmt,g+0x10,4);
          memcpy(&s->nvmap_id,nb+0x10,4); memcpy(&s->stride,nb+0x30,4);
          u8* pl=nb+0x40; memcpy(&s->w,pl,4); memcpy(&s->h,pl+4,4); u64 cf; memcpy(&cf,pl+8,8); s->fmt=(u32)cf; memcpy(&s->layout,pl+0x10,4);
          memcpy(&s->pitch,pl+0x14,4); memcpy(&s->offset,pl+0x1C,4); memcpy(&s->bhl,pl+0x24,4);
          s->used=1;
          LOG("vi: buffer %d  %ux%u pitch=%u layout=%u bhl=%u fmt=%x nvmap=%u\n",slot,s->w,s->h,s->pitch,s->layout,s->bhl,s->fmt,s->nvmap_id); } }
      pw_u32(out,0); return 0; }
    case 1: { /* REQUEST_BUFFER */
      i32 slot=(i32)pr_u32(in); Slot* s=(slot>=0&&slot<64)? &slots[slot] : NULL;
      if(s && s->used){ pw_u32(out,1); pw_flat(out,s->raw,s->rawsize); } else pw_u32(out,0);
      pw_u32(out,0); return 0; }
    case 3: { /* DEQUEUE_BUFFER */
      pm_lock(&g_vilock);
      int k=-1;
      for(;;){ for(int i=0;i<64;i++) if(slots[i].used && !slots[i].queued){ k=i; break; } if(k>=0) break;
        if(vp_on()){ if(!pc_wait(&g_free_cv,&g_vilock,2000000000)) continue; WARN("vi: no buffer came free in 2 s\n"); }   /* the presenter thread frees them */
        else pc_wait(&g_free_cv,&g_vilock,16000000); /* we release on present */
        for(int i=0;i<64;i++) slots[i].queued=0; }
      slots[k].queued=1;
      pm_unlock(&g_vilock);
      pw_u32(out,(u32)k); pw_u32(out,1);
      u32 fence[9]; memset(fence,0,sizeof fence); fence[1]=0xFFFFFFFFu; for(int i=1;i<4;i++) fence[1+i*2]=0xFFFFFFFFu;
      pw_flat(out,fence,0x24); pw_u32(out,0); return 0; }
    case 7: { /* QUEUE_BUFFER */
      i32 slot=(i32)pr_u32(in); int ft=ft_on(); if(ft) ft_mark(0);
      int async=vp_on() && slot>=0 && slot<64 && slots[slot].used; VpJob vj; memset(&vj,0,sizeof vj); if(!async) vp_drain();
      /* wait on the frame's fence if the GPU isn't done with it yet */
      u32 len=pr_u32(in); pr_u32(in); u8* qi=in->d+in->pos;
      if(len>=0x54){ u32 nf; memcpy(&nf,qi+0x30,4); if(nf>4) nf=4;
        for(u32 i=0;i<nf;i++){ u32 id,val; memcpy(&id,qi+0x34+i*8,4); memcpy(&val,qi+0x38+i*8,4); if(async){ vj.id[i]=id; vj.val[i]=val; vj.nf=i+1; } else if(id!=0xFFFFFFFFu) syncpt_wait(id,val,100000000); } }
      if(len>=0x28){ extern volatile i32 g_vi_crop[4]; extern volatile u32 g_vi_transform; i32 cr[4]; memcpy(cr,qi+0x0C,16); memcpy(vj.crop,cr,16); memcpy(&vj.transform,qi+0x20,4); if(!async){ for(int i=0;i<4;i++) g_vi_crop[i]=cr[i]; g_vi_transform=vj.transform; }
        { static u32 lt=0xFFFFFFFFu; static i32 lc[4]; if(lt!=vj.transform || memcmp(lc,cr,16)){ lt=vj.transform; memcpy(lc,cr,16); LOG("vi: crop (%d,%d)-(%d,%d) transform %x\n",cr[0],cr[1],cr[2],cr[3],lt); } } }
      if(ft) ft_mark(1);
      g_present_n++; { extern void kcap_present(void); kcap_present(); }
      { static u64 t0; static u32 n; u64 now=plat_ns(); n++; if(!t0) t0=now;
        if(now-t0>=10000000000ull){ LOG("vi: %.1f presents a second\n",n*1e9/(double)(now-t0)); n=0; t0=now; } }
      u32 swapi=1;
      if(len>=0x30){ memcpy(&swapi,qi+0x2C,4); static u32 lsi=0xFFFFFFFFu; if(swapi!=lsi){ lsi=swapi; LOG("vi: swap interval %u\n",swapi); } }
      if(async){ Slot* s=&slots[slot]; vj.slot=slot; vj.nvmap_id=s->nvmap_id; vj.offset=s->offset; vj.w=s->w; vj.h=s->h; vj.pitch=s->pitch; vj.layout=s->layout; vj.bhl=s->bhl; vj.fmt=s->afmt; { extern u32 kip_queue(u32,u32,u32,u32,u32); vj.kseq=kip_queue(s->nvmap_id,s->offset,s->w,s->h,(u32)slot); } }   /* Koppile: frame_mode=interp's frame mark */
      else if(slot>=0 && slot<64) present_slot(slot);
      if(ft) ft_mark(2);
      { /* hold each frame for its swap interval (x 1/60 s) like the console does. Pikmin 3 Deluxe asks for 2 and
           steps its logic once per frame, so without this it ran up to twice as fast (docs/research.md).
           g_swap_force (60 FPS patch, SWR_SWAP_FORCE) replaces the game's interval; SWR_SWAP_INTERVAL=0 turns
           the pacing off */
        static int on=-1; if(on<0){ const char* e=getenv("SWR_SWAP_INTERVAL"); on= !(e && *e=='0');
          const char* f=getenv("SWR_SWAP_FORCE"); if(f) g_swap_force=atoi(f); }
        if(g_swap_force>=1 && g_swap_force<=4) swapi=(u32)g_swap_force;
        g_vp_async= async && on && swapi>=1 && swapi<=4; if(async) vp_push(&vj);   /* before the pacing: shown as soon as it's done */
        if(async){ extern int kmenu_paused(void); if(kmenu_paused()){   /* the game waits here; its last frame is shown again under the menu */
          vp_drain(); while(kmenu_paused() && vp_on()){ vi_job_show_again(&vj); plat_sleep_ns(8000000); } } }
        static u64 last; u64 now=plat_ns();
        if(on && swapi>=1 && swapi<=4){ extern int g_fps_mode; const u64 vs= g_fps_mode==120? 8333333ull : 16666667ull; u64 want=last+swapi*vs;   /* koppile: 120 paces by half vsyncs */ if(last && now<want){ plat_sleep_ns((i64)(want-now)); now=want; }
          else if(async && last && now-want<swapi*vs/2) now=want; }   /* a little late: the next frame makes it up */
        last=now; }
      if(ft){ ft_mark(3); ft_frame(); }
      if(!async){ pm_lock(&g_vilock); if(slot>=0 && slot<64) slots[slot].queued=0; pc_broadcast(&g_free_cv); pm_unlock(&g_vilock);
      kevent_signal(g_bufavail_ev); }
      u32 qo[4]={(u32)g_width,(u32)g_height,0,0}; pw_bytes(out,qo,16); pw_u32(out,0); return 0; }
    case 8: { i32 slot=(i32)pr_u32(in); pm_lock(&g_vilock); if(slot>=0&&slot<64) slots[slot].queued=0; pc_broadcast(&g_free_cv); pm_unlock(&g_vilock); pw_u32(out,0); return 0; }
    case 9: { u32 what=pr_u32(in); u32 v= what==0? (u32)g_width : what==1? (u32)g_height : what==2? 1 : what==3? 1 : 0; pw_u32(out,v); pw_u32(out,0); return 0; }
    case 2: case 13: case 12: pw_u32(out,0); return 0;
    case 17: pw_u32(out,0); pw_u32(out,0); return 0;   /* GET_BUFFER_HISTORY: no entries, status ok. Mario Strikers asks every frame */
  }
  WARN("binder: code %u not implemented\n",code); pw_u32(out,0); return 0;
}

static int hos_binder(SvcObj* o, IpcCtx* c){
  switch(c->cmd){
    case 0: case 3: {
      u32 id=in32(c,0), code=in32(c,4);
      u64 ia,is,oa,os; buf_in(c,0,&ia,&is); buf_out(c,0,&oa,&os);
      PR in; in.d=GP(ia); u32 hdr[4]; memcpy(hdr,in.d,16); in.d+=hdr[1]; in.size=hdr[0]; in.pos=0;
      pr_skip_token(&in);
      PW* out=calloc(1,sizeof(PW));
      binder_transact(id,code,&in,out);
      pw_out(out,oa,os); free(out); return 0; }
    case 1: return 0;
    case 2: out_copy_h(c,h_new(&g_bufavail_ev->o)); return 0;
  }
  return stub_ok(o,c); }

static int sysdisp(SvcObj* o, IpcCtx* c){
  switch(c->cmd){
    case 1200: out64(c,1); return 0;
    case 1202: case 1203: out64(c,(u64)g_width); out64(c,(u64)g_height); return 0;
    case 3200: { out32(c,(u32)g_width); out32(c,(u32)g_height); out32(c,0x42700000); out32(c,0); return 0; }
  }
  (void)o; return 0; }

static int mgrdisp(SvcObj* o, IpcCtx* c){
  switch(c->cmd){ case 2010: { static u64 l=100; out64(c,l++); return 0; } }
  (void)o; return 0; }

static void native_window(IpcCtx* c, u32 binder){
  u64 a,s; buf_out(c,0,&a,&s); if(!a) return;
  /* HOS Parcel: flat_binder_object {type=2, flags, u64 handle, u64 0, char name[8]="dispdrv", ...} + object table {0} */
  u32 data[10]; memset(data,0,sizeof data); data[0]=2; data[1]=1; data[2]=binder; data[3]=0; memcpy(&data[6],"dispdrv\0",8);
  u32 hdr[4]={0x28,0x10,4,0x38}; u8* p=GP(a); memset(p,0,s<0x100?s:0x100); memcpy(p,hdr,16); memcpy(p+0x10,data,0x28);
}

static int appdisp(SvcObj* o, IpcCtx* c){
  switch(c->cmd){
    case 100: case 103: out_obj(c,svcobj_new("IHOSBinderDriver",hos_binder,0)); return 0;
    case 101: out_obj(c,svcobj_new("ISystemDisplayService",sysdisp,0)); return 0;
    case 102: out_obj(c,svcobj_new("IManagerDisplayService",mgrdisp,0)); return 0;
    case 1000: { u64 a,s; buf_out(c,0,&a,&s); if(a){ u8 info[0x60]; memset(info,0,sizeof info); strcpy((char*)info,"Default"); info[0x40]=1; u64 lc=1,w=(u64)g_width,h=(u64)g_height; memcpy(info+0x48,&lc,8); memcpy(info+0x50,&w,8); memcpy(info+0x58,&h,8); memcpy(GP(a),info,s<0x60?s:0x60); } out64(c,1); return 0; }
    case 1010: case 1011: out64(c,1); return 0;
    case 1020: case 1101: return 0;
    case 1102: out64(c,(u64)g_width); out64(c,(u64)g_height); return 0;
    case 2020: { native_window(c,1); out64(c,0x3C); return 0; }
    case 2021: case 2031: return 0;
    case 2030: { static u64 l=200; out64(c,l++); native_window(c,1); out64(c,0x3C); return 0; }
    case 2101: return 0;
    case 2102: out64(c,in32(c,0)==2? 1 : 0); return 0;
    /* GetIndirectLayerImage(Crop)Map: the picture of the inline keyboard, the game draws it over its own screen
       every frame. our keyboard is its own window so the picture is fully transparent. if we leave the buffer
       alone whatever was in that memory ends up over tomodachi life's name screens as colored noise */
    case 2450: case 2451: { u64 a,s;
      if(buf_out(c,0,&a,&s) && a && s && s<=(64u<<20)){ memset(GP(a),0,s);
        extern void (*g_ww_touch)(u64); if(g_ww_touch){ for(u64 o=0;o<s;o+=0x10000) g_ww_touch(a+o); g_ww_touch(a+s-1); } }
      out64(c,0); out64(c,0); return 0; }
    /* GetIndirectLayerImageRequiredMemoryInfo(width, height): size and alignment of that picture's buffer */
    case 2460: { u64 w=in64(c,0), h=in64(c,8), sz=((w*4+63)&~63ull)*((h+127)&~127ull); if(!w || !h || w>8192 || h>8192) sz=0x1000;   /* RGBA8, room for block linear */
      out64(c,(sz+0x1FFFF)&~0x1FFFFull); out64(c,0x1000); return 0; }
    case 5202: case 5203: out_copy_h(c,h_new(&g_vsync_ev->o)); return 0;
  }
  return stub_ok(o,c); }

static int vi_root(SvcObj* o, IpcCtx* c){
  if(c->cmd<=3){ out_obj(c,svcobj_new("IApplicationDisplayService",appdisp,0)); return 0; }
  return stub_ok(o,c); }

static SvcObj* new_vi(void){ return svcobj_new("vi",vi_root,0); }

void vi_vsync_tick(void){ kevent_signal(g_vsync_ev); }

void svc_vi_init(void){
  pm_init(&g_vilock); pc_init(&g_free_cv);
  g_vsync_ev=kevent_new("vsync",0); g_bufavail_ev=kevent_new("buffer",0); kevent_signal(g_bufavail_ev);
  kobj_ref(&g_vsync_ev->o); kobj_ref(&g_bufavail_ev->o);   /* kept by the runtime, see svc_core_init */
  if(g_opt_docked){ g_width=1920; g_height=1080; }
  svc_register("vi:u",new_vi); svc_register("vi:s",new_vi); svc_register("vi:m",new_vi);
}
