/* Koppile: the log written off the thread that logs. Part of Koppile (AGPL-3.0).

   plat.c's logf_ wrote and flushed every line itself. On a spinning drive a flush sometimes takes 100-250 ms, and the
   GPU thread logs its stats now and then: the game waited on the disk (docs/progress.md, 2026-12-02). Here a line goes
   into memory and a low-priority thread writes it a moment later. An error or the shutdown line (klog_sync) writes
   everything at once on the calling thread, so a crash log is complete. SWR_SYNC_LOG=1: written by the caller as before. */
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>

#define KB_CAP (1u << 20)
static char* g_kbuf[2];
static u32 g_klen, g_kcur;
static u32 g_kdrop;                     /* lines dropped because the buffer was full (the disk that far behind) */
static FILE* g_kf;
static CRITICAL_SECTION g_kfile, g_kbl; /* the file, then the buffers: always in that order */
static HANDLE g_kev;
static int g_kon = -1;

/* the waiting lines go out (the caller holds g_kfile) */
static void kwrite(void) {
  EnterCriticalSection(&g_kbl);
  u32 n = g_klen, d = g_kdrop; char* b = g_kbuf[g_kcur];
  g_kcur ^= 1; g_klen = 0; g_kdrop = 0;
  LeaveCriticalSection(&g_kbl);
  if (!g_kf) return;
  if (n) fwrite(b, 1, n, g_kf);
  if (d) fprintf(g_kf, "[log] %u lines dropped here: the disk was behind\n", d);
  if (n || d) fflush(g_kf);
}
static DWORD WINAPI kthread(void* p) {
  (void)p;
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  for (;;) {
    WaitForSingleObject(g_kev, 250);
    EnterCriticalSection(&g_kfile); kwrite(); LeaveCriticalSection(&g_kfile);
  }
  return 0;
}

/* from logf_, under its lock: 1 = taken (the caller writes nothing) */
int klog_put(FILE* f, const char* tb, const char* buf) {
  if (g_kon < 0) {
    const char* e = getenv("SWR_SYNC_LOG");
    g_kon = 0;
    if (!(e && *e && *e != '0')) {
      g_kbuf[0] = malloc(KB_CAP); g_kbuf[1] = malloc(KB_CAP);
      InitializeCriticalSection(&g_kfile); InitializeCriticalSection(&g_kbl);
      g_kev = CreateEventA(NULL, FALSE, FALSE, NULL);
      HANDLE t = g_kbuf[0] && g_kbuf[1] && g_kev ? CreateThread(NULL, 64u << 10, kthread, NULL, 0, NULL) : NULL;
      if (t) { CloseHandle(t); g_kon = 1; }
    }
  }
  if (!g_kon) return 0;
  size_t a = strlen(tb), b = strlen(buf);
  EnterCriticalSection(&g_kbl);
  g_kf = f;
  if (g_klen + a + b <= KB_CAP) {
    memcpy(g_kbuf[g_kcur] + g_klen, tb, a); memcpy(g_kbuf[g_kcur] + g_klen + a, buf, b);
    g_klen += (u32)(a + b);
  } else g_kdrop++;
  LeaveCriticalSection(&g_kbl);
  SetEvent(g_kev);
  return 1;
}
/* everything logged so far, written now (after an error or the shutdown line, outside logf_'s lock) */
void klog_sync(void) {
  if (g_kon != 1) return;
  EnterCriticalSection(&g_kfile); kwrite(); LeaveCriticalSection(&g_kfile);
}
#else
int klog_put(FILE* f, const char* tb, const char* buf) { (void)f; (void)tb; (void)buf; return 0; }
void klog_sync(void) {}
#endif
