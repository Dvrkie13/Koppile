/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* aarch32 (A32) helpers for the generated C of 32-bit games (koppile: pikmin 3 deluxe is a 32-bit program).
   register mapping is the architectural one: r0-r14 are the low 32 bits of x0-x14, S/D/Q overlay v0-v15
   (S2n/S2n+1 = low/high half of D n, D2n/D2n+1 = halves of Q n = v[n]). the fpscr condition flags live in
   fpsr bits 31-28 (unused by aarch64), the Q and GE flags in a32_q / a32_ge */
#ifndef SWR_A32_H
#define SWR_A32_H
#include "cpu.h"
extern void (*swr_khook)(CPU*);   /* Koppile: called when a named tuning value is built (frames_koppile.c), or NULL */
extern u32 swr_kimm[];   /* Koppile: XOR word per instruction of main for the immediates a patch group may change
                            (module.c; set by patch_koppile.c from "imm" lines). all zero = the game's own values */
SWR_INLINE float a32_kf(u32 b){ float f; memcpy(&f,&b,4); return f; }
#include <math.h>
#include <string.h>

#define A32R(n) ((u32)c->x[n])

/* ---- shifts by register (amount = bottom byte), with and without carry-out ---- */
SWR_INLINE u32 a32_lsl(u32 v, u32 s){ s&=255; return s<32? v<<s : 0; }
SWR_INLINE u32 a32_lsr(u32 v, u32 s){ s&=255; return s<32? v>>s : 0; }
SWR_INLINE u32 a32_asr(u32 v, u32 s){ s&=255; return (u32)((i32)v>>(s<32? s : 31)); }
SWR_INLINE u32 a32_ror(u32 v, u32 s){ s&=31; return s? (v>>s)|(v<<(32-s)) : v; }
SWR_INLINE u32 a32_lsl_c(CPU* c, u32 v, u32 s){ s&=255; if(!s) return v; if(s<32){ c->cf=(v>>(32-s))&1; return v<<s; }
  c->cf= s==32? v&1 : 0; return 0; }
SWR_INLINE u32 a32_lsr_c(CPU* c, u32 v, u32 s){ s&=255; if(!s) return v; if(s<32){ c->cf=(v>>(s-1))&1; return v>>s; }
  c->cf= s==32? v>>31 : 0; return 0; }
SWR_INLINE u32 a32_asr_c(CPU* c, u32 v, u32 s){ s&=255; if(!s) return v; if(s<32){ c->cf=(v>>(s-1))&1; return (u32)((i32)v>>s); }
  c->cf=v>>31; return (u32)((i32)v>>31); }
SWR_INLINE u32 a32_ror_c(CPU* c, u32 v, u32 s){ s&=255; if(!s) return v; s&=31; if(!s){ c->cf=v>>31; return v; }
  u32 r=(v>>s)|(v<<(32-s)); c->cf=r>>31; return r; }

/* ---- misc data processing ---- */
SWR_INLINE u32 a32_clz(u32 v){ return v? (u32)__builtin_clz(v) : 32; }
SWR_INLINE u32 a32_rbit(u32 v){ v=((v>>1)&0x55555555u)|((v&0x55555555u)<<1); v=((v>>2)&0x33333333u)|((v&0x33333333u)<<2);
  v=((v>>4)&0x0F0F0F0Fu)|((v&0x0F0F0F0Fu)<<4); return __builtin_bswap32(v); }
SWR_INLINE u32 a32_rev16(u32 v){ return ((v>>8)&0x00FF00FFu)|((v&0x00FF00FFu)<<8); }
SWR_INLINE u32 a32_revsh(u32 v){ return (u32)(i32)(i16)(((v>>8)&0xFF)|((v&0xFF)<<8)); }
SWR_INLINE u32 a32_sdiv(u32 a, u32 b){ if(!b) return 0; if(a==0x80000000u && b==0xFFFFFFFFu) return a; return (u32)((i32)a/(i32)b); }
SWR_INLINE u32 a32_udiv(u32 a, u32 b){ return b? a/b : 0; }
SWR_INLINE u32 a32_ssat(CPU* c, i64 v, u32 n){ i64 hi=((i64)1<<(n-1))-1, lo=-((i64)1<<(n-1));
  if(v>hi){ c->a32_q=1; return (u32)hi; } if(v<lo){ c->a32_q=1; return (u32)lo; } return (u32)v; }
SWR_INLINE u32 a32_usat(CPU* c, i64 v, u32 n){ i64 hi=((i64)1<<n)-1;
  if(v>hi){ c->a32_q=1; return (u32)hi; } if(v<0){ c->a32_q=1; return 0; } return (u32)v; }
