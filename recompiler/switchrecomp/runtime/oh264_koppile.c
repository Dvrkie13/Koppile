/* Koppile: OpenH264 from Cisco's prebuilt DLL, loaded at run time. host1x.c (NVDEC H.264 jobs) calls
   WelsCreateDecoder / WelsDestroyDecoder; these forward to openh264-2.4.1-win64.dll next to the exe, which
   tools/fetch_openh264.py downloads from Cisco and checks. Nothing of OpenH264 is built or linked into Koppile.
   Without the DLL WelsCreateDecoder fails, host1x logs it once and movies stay black (the game can skip them).
   OpenH264 Video Codec provided by Cisco Systems, Inc.
   Part of Koppile (AGPL-3.0). */
#include "rt.h"
#include <windows.h>
#include <string.h>
#include "wels/codec_api.h"

#define OH264_DLL "openh264-2.4.1-win64.dll"   /* matches the headers in oh264/include (2.4.1) */

typedef long (*PFN_Create)(ISVCDecoder**);
typedef void (*PFN_Destroy)(ISVCDecoder*);
static PFN_Create g_create; static PFN_Destroy g_destroy; static int g_tried;

static void oh264_load(void){
  if(g_tried) return; g_tried=1;
  extern char g_exedir[];
  char p[1400]; snprintf(p,sizeof p,"%s%s",g_exedir,OH264_DLL);
  HMODULE h=LoadLibraryExA(p,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
  if(!h){ LOG("video: %s not found next to the exe: movies are skipped (run tools/fetch_openh264.py to get Cisco's decoder)\n",OH264_DLL); return; }
  g_create=(PFN_Create)GetProcAddress(h,"WelsCreateDecoder"); g_destroy=(PFN_Destroy)GetProcAddress(h,"WelsDestroyDecoder");
  if(!g_create || !g_destroy){ g_create=NULL; g_destroy=NULL; LOG("video: %s has no decoder entry points: movies are skipped\n",OH264_DLL); return; }
  LOG("video: OpenH264 Video Codec provided by Cisco Systems, Inc. (%s)\n",OH264_DLL); }

/* a movie is playing while frames are being decoded: the game keeps its decoder alive after a movie ends, so the
   decoder's frame calls are stamped (perf_koppile.c: the overlay's target is 30 then). The decoder's vtable pointer
   is pointed at a copy of the DLL's own table with the two frame calls wrapped, and put back before it's destroyed */
extern volatile unsigned long long g_kmovie_ms;
#define VT_N 32   /* the C table's 11 entries, then the destructor and anything after: copied as they are */
static void* g_vt[VT_N]; static const ISVCDecoderVtbl* g_vt_dll; static PFN_Create g_vt_for;
static DECODING_STATE (*g_nodelay)(ISVCDecoder*, const unsigned char*, const int, unsigned char**, SBufferInfo*);
static DECODING_STATE (*g_frame2)(ISVCDecoder*, const unsigned char*, const int, unsigned char**, SBufferInfo*);
static DECODING_STATE w_nodelay(ISVCDecoder* d, const unsigned char* s, const int n, unsigned char** o, SBufferInfo* i){ g_kmovie_ms=GetTickCount64(); return g_nodelay(d,s,n,o,i); }
static DECODING_STATE w_frame2(ISVCDecoder* d, const unsigned char* s, const int n, unsigned char** o, SBufferInfo* i){ g_kmovie_ms=GetTickCount64(); return g_frame2(d,s,n,o,i); }
long WelsCreateDecoder(ISVCDecoder** pp){
  oh264_load(); if(!g_create){ if(pp) *pp=NULL; return 1; }
  long r=g_create(pp); if(r || !pp || !*pp) return r;
  const ISVCDecoderVtbl* vt=**pp;
  if(g_vt_for!=g_create || g_vt_dll!=vt){   /* one table for every decoder of the DLL */
    memcpy(g_vt,vt,sizeof g_vt); g_nodelay=vt->DecodeFrameNoDelay; g_frame2=vt->DecodeFrame2;
    ((ISVCDecoderVtbl*)g_vt)->DecodeFrameNoDelay=w_nodelay; ((ISVCDecoderVtbl*)g_vt)->DecodeFrame2=w_frame2;
    g_vt_dll=vt; g_vt_for=g_create; }
  **pp=(const ISVCDecoderVtbl*)g_vt; return r; }

void WelsDestroyDecoder(ISVCDecoder* d){ if(g_destroy && d){ if(*d==(const ISVCDecoderVtbl*)g_vt) *d=g_vt_dll; g_destroy(d); } }
