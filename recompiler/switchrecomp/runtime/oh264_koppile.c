/* Koppile: OpenH264 from Cisco's prebuilt DLL, loaded at run time. host1x.c (NVDEC H.264 jobs) calls
   WelsCreateDecoder / WelsDestroyDecoder; these forward to openh264-2.4.1-win64.dll next to the exe, which
   tools/fetch_openh264.py downloads from Cisco and checks. Nothing of OpenH264 is built or linked into Koppile.
   Without the DLL WelsCreateDecoder fails, host1x logs it once and movies stay black (the game can skip them).
   OpenH264 Video Codec provided by Cisco Systems, Inc.
   Part of Koppile (AGPL-3.0). */
#include "rt.h"
#include <windows.h>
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

long WelsCreateDecoder(ISVCDecoder** pp){
  oh264_load(); if(!g_create){ if(pp) *pp=NULL; return 1; }
  return g_create(pp); }

void WelsDestroyDecoder(ISVCDecoder* d){ if(g_destroy && d) g_destroy(d); }
