/* Koppile: the presenter thread (present_koppile.c). Part of Koppile (AGPL-3.0). */
#pragma once
typedef struct { i32 slot; u32 nf, id[4], val[4]; i32 crop[4]; u32 transform; u32 nvmap_id, offset, w, h, pitch, layout, bhl, fmt; u32 kseq; } VpJob;   /* kseq: frame_mode=interp's tick (interp_koppile.c), 0 = none */
int  vp_on(void);
void vp_push(const VpJob* j);
void vp_drain(void);
void vp_show_last(void);
void vi_job_show(const VpJob* j);
void vi_job_release(const VpJob* j); /* svc_vi.c: its buffer is free again */   /* svc_vi.c: shows the frame and frees its buffer */
extern volatile int g_vp_async;
