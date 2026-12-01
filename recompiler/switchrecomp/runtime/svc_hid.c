/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* hid. games read the shared memory directly, so we fill it in the real layout (17 entry LIFOs) */
#include "rt.h"
#include "hid_layout.h"
#include <math.h>

KShmem* kshmem_new(u64 size, const char* name);
u8* kshmem_ptr(KShmem* s);
static KShmem* g_hid_shm;
PadState g_pad;
/* player 2 (Koppile co-op): npad No2. g_pad2_on is set while a device feeds it (the second gamepad), or always
   with SWR_FAKE_PAD2=1 (a connected but idle second controller, for testing two-player menus with one pad) */
PadState g_pad2; volatile int g_pad2_on;
volatile int g_pad2_fake=-1;   /* test aid: the fake second controller, -1 = as SWR_FAKE_PAD2 says */
static int g_p2_shown;   /* what No2 currently reports: 1 connected, 0 not */
static u64 g_samp;
static u32 g_style_supported=0x7F;
static KEvent* g_style_ev[10];
static void no1_setup(void);
static void no2_update(u8* b);

static void lifo_push(u8* lifo, u32 esize, const void* state, u32 ssize, u64 samp){
  /* lifo header: unused, buffer_count, tail, count. entries: {u64 sampling_number; state}. the entry's sampling
     number is the state's one shifted left by one. SDK 20+ readers (nn::hid::GetNpadStates in tomodachi life:
     living the dream) retry until it matches, older SDKs only check that it doesn't change while they copy the
     state */
  u64 cnt=17, tail, count, tag=samp<<1; memcpy(&tail,lifo+0x10,8); memcpy(&count,lifo+0x18,8);
  tail=(tail+1)%cnt; u8* e=lifo+0x20+tail*esize;
  memcpy(e,&tag,8); memcpy(e+8,state,ssize);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  memcpy(lifo+8,&cnt,8); memcpy(lifo+0x10,&tail,8); if(count<16) count++; memcpy(lifo+0x18,&count,8);
}

/* npad index: 0..7 = No1..No8, 8 = Handheld (0x20), 9 = Other (0x10) */
static void npad_setup(u8* base, int idx, u32 style, u32 devtype){
  u8* e=base+HO_HidSharedMemory_npad+idx*HS_HidNpadSharedMemoryEntry;
  memcpy(e+HO_HidNpadInternalState_style_set,&style,4);
  u32 jam=0; memcpy(e+HO_HidNpadInternalState_joy_assignment_mode,&jam,4);
  u32 col[3]={1,0xFF323232u,0xFF0A0A0A}; memcpy(e+HO_HidNpadInternalState_full_key_color,col,12);
  u32 jc[5]={1,0xFF3C3C3Cu,0xFF0A0A0A,0xFF3C3C3Cu,0xFF0A0A0A}; memcpy(e+HO_HidNpadInternalState_joy_color,jc,20);
  memcpy(e+HO_HidNpadInternalState_device_type,&devtype,4);
  u64 props=(1ull<<0)|(1ull<<1)|(1ull<<2)|(1ull<<3)|(1ull<<11)|(1ull<<12); /* charging, powered, dual joy... + abxy + plus/minus */
  memcpy(e+HO_HidNpadInternalState_system_properties,&props,8);
  u32 bat[3]={4,4,4}; memcpy(e+HO_HidNpadInternalState_battery_level,bat,12);
  u32 fattr=0; memcpy(e+HO_HidNpadInternalState_applet_footer_ui_attribute,&fattr,4);
  u8 ftype= idx==8? 4 : 3; e[HO_HidNpadInternalState_applet_footer_ui_type]=ftype;   /* handheld / pro controller */
}

