/* Koppile: frames are shown by their own thread. Part of Koppile (AGPL-3.0).

   On the console QueueBuffer returns at once and the display waits for the frame's fence, so the game prepares its next
   frame while the GPU draws the last one. Waiting in the call itself ran the two one after the other (Story, Day 34:
   6 ms of game, then 15 ms of GPU work = 46 FPS, with no thread full). Here the call hands the frame over; this thread
   waits for its fence, shows it and gives the buffer back. DequeueBuffer waits for a free buffer, so the game is never
   more than its own buffers (two) ahead. SWR_SYNC_PRESENT=1, or a recording: shown in the call, as before. */
#include "rt.h"
#include <string.h>
#include "present_koppile.h"

#define VP_N 8
static VpJob g_vpq[VP_N]; static u32 g_vph, g_vpt; static int g_vpbusy;
static PMutex g_vplk; static PCond g_vpcv, g_vpdone; static int g_vpon=-1;
static VpJob g_vplast; static volatile int g_vphas;   /* the frame on screen */
volatile int g_vp_async;   /* the limiter in vi_show_buffer leaves the pacing to QueueBuffer */

static void vp_thread(void* arg){ (void)arg;
  for(;;){
    pm_lock(&g_vplk); while(g_vph==g_vpt) pc_wait(&g_vpcv,&g_vplk,-1);
    VpJob j=g_vpq[g_vpt%VP_N]; g_vpt++; g_vpbusy=1; pm_unlock(&g_vplk);
    for(u32 i=0;i<j.nf;i++) if(j.id[i]!=0xFFFFFFFFu) syncpt_wait(j.id[i],j.val[i],100000000);
    { extern int kip_show(const VpJob*); extern volatile int g_kip_backlog; g_kip_backlog=(int)(g_vph-g_vpt); if(!kip_show(&j)){ vi_job_show(&j); extern void kperf_present(void); kperf_present(); } } g_vplast=j; g_vphas=1;   /* frame_mode=interp: the tick's images */
    pm_lock(&g_vplk); g_vpbusy=0; pc_broadcast(&g_vpdone); pm_unlock(&g_vplk); } }

int vp_on(void){
  extern volatile int g_vt_on, g_rec_active; extern int g_snxvk_on;
  if(g_vpon<0){ const char* e=getenv("SWR_SYNC_PRESENT"); g_vpon= !(e && *e!='0') && g_snxvk_on;
    if(g_vpon){ pm_init(&g_vplk); pc_init(&g_vpcv); pc_init(&g_vpdone);
      if(plat_thread(vp_thread,NULL,1u<<20)) { g_vpon=0; } else LOG("vi: frames are shown by their own thread\n"); } }
  return g_vpon && !g_vt_on && !g_rec_active; }

void vp_push(const VpJob* j){
  { extern void memscan_frame(void); memscan_frame(); }
  pm_lock(&g_vplk); while(g_vph-g_vpt>=VP_N) pc_wait(&g_vpdone,&g_vplk,-1);
  g_vpq[g_vph%VP_N]=*j; g_vph++; pc_signal(&g_vpcv); pm_unlock(&g_vplk); }

/* the frame on screen again, with what's drawn over it. only after vp_drain, with the game waiting */
void vp_show_last(void){ extern void vi_show_buffer(u32,u32,u32,u32,u32,u32,u32,u32); if(!g_vphas) return; const VpJob* j=&g_vplast;
  vi_show_buffer(j->nvmap_id,j->offset,j->w,j->h,j->pitch,j->layout,j->bhl,j->fmt); }

/* everything handed over has been shown (before buffers change, or a frame is shown in the call) */
void vp_drain(void){
  if(g_vpon<1) return;
  pm_lock(&g_vplk); while(g_vph!=g_vpt || g_vpbusy) if(pc_wait(&g_vpdone,&g_vplk,2000000000)) break;
  pm_unlock(&g_vplk); }