SWR_INLINE u32 a32_qadd(CPU* c, u32 a, u32 b){ return a32_ssat(c,(i64)(i32)a+(i64)(i32)b,32); }
SWR_INLINE u32 a32_qsub(CPU* c, u32 a, u32 b){ return a32_ssat(c,(i64)(i32)a-(i64)(i32)b,32); }
SWR_INLINE u32 a32_sel(CPU* c, u32 a, u32 b){ u32 r=0; for(int i=0;i<4;i++) r|=(((c->a32_ge>>i)&1? a : b)&(0xFFu<<(i*8))); return r; }
SWR_INLINE u32 a32_ubfx(u32 v, u32 lsb, u32 w){ return w>=32? v : (v>>lsb)&((1u<<w)-1); }
SWR_INLINE u32 a32_sbfx(u32 v, u32 lsb, u32 w){ return (u32)(((i32)(v<<(32-lsb-w)))>>(32-w)); }
SWR_INLINE u32 a32_bfi(u32 d, u32 s, u32 lsb, u32 msb){ u32 m=(msb-lsb+1>=32? 0xFFFFFFFFu : ((1u<<(msb-lsb+1))-1))<<lsb;
  return (d&~m)|((s<<lsb)&m); }
SWR_INLINE u32 a32_usad8(u32 a, u32 b){ u32 r=0; for(int i=0;i<32;i+=8){ i32 d=(i32)((a>>i)&255)-(i32)((b>>i)&255); r+= d<0? -d : d; } return r; }

SWR_INLINE u32 a32_crc_(u32 crc, u32 v, u32 bytes, u32 poly){
  for(u32 i=0;i<bytes*8;i++){ u32 b=(crc^(v>>i))&1; crc=(crc>>1)^(b? poly : 0); } return crc; }
SWR_INLINE u32 a32_crc32(u32 crc, u32 v, u32 bytes){ return a32_crc_(crc,v,bytes,0xEDB88320u); }
SWR_INLINE u32 a32_crc32c(u32 crc, u32 v, u32 bytes){ return a32_crc_(crc,v,bytes,0x82F63B78u); }

/* ---- status registers ---- */
SWR_INLINE u32 a32_get_apsr(const CPU* c){ return get_nzcv(c)|(c->a32_q<<27)|((c->a32_ge&15)<<16)|0x10; }
SWR_INLINE void a32_set_apsr(CPU* c, u32 v, u32 mask){
  if(mask&8){ set_nzcv(c,v>>28); c->a32_q=(v>>27)&1; } if(mask&4) c->a32_ge=(v>>16)&15; }

/* ---- VFP ---- */
SWR_INLINE u32 a32_fpscr(const CPU* c){ return (c->fpsr&0xF000009Fu)|(c->fpcr&0x07FF9F00u); }
SWR_INLINE void a32_set_fpscr(CPU* c, u32 v){
  u32 old=c->fpcr; c->fpsr=v&0xF000009Fu; c->fpcr=v&0x07FF9F00u; if(c->fpcr!=old && c->rt->fpcr_changed) c->rt->fpcr_changed(c); }
SWR_INLINE void a32_fcmp(CPU* c, f64 a, f64 b){
  u32 f= (a!=a||b!=b)? 3 : a==b? 6 : a<b? 8 : 2; c->fpsr=(c->fpsr&0x0FFFFFFFu)|(f<<28); }
/* advanced simd float ops always use the "standard fpscr": denormal inputs and results flush to zero, nans come out
   as the default nan, whatever fpscr says. fzi flushes an input, fzo a result */
SWR_INLINE f32 a32_fzi(f32 x){ u32 b; memcpy(&b,&x,4); if(!(b&0x7F800000u) && (b&0x7FFFFFu)){ b&=0x80000000u; memcpy(&x,&b,4); } return x; }
SWR_INLINE f32 a32_fzo(f32 x){ u32 b; memcpy(&b,&x,4);
  if((b&0x7F800000u)==0x7F800000u){ if(b&0x7FFFFFu) b=0x7FC00000u; } else if(!(b&0x7F800000u)) b&=0x80000000u;
  memcpy(&x,&b,4); return x; }
/* vrecpe / vrsqrte .f32: the architecture's 8-bit estimates (RecipEstimate / RecipSqrtEstimate), standard fpscr */
SWR_INLINE f32 a32_recpe(f32 x){ u32 b; memcpy(&b,&x,4); u32 s=b&0x80000000u, e=(b>>23)&255, fr=b&0x7FFFFF, r;
  if(e==255) r= fr? 0x7FC00000u : s;
  else if(!e) r=s|0x7F800000u;
  else if(e>=253) r=s;
  else { u32 a=((256|(fr>>15))*2)+1, q=(1u<<19)/a, est=(q+1)>>1; r=s|((253-e)<<23)|((est&255)<<15); }
  f32 f; memcpy(&f,&r,4); return f; }