void hid_update(void){
  if(!g_hid_shm) return;
  u8* b=kshmem_ptr(g_hid_shm);
  g_samp++;
  u8 st[0x28]; memset(st,0,sizeof st);
  u64 btn=g_pad.buttons;
  /* sticks also set the stick-direction button bits, like hw */
  if(g_pad.lx<-16000) btn|=1ull<<16; if(g_pad.ly>16000) btn|=1ull<<17; if(g_pad.lx>16000) btn|=1ull<<18; if(g_pad.ly<-16000) btn|=1ull<<19;
  if(g_pad.rx<-16000) btn|=1ull<<20; if(g_pad.ry>16000) btn|=1ull<<21; if(g_pad.rx>16000) btn|=1ull<<22; if(g_pad.ry<-16000) btn|=1ull<<23;
  memcpy(st+HO_HidNpadCommonState_sampling_number,&g_samp,8);
  memcpy(st+HO_HidNpadCommonState_buttons,&btn,8);
  i32 s4[4]={g_pad.lx,g_pad.ly,g_pad.rx,g_pad.ry}; memcpy(st+HO_HidNpadCommonState_analog_stick_l,s4,16);
  u32 attr=1; memcpy(st+HO_HidNpadCommonState_attributes,&attr,4);   /* IsConnected */
  /* No1 = pro / dual joycon, Handheld = attached. the input comes from one device, like on the console: No1 when
     the game takes a pro controller or dual joycons, the Handheld npad otherwise. the other one stays connected but
     idle. sending every press to both made games that follow "the last controller used" switch on each press:
     Pikmin 3 Deluxe swapped No1 and Handheld on every A in the Mission and Side Story menus, which reset the
     cursor and dropped the press (koppile) */
  int on_hh= !(g_style_supported&((1u<<0)|(1u<<2)));
  u8 idle[0x28]; memcpy(idle,st,sizeof idle); memset(idle+HO_HidNpadCommonState_buttons,0,8); memset(idle+HO_HidNpadCommonState_analog_stick_l,0,16);
  const u8* s0= on_hh? idle : st; const u8* sh= on_hh? st : idle;
  u8* e0=b+HO_HidSharedMemory_npad;
  lifo_push(e0+HO_HidNpadInternalState_full_key_lifo,HS_HidNpadCommonStateAtomicStorage,s0,0x28,g_samp);
  lifo_push(e0+HO_HidNpadInternalState_joy_dual_lifo,HS_HidNpadCommonStateAtomicStorage,s0,0x28,g_samp);
  lifo_push(e0+HO_HidNpadInternalState_handheld_lifo,HS_HidNpadCommonStateAtomicStorage,s0,0x28,g_samp);
  u8* eh=b+HO_HidSharedMemory_npad+8*HS_HidNpadSharedMemoryEntry;
  lifo_push(eh+HO_HidNpadInternalState_handheld_lifo,HS_HidNpadCommonStateAtomicStorage,sh,0x28,g_samp);
  lifo_push(eh+HO_HidNpadInternalState_full_key_lifo,HS_HidNpadCommonStateAtomicStorage,sh,0x28,g_samp);
  /* player 2 on No2: its own device only, never player 1's input. connected and idle when it's the fake one */
  no2_update(b);
  u8* e1=b+HO_HidSharedMemory_npad+1*HS_HidNpadSharedMemoryEntry;
  { u8 s2[0x28]; memset(s2,0,sizeof s2); memcpy(s2+HO_HidNpadCommonState_sampling_number,&g_samp,8);
    if(g_p2_shown){ PadState p=g_pad2; u64 b2=p.buttons;
      if(p.lx<-16000) b2|=1ull<<16; if(p.ly>16000) b2|=1ull<<17; if(p.lx>16000) b2|=1ull<<18; if(p.ly<-16000) b2|=1ull<<19;
      if(p.rx<-16000) b2|=1ull<<20; if(p.ry>16000) b2|=1ull<<21; if(p.rx>16000) b2|=1ull<<22; if(p.ry<-16000) b2|=1ull<<23;
      memcpy(s2+HO_HidNpadCommonState_buttons,&b2,8);
      i32 t4[4]={p.lx,p.ly,p.rx,p.ry}; memcpy(s2+HO_HidNpadCommonState_analog_stick_l,t4,16);
      u32 a2=1; memcpy(s2+HO_HidNpadCommonState_attributes,&a2,4); }
    lifo_push(e1+HO_HidNpadInternalState_full_key_lifo,HS_HidNpadCommonStateAtomicStorage,s2,0x28,g_samp);
    lifo_push(e1+HO_HidNpadInternalState_joy_dual_lifo,HS_HidNpadCommonStateAtomicStorage,s2,0x28,g_samp); }
  /* unused npads still need a sampling number, the SDK looks at it */
  u8 z[0x28]; memset(z,0,sizeof z); memcpy(z,&g_samp,8);
  for(int i=2;i<10;i++){ if(i==8) continue; u8* e=b+HO_HidSharedMemory_npad+i*HS_HidNpadSharedMemoryEntry;
    lifo_push(e+HO_HidNpadInternalState_full_key_lifo,HS_HidNpadCommonStateAtomicStorage,z,0x28,g_samp); }
  /* six-axis: {i64 delta_time ns, i64 sampling_number, acceleration, angular_velocity, angle, direction[3][3],
     attributes}. at rest it's gravity down. g_pad.gyro (mouse aim) turns the controller: the angular velocity is
     reported as is and integrated into the angle (revolutions) and the direction matrix */
  static u64 last_ns; static float dir[9]={1,0,0, 0,1,0, 0,0,1}, ang[3];
  u64 now=plat_ns(); i64 dt_ns= last_ns? (i64)(now-last_ns) : 16666667; last_ns=now;
  if(dt_ns>100000000) dt_ns=100000000;
  if(g_pad.gyro_reset){ g_pad.gyro_reset=0; float id[9]={1,0,0, 0,1,0, 0,0,1}; memcpy(dir,id,sizeof dir); memset(ang,0,sizeof ang); }
  float w[3]={g_pad.gyro[0],g_pad.gyro[1],g_pad.gyro[2]};
  if(w[0]||w[1]||w[2]){
    float dt=(float)dt_ns*1e-9f; for(int i=0;i<3;i++) ang[i]+=w[i]*dt;
    /* body frame rotation by w*dt (radians): R = R * Rot. rows of dir are the controller's x, y, z axes */
    float rx=w[0]*dt*6.2831853f, ry=w[1]*dt*6.2831853f, rz=w[2]*dt*6.2831853f, th=sqrtf(rx*rx+ry*ry+rz*rz);
    if(th>0){ float kx=rx/th, ky=ry/th, kz=rz/th, s=sinf(th), c=cosf(th), t=1-c;
      float r[9]={t*kx*kx+c, t*kx*ky-s*kz, t*kx*kz+s*ky,  t*kx*ky+s*kz, t*ky*ky+c, t*ky*kz-s*kx,  t*kx*kz-s*ky, t*ky*kz+s*kx, t*kz*kz+c};
      float n[9]; for(int i=0;i<3;i++) for(int j=0;j<3;j++) n[i*3+j]=r[i*3+0]*dir[0*3+j]+r[i*3+1]*dir[1*3+j]+r[i*3+2]*dir[2*3+j];
      /* re-orthonormalize (Gram-Schmidt on the rows) so it doesn't drift */
      for(int i=0;i<3;i++){ for(int k=0;k<i;k++){ float d=n[i*3]*n[k*3]+n[i*3+1]*n[k*3+1]+n[i*3+2]*n[k*3+2]; for(int j=0;j<3;j++) n[i*3+j]-=d*n[k*3+j]; }
        float l=sqrtf(n[i*3]*n[i*3]+n[i*3+1]*n[i*3+1]+n[i*3+2]*n[i*3+2]); if(l>0) for(int j=0;j<3;j++) n[i*3+j]/=l; }
      memcpy(dir,n,sizeof dir); } }
  u8 six[HS_HidSixAxisSensorState]; memset(six,0,sizeof six);
  memcpy(six,&dt_ns,8); memcpy(six+8,&g_samp,8);
  /* gravity in the controller's frame: the world's down (0,0,-1) seen through dir */
  float acc[3]={-dir[2],-dir[5],-dir[8]}; memcpy(six+HO_HidSixAxisSensorState_acceleration,acc,12);
  memcpy(six+HO_HidSixAxisSensorState_acceleration+12,w,12);
  memcpy(six+HO_HidSixAxisSensorState_acceleration+24,ang,12);
  memcpy(six+HO_HidSixAxisSensorState_direction,dir,36);
  u32 sattr=1; memcpy(six+HO_HidSixAxisSensorState_attributes,&sattr,4);
  lifo_push(e0+HO_HidNpadInternalState_full_key_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,six,sizeof six,g_samp);
  lifo_push(e0+HO_HidNpadInternalState_joy_dual_left_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,six,sizeof six,g_samp);
  lifo_push(e0+HO_HidNpadInternalState_joy_dual_right_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,six,sizeof six,g_samp);
  lifo_push(eh+HO_HidNpadInternalState_handheld_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,six,sizeof six,g_samp);
  /* player 2's controller lies still (mouse aim is player 1's) */
  { u8 s6[HS_HidSixAxisSensorState]; memset(s6,0,sizeof s6); memcpy(s6,&dt_ns,8); memcpy(s6+8,&g_samp,8);
    if(g_p2_shown){ float down[3]={0,0,-1}, idm[9]={1,0,0, 0,1,0, 0,0,1}; u32 a6=1;
      memcpy(s6+HO_HidSixAxisSensorState_acceleration,down,12); memcpy(s6+HO_HidSixAxisSensorState_direction,idm,36); memcpy(s6+HO_HidSixAxisSensorState_attributes,&a6,4); }
    lifo_push(e1+HO_HidNpadInternalState_full_key_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,s6,sizeof s6,g_samp);
    lifo_push(e1+HO_HidNpadInternalState_joy_dual_left_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,s6,sizeof s6,g_samp);
    lifo_push(e1+HO_HidNpadInternalState_joy_dual_right_six_axis_sensor_lifo,HS_HidSixAxisSensorStateAtomicStorage,s6,sizeof s6,g_samp); }
  /* touch */
  u8 ts[HS_HidTouchScreenState]; memset(ts,0,sizeof ts); memcpy(ts,&g_samp,8);
  if(g_pad.touch){ u32 cnt=1; memcpy(ts+HO_HidTouchScreenState_count,&cnt,4);
    u8* t=ts+HO_HidTouchScreenState_touches; u64 dt=0; memcpy(t,&dt,8); u32 attr2=0, fid=0; memcpy(t+8,&attr2,4); memcpy(t+12,&fid,4);
    u32 xy[4]={(u32)g_pad.tx,(u32)g_pad.ty,20,20}; memcpy(t+16,xy,16); }
  lifo_push(b+HO_HidSharedMemory_touchscreen+HO_HidTouchScreenSharedMemoryFormat_lifo,HS_HidTouchScreenStateAtomicStorage,ts,sizeof ts,g_samp);
  /* keyboard/mouse/debug pad: only bump the counters */
  u8 kb[HS_HidKeyboardState]; memset(kb,0,sizeof kb); memcpy(kb,&g_samp,8);
  lifo_push(b+HO_HidSharedMemory_keyboard,8+HS_HidKeyboardState,kb,sizeof kb,g_samp);
  u8 ms[HS_HidMouseState]; memset(ms,0,sizeof ms); memcpy(ms,&g_samp,8);
  lifo_push(b+HO_HidSharedMemory_mouse,8+HS_HidMouseState,ms,sizeof ms,g_samp);
  u8 dp[HS_HidDebugPadState]; memset(dp,0,sizeof dp); memcpy(dp,&g_samp,8);
  lifo_push(b+HO_HidSharedMemory_debug_pad,8+HS_HidDebugPadState,dp,sizeof dp,g_samp);
}

static int hid_applet_res(SvcObj* o, IpcCtx* c){
  if(c->cmd==0){ out_copy_h(c,h_new(&g_hid_shm->o)); return 0; }
  return stub_ok(o,c); }

static int hid_vibration_list(SvcObj* o, IpcCtx* c){ (void)o; (void)c; return 0; }   /* IActiveVibrationDeviceList: 0 ActivateVibrationDevice */

static u64 g_hold_type=0, g_comm_mode=0, g_handheld_mode=0;

static int hid_disp(SvcObj* o, IpcCtx* c){
  switch(c->cmd){
    case 0: out_obj(c,svcobj_new("IAppletResource",hid_applet_res,0)); return 0;
    case 40: out_copy_h(c,h_new(&kevent_new("xpad id",0)->o)); return 0;         /* AcquireXpadIdEventHandle */
    case 55: case 59: out64(c,0); return 0;                                        /* GetXpadIds: none */
    case 58: case 62: out_copy_h(c,h_new(&kshmem_new(0x1000,"hid lifo")->o)); return 0;
    case 68: case 82: out8(c,1); return 0;                                         /* IsSixAxisSensorFusionEnabled / AtRest */
    case 69: case 70: case 71: case 72: case 73: case 74: case 75: case 76: case 77: case 78: case 79: case 80: case 81: case 83: case 84: case 85: case 86: case 87: case 88: case 89:
      if(c->cmd==71||c->cmd==73||c->cmd==79||c->cmd==84||c->cmd==86||c->cmd==88){ out32(c,0); out32(c,0); } return 0;
    case 100: g_style_supported=in32(c,0); no1_setup(); return 0;                  /* SetSupportedNpadStyleSet */
    case 101: out32(c,g_style_supported); return 0;
    case 106: { u32 id=in32(c,0); int i= id==0x20? 8 : id==0x10? 9 : (int)(id&7);
      if(!g_style_ev[i]){ g_style_ev[i]=kevent_new("npad style",0); kobj_ref(&g_style_ev[i]->o); }
      /* signaled each time it's handed out, like the console: Pikmin 3 Deluxe fetches these again after the
         controller applet (Mission, Side Stories) and waits for them before going on (koppile) */
      kevent_signal(g_style_ev[i]);
      LOG("hid: style-set update event for npad %x\n",id);
      out_copy_h(c,h_new(&g_style_ev[i]->o)); return 0; }
    case 108: { u32 id=in32(c,0); u64 led= id<8? (1ull<<id) : 0; out64(c,led); return 0; }   /* GetPlayerLedPattern */
    case 120: { u64 ht=in64(c,8); int changed= ht!=g_hold_type; g_hold_type=ht;   /* SetNpadJoyHoldType */
      /* a new hold type re-registers the controllers and signals each npad's style-set update event. setting the
         same one again changes nothing: Pikmin 3 Deluxe sets it on every controller switch, and a signal there
         made its controller monitor open the Controller Support applet each time (koppile) */
      LOG("hid: Joy-Con hold type %llu%s\n",(unsigned long long)ht,changed?" (changed)":"");
      if(changed) for(int i=0;i<10;i++) if(g_style_ev[i]) kevent_signal(g_style_ev[i]);
      return 0; }
    case 121: out64(c,g_hold_type); return 0;                                      /* GetNpadJoyHoldType */
    case 127: g_handheld_mode=in64(c,8); return 0;
    case 128: out64(c,g_handheld_mode); return 0;                                  /* GetNpadHandheldActivationMode */
    case 129: out32(c,0); return 0;                                                /* GetNpadFullKeyGripColor... */
    case 133: case 134: case 135: case 136: case 137: case 138: out8(c,0); return 0;
    case 200: { u32 h=in32(c,0); u32 dev=(h>>16)&0xFF; out32(c,1); out32(c,dev==0? 1 : 2); return 0; }  /* GetVibrationDeviceInfo: LRA, left/right */
    case 201: { /* SendVibrationValue: handle, then low amplitude, low frequency, high amplitude, high frequency (Koppile: to the pads) */
      u32 h=in32(c,0); float v[4]; for(int i=0;i<4;i++){ u32 w=in32(c,4+i*4); memcpy(&v[i],&w,4); } extern void hid_rumble(u32,const float*); hid_rumble(h,v); return 0; }
    case 206: { u64 ha,hs,va,vs; buf_in(c,0,&ha,&hs); buf_in(c,1,&va,&vs); extern void hid_rumble(u32,const float*); if(ha && va) for(u64 i=0;i<hs/4 && i<vs/16;i++){ u32 h; float v[4]; memcpy(&h,GP(ha+i*4),4); memcpy(v,GP(va+i*16),16); hid_rumble(h,v); } return 0; }
    case 202: { float v[4]={0.f,160.f,0.f,320.f}; outbytes(c,v,16); return 0; }  /* GetActualVibrationValue */
    case 203: out_obj(c,svcobj_new("IActiveVibrationDeviceList",hid_vibration_list,0)); return 0;
    case 205: case 211: out8(c, getenv("SWR_NO_VIBRATION")? 0 : 1); return 0;     /* IsVibrationPermitted / Mounted */
    case 208: out32(c,0); return 0;
    case 400: out8(c,0); return 0;                                                 /* IsUsbFullKeyControllerEnabled */
    case 1000: g_comm_mode=in64(c,8); return 0;
    case 1001: out64(c,g_comm_mode); return 0;
    case 1003: out8(c,0); return 0;
    case 102: case 103: case 104: case 107: case 109: case 122: case 123: case 124: case 125: case 126: case 130: case 131: case 132:
    case 204: case 207: case 209: case 210: case 212:
    case 1002: case 1004:
    case 300: case 301: case 302: case 303: case 304: case 305: case 306: case 307: case 308: case 309: case 310: case 311: case 312: case 313: case 314: case 315: case 316: case 317:
    case 60: case 61: case 63: case 64: case 65: case 66: case 67: case 91:
    case 1: case 11: case 21: case 31: case 32: case 51: case 56: return 0;
  }
  return stub_ok(o,c); }