SWR_INLINE f32 a32_rsqrte(f32 x){ u32 b; memcpy(&b,&x,4); u32 s=b&0x80000000u, e=(b>>23)&255, fr=b&0x7FFFFF, r;
  if(e==255) r= fr? 0x7FC00000u : s? 0x7FC00000u : 0;
  else if(!e) r=s|0x7F800000u;
  else if(s) r=0x7FC00000u;
  else { u32 a= (e&1)? (128|(fr>>16)) : (256|(fr>>15));
    if(a<256) a=a*2+1; else { a=(a>>1)<<1; a=(a+1)*2; }
    u32 bb=512; while((u64)a*(bb+1)*(bb+1) < (1ull<<28)) bb++;
    u32 est=(bb+1)>>1; r=((380-e)/2)<<23|((est&255)<<15); }
  f32 f; memcpy(&f,&r,4); return f; }
SWR_INLINE i64 a32_clamp(i64 v, i64 lo, i64 hi){ return v<lo? lo : v>hi? hi : v; }   /* the saturating neon forms */
/* vshl / vrshl by register (neon): shift by the signed bottom byte of the other operand, right when negative */
SWR_INLINE u64 a32_shl_u(u64 v, i64 s, int bits){ if(s>=bits || s<=-bits) return 0; return s>=0? v<<s : v>>(-s); }
SWR_INLINE i64 a32_shl_s(i64 v, i64 s, int bits){ if(s>=bits) return 0; if(s<=-bits) return v<0? -1 : 0; return s>=0? (i64)((u64)v<<s) : v>>(-s); }
SWR_INLINE u64 a32_rshl_u(u64 v, i64 s, int bits){ if(s>=0) return a32_shl_u(v,s,bits); if(s<-bits) return 0;
  return (u64)(((unsigned __int128)v+((unsigned __int128)1<<(-s-1)))>>(-s)); }
SWR_INLINE i64 a32_rshl_s(i64 v, i64 s, int bits){ if(s>=0) return a32_shl_s(v,s,bits); if(s<-bits) return 0;
  return (i64)(((__int128)v+((__int128)1<<(-s-1)))>>(-s)); }
/* vmax/vmin.f32 (neon): a nan in either input gives nan, unlike fmaxf */
SWR_INLINE f32 a32_fmax(f32 a, f32 b){ if(a!=a||b!=b) return a+b; if(a==0 && b==0) return signbit(a)&&signbit(b)? a : 0.0f; return a>b? a : b; }
SWR_INLINE f32 a32_fmin(f32 a, f32 b){ if(a!=a||b!=b) return a+b; if(a==0 && b==0) return signbit(a)||signbit(b)? -0.0f : 0.0f; return a<b? a : b; }
SWR_INLINE i32 a32_f2s(f64 v){ if(v!=v) return 0; if(v>=2147483647.0) return 2147483647; if(v<=-2147483648.0) return (i32)0x80000000u; return (i32)v; }
SWR_INLINE u32 a32_f2u(f64 v){ if(v!=v||v<=0) return 0; if(v>=4294967295.0) return 0xFFFFFFFFu; return (u32)v; }
SWR_INLINE i32 a32_f2s_r(f64 v){ return a32_f2s(nearbyint(v)); }
SWR_INLINE u32 a32_f2u_r(f64 v){ return a32_f2u(nearbyint(v)); }
SWR_INLINE f32 a32_h2f(u16 h){ u32 s=(u32)(h>>15)<<31, e=(h>>10)&31, m=h&1023, r;
  if(e==31) r=s|0x7F800000u|(m<<13);
  else if(e) r=s|((e+112)<<23)|(m<<13);
  else if(!m) r=s;
  else { e=113; while(!(m&1024)){ m<<=1; e--; } r=s|(e<<23)|((m&1023)<<13); }
  f32 f; memcpy(&f,&r,4); return f; }
SWR_INLINE u16 a32_f2h(f32 f){ u32 x; memcpy(&x,&f,4); u32 s=(x>>16)&0x8000, e=(x>>23)&255, m=x&0x7FFFFF;
  if(e==255) return (u16)(s|0x7C00|(m? 0x200|(m>>13) : 0));
  i32 ne=(i32)e-112; if(ne>=31) return (u16)(s|0x7C00);
  if(ne<=0){ if(ne<-10) return (u16)s; m|=0x800000; u32 sh=(u32)(14-ne); u32 r=m>>sh, rem=m&((1u<<sh)-1), half=1u<<(sh-1);
    if(rem>half||(rem==half&&(r&1))) r++; return (u16)(s|r); }
  u32 r=((u32)ne<<10)|(m>>13), rem=m&0x1FFF; if(rem>0x1000||(rem==0x1000&&(r&1))) r++; return (u16)(s|r); }
#endif