static SvcObj* new_hid(void){ return svcobj_new("hid",hid_disp,0); }

static int hidsys_disp(SvcObj* o, IpcCtx* c){ (void)o; (void)c; return 0; }

static SvcObj* new_hidsys(void){ return svcobj_new("hid:sys",hidsys_disp,0); }

/* No1 is one controller so it gets exactly one style bit: a pro controller if the game takes it, if not dual
   joycons. two bits at once (FullKey|JoyDual) never happens on hw and nn::hid::GetVibrationDeviceHandles aborts on
   it (kirby and the forgotten land at boot) */
static u32 npad_style(u8* b, int idx){ u32 s; memcpy(&s,b+HO_HidSharedMemory_npad+idx*HS_HidNpadSharedMemoryEntry+HO_HidNpadInternalState_style_set,4); return s; }
/* a controller on npad idx, styled for what the game takes. its style-set update event fires only when the style
   really changes (plugged in, removed, or a different style): Pikmin 3 Deluxe reopens the Controller Support applet
   on every signal (docs/research.md, "Controllers") */
static void pad_attach(u8* b, int idx){ u32 old=npad_style(b,idx);
  if((g_style_supported&1) || !(g_style_supported&(1u<<2))) npad_setup(b,idx,1u<<0,1u<<0);   /* FullKey, device: Pro Controller */
  else npad_setup(b,idx,1u<<2,(1u<<4)|(1u<<5));                                               /* JoyDual, devices: left + right Joy-Con */
  if(npad_style(b,idx)!=old && g_style_ev[idx]) kevent_signal(g_style_ev[idx]); }
static void pad_detach(u8* b, int idx){ u8* e=b+HO_HidSharedMemory_npad+idx*HS_HidNpadSharedMemoryEntry; u32 old=npad_style(b,idx), z=0; u64 z8=0;
  memcpy(e+HO_HidNpadInternalState_style_set,&z,4); memcpy(e+HO_HidNpadInternalState_device_type,&z,4); memcpy(e+HO_HidNpadInternalState_system_properties,&z8,8);
  if(old && g_style_ev[idx]) kevent_signal(g_style_ev[idx]); }
static void no1_setup(void){ if(!g_hid_shm) return; u8* b=kshmem_ptr(g_hid_shm); pad_attach(b,0); if(g_p2_shown) pad_attach(b,1); }
/* No2 follows player 2's device: attached when it's plugged in (or faked), detached when it's removed */
static void no2_update(u8* b){
  int fake=g_pad2_fake; if(fake<0){ g_pad2_fake=fake=getenv("SWR_FAKE_PAD2")!=NULL; if(fake) LOG("hid: SWR_FAKE_PAD2: a second controller is connected on No2 (idle)\n"); }
  int want= g_pad2_on || fake;
  if(want==g_p2_shown) return;
  if(want) pad_attach(b,1); else pad_detach(b,1);
  g_p2_shown=want; LOG("hid: player 2 controller %s (npad No2)\n",want?"connected":"removed"); }
/* players with a controller right now: No1 always, No2 when attached (the controller applet answers this) */
int hid_players(void){ return 1+(g_p2_shown?1:0); }

void svc_hid_init(void){
  g_hid_shm=kshmem_new(0x40000,"hid"); kobj_ref(&g_hid_shm->o);
  u8* b=kshmem_ptr(g_hid_shm);
  no1_setup();
  npad_setup(b,8,1u<<1,(1u<<2)|(1u<<3));              /* Handheld */
  hid_update(); hid_update();
  svc_register("hid",new_hid); svc_register("hid:sys",new_hidsys);
}
