// Copyright (c) 2026 Koppile contributors (MIT).
// fsp-srv: the game's file system service.
//   - RomFS: OpenDataStorageByCurrentProcess returns an IStorage over the RomFS image laid out from the dump's romfs/
//     folder (romfs_build.c). The image is never written: header and tables come from memory, file data straight from
//     each file.
//   - Save data and the SD card: IFileSystems over host folders in the sandbox (build/sandbox/engine/...), never the
//     player's real saves.
// Command numbers and argument layouts are the public fsp-srv interface (switchbrew-level facts).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "ipc.h"
#include "romfs_build.h"

const char *g_romfs_dir;                    // main.c: the dump's romfs folder
const char *g_sandbox_dir;                  // main.c: the sandbox root for saves
const char *g_user_save_dir;                // main.c (--game): the old build's folder for the account save

#define FS_PATH_NOT_FOUND   0x202u
#define FS_PATH_EXISTS      0x402u
#define FS_TARGET_LOCKED    0xE02u
#define FS_DIR_NOT_EMPTY    0x1002u
#define FS_OUT_OF_RANGE     0x2EE202u       // (offset out of range)

// ---------------------------------------------------------------- the RomFS image
static RomfsLayout g_rl;
static HANDLE *g_rl_h;                       // one host handle per file, opened on first read
static INIT_ONCE g_rl_once = INIT_ONCE_STATIC_INIT;
static int g_rl_ok;

static BOOL CALLBACK rl_init(PINIT_ONCE o, PVOID p, PVOID *ctx) {
    (void)o, (void)p, (void)ctx;
    char why[512] = {0};
    DWORD t = GetTickCount();
    if (!g_romfs_dir || !romfs_layout(g_romfs_dir, &g_rl, why, sizeof why)) {
        LOG("[fs] RomFS: %s\n", g_romfs_dir ? why : "no romfs folder");
        return TRUE;
    }
    g_rl_h = calloc((size_t)g_rl.nfiles, sizeof *g_rl_h);
    g_rl_ok = 1;
    LOG("[fs] RomFS image from %s: %d files, %llu bytes (%lu ms)\n", g_romfs_dir, g_rl.nfiles,
        (unsigned long long)g_rl.size, GetTickCount() - t);
    return TRUE;
}

static DWORD WINAPI rl_thread(void *p) { (void)p; InitOnceExecuteOnce(&g_rl_once, rl_init, NULL, NULL); return 0; }
// main.c, at start: lay out the RomFS on its own thread (a cold-disk scan takes seconds); the first open waits for it
void fs_start(void) {
    HANDLE h = CreateThread(NULL, 0, rl_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static HANDLE rl_handle(int i) {
    HANDLE h = (HANDLE)InterlockedCompareExchangePointer((PVOID *)&g_rl_h[i], NULL, NULL);
    if (h) return h;
    h = CreateFileA(g_rl.files[i].path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { LOG("[fs] can't open %s\n", g_rl.files[i].path); return NULL; }
    HANDLE prev = InterlockedCompareExchangePointer((PVOID *)&g_rl_h[i], h, NULL);
    if (prev) { CloseHandle(h); return prev; }
    return h;
}

static int read_at(HANDLE h, uint64_t off, uint8_t *dst, uint32_t n) {
    while (n) {
        OVERLAPPED ov = {0};
        ov.Offset = (DWORD)off, ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        if (!ReadFile(h, dst, n, &got, &ov) || !got) return -1;
        off += got, dst += got, n -= got;
    }
    return 0;
}

// copies image bytes [off, off+n) to dst
static void rl_read(uint64_t off, uint8_t *dst, uint32_t n) {
    memset(dst, 0, n);
    uint64_t end = off + n;
    if (off < ROMFS_DATA_START) {
        uint64_t k = end < ROMFS_DATA_START ? end : ROMFS_DATA_START;
        memcpy(dst, g_rl.header + off, (size_t)(k - off));
    }
    uint64_t t0 = g_rl.tables_off, t1 = t0 + g_rl.tables_size;
    if (end > t0 && off < t1) {
        uint64_t a = off > t0 ? off : t0, b = end < t1 ? end : t1;
        memcpy(dst + (a - off), g_rl.tables + (a - t0), (size_t)(b - a));
    }
    // file data: the first file ending after off (files are sorted by start)
    int lo = 0, hi = g_rl.nfiles;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (g_rl.files[m].start + g_rl.files[m].size <= off) lo = m + 1; else hi = m;
    }
    for (int i = lo; i < g_rl.nfiles && g_rl.files[i].start < end; i++) {
        const RomfsLayoutFile *f = &g_rl.files[i];
        uint64_t a = off > f->start ? off : f->start, b = end < f->start + f->size ? end : f->start + f->size;
        if (b <= a) continue;
        if (a == f->start) ach_romfs_file(f->path);
        HANDLE h = rl_handle(i);
        if (!h || read_at(h, a - f->start, dst + (a - off), (uint32_t)(b - a)))
            LOG("[fs] RomFS read failed in %s\n", f->path);
    }
}

static void storage_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 0: {                                               // Read(s64 offset, s64 size; B buffer)
        uint64_t off = ipc_in64(x, 0), size = ipc_in64(x, 8);
        if (!x->nb) { x->result = FS_OUT_OF_RANGE; return; }
        if (size > x->b[0].size) size = x->b[0].size;
        if (off > g_rl.size) { x->result = FS_OUT_OF_RANGE; return; }
        rl_read(off, rt_mem + x->b[0].addr, (uint32_t)size);
        return;
    }
    case 1: x->result = 0x313802u; return;                  // Write: the RomFS is read-only
    case 2: return;                                         // Flush
    case 4: ipc_out64(x, g_rl.size); return;                // GetSize
    default: x->unhandled = 1;
    }
}
static const Interface storage_iface = {"fsp-srv IStorage (RomFS)", storage_dispatch};

// ---------------------------------------------------------------- host-folder file systems
typedef struct { char root[MAX_PATH]; } HostFs;
typedef struct { HANDLE h; uint32_t mode; } HostFile;
typedef struct { char path[MAX_PATH]; uint32_t mode; HANDLE find; WIN32_FIND_DATAA fd; int done, have; } HostDir;

static void mkdirs(const char *path) {
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 3; *s; s++)
        if (*s == '\\' || *s == '/') { char c = *s; *s = 0; CreateDirectoryA(p, NULL); *s = c; }
    CreateDirectoryA(p, NULL);
}

static HostFs *hostfs_new(const char *sub) {
    HostFs *f = calloc(1, sizeof *f);
    snprintf(f->root, sizeof f->root, "%s\\%s", g_sandbox_dir ? g_sandbox_dir : "build\\sandbox\\engine", sub);
    mkdirs(f->root);
    return f;
}

// the guest path from X descriptor k into a host path under root; 0 = refused
static int host_path(IpcCtx *x, int k, char *out, size_t n) {
    if (k >= x->nx) return 0;
    char g[0x302] = {0};
    uint32_t len = x->x[k].size < 0x301 ? x->x[k].size : 0x301;
    memcpy(g, rt_mem + x->x[k].addr, len);
    g[0x301] = 0;
    const char *p = g;
    if (strchr(p, ':')) p = strchr(p, ':') + 1;             // "save:/x" style mount prefixes
    if (strstr(p, "..")) return 0;
    snprintf(out, n, "%s%s%s", ((HostFs *)x->state)->root, *p == '/' ? "" : "\\", p);
    for (char *s = out; *s; s++) if (*s == '/') *s = '\\';
    size_t l = strlen(out);
    while (l > 3 && out[l - 1] == '\\') out[--l] = 0;
    return 1;
}

static uint32_t win_err(void) {
    DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return FS_PATH_NOT_FOUND;
    if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) return FS_PATH_EXISTS;
    if (e == ERROR_DIR_NOT_EMPTY) return FS_DIR_NOT_EMPTY;
    if (e == ERROR_SHARING_VIOLATION) return FS_TARGET_LOCKED;
    return FS_PATH_NOT_FOUND;
}

static void delete_tree(const char *path, int keep_root) {
    char pat[MAX_PATH], sub[MAX_PATH];
    snprintf(pat, sizeof pat, "%s\\*", path);
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            snprintf(sub, sizeof sub, "%s\\%s", path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(sub, 0);
            else DeleteFileA(sub);
        } while (FindNextFileA(f, &fd));
        FindClose(f);
    }
    if (!keep_root) RemoveDirectoryA(path);
}

static void file_dispatch(IpcCtx *x) {
    HostFile *f = x->state;
    switch (x->cmd) {
    case 0: {                                               // Read(u32 option, s64 offset, s64 size; B buffer) -> s64
        uint64_t off = ipc_in64(x, 8), size = ipc_in64(x, 16);
        if (!x->nb) { ipc_out64(x, 0); return; }
        if (size > x->b[0].size) size = x->b[0].size;
        OVERLAPPED ov = {0};
        ov.Offset = (DWORD)off, ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        if (!ReadFile(f->h, rt_mem + x->b[0].addr, (DWORD)size, &got, &ov) && GetLastError() != ERROR_HANDLE_EOF)
            got = 0;
        ipc_out64(x, got);
        return;
    }
    case 1: {                                               // Write(u32 option, s64 offset, s64 size; A buffer)
        uint64_t off = ipc_in64(x, 8), size = ipc_in64(x, 16);
        if (!x->na) return;
        if (size > x->a[0].size) size = x->a[0].size;
        OVERLAPPED ov = {0};
        ov.Offset = (DWORD)off, ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD put = 0;
        if (!WriteFile(f->h, rt_mem + x->a[0].addr, (DWORD)size, &put, &ov)) x->result = win_err();
        return;
    }
    case 2: FlushFileBuffers(f->h); return;
    case 3: {                                               // SetSize(s64)
        LARGE_INTEGER s; s.QuadPart = (LONGLONG)ipc_in64(x, 0);
        if (!SetFileInformationByHandle(f->h, FileEndOfFileInfo, &s, sizeof s)) x->result = win_err();
        return;
    }
    case 4: {                                               // GetSize -> s64
        LARGE_INTEGER s = {0};
        GetFileSizeEx(f->h, &s);
        ipc_out64(x, (uint64_t)s.QuadPart);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface file_iface = {"fsp-srv IFile", file_dispatch};

static int dir_next(HostDir *d) {                            // 1 = d->fd holds the next entry the mode wants
    for (;;) {
        if (d->done) return 0;
        if (!d->find) {
            char pat[MAX_PATH];
            snprintf(pat, sizeof pat, "%s\\*", d->path);
            d->find = FindFirstFileA(pat, &d->fd);
            if (d->find == INVALID_HANDLE_VALUE) { d->done = 1; return 0; }
        } else if (!d->have) {
            if (!FindNextFileA(d->find, &d->fd)) { d->done = 1; FindClose(d->find); return 0; }
        }
        d->have = 0;
        if (!strcmp(d->fd.cFileName, ".") || !strcmp(d->fd.cFileName, "..")) continue;
        int isdir = !!(d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if ((isdir && (d->mode & 1)) || (!isdir && (d->mode & 2))) { d->have = 1; return 1; }
    }
}

static void dir_dispatch(IpcCtx *x) {
    HostDir *d = x->state;
    switch (x->cmd) {
    case 0: {                                               // Read(B buffer of 0x310-byte entries) -> s64 count
        uint64_t n = 0, max = x->nb ? x->b[0].size / 0x310 : 0;
        while (n < max && dir_next(d)) {
            uint8_t *e = rt_mem + x->b[0].addr + n * 0x310;
            memset(e, 0, 0x310);
            strncpy((char *)e, d->fd.cFileName, 0x300);
            int isdir = !!(d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
            e[0x304] = isdir ? 0 : 1;
            uint64_t sz = isdir ? 0 : ((uint64_t)d->fd.nFileSizeHigh << 32 | d->fd.nFileSizeLow);
            memcpy(e + 0x308, &sz, 8);
            d->have = 0;
            n++;
        }
        ipc_out64(x, n);
        return;
    }
    case 1: {                                               // GetEntryCount -> s64
        HostDir t = {0};
        memcpy(t.path, d->path, sizeof t.path);
        t.mode = d->mode;
        uint64_t n = 0;
        while (dir_next(&t)) { t.have = 0; n++; }
        if (t.find && t.find != INVALID_HANDLE_VALUE && !t.done) FindClose(t.find);
        ipc_out64(x, n);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface dir_iface = {"fsp-srv IDirectory", dir_dispatch};

static void fs_dispatch(IpcCtx *x) {
    char p[MAX_PATH], q[MAX_PATH];
    switch (x->cmd) {
    case 0: {                                               // CreateFile(u32 option, s64 size; path)
        if (!host_path(x, 0, p, sizeof p)) { x->result = FS_PATH_NOT_FOUND; return; }
        HANDLE h = CreateFileA(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) { x->result = win_err(); return; }
        LARGE_INTEGER s; s.QuadPart = (LONGLONG)ipc_in64(x, 8);
        SetFileInformationByHandle(h, FileEndOfFileInfo, &s, sizeof s);
        CloseHandle(h);
        return;
    }
    case 1:                                                 // DeleteFile
        if (!host_path(x, 0, p, sizeof p) || !DeleteFileA(p)) x->result = FS_PATH_NOT_FOUND;
        return;
    case 2:                                                 // CreateDirectory
        if (!host_path(x, 0, p, sizeof p) || !CreateDirectoryA(p, NULL)) x->result = win_err();
        return;
    case 3:                                                 // DeleteDirectory
        if (!host_path(x, 0, p, sizeof p) || !RemoveDirectoryA(p)) x->result = win_err();
        return;
    case 4: case 13:                                        // DeleteDirectoryRecursively, CleanDirectoryRecursively
        if (!host_path(x, 0, p, sizeof p)) { x->result = FS_PATH_NOT_FOUND; return; }
        if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) { x->result = FS_PATH_NOT_FOUND; return; }
        delete_tree(p, x->cmd == 13);
        return;
    case 5: case 6:                                         // RenameFile, RenameDirectory
        if (!host_path(x, 0, p, sizeof p) || !host_path(x, 1, q, sizeof q) || !MoveFileA(p, q)) x->result = win_err();
        return;
    case 7: {                                               // GetEntryType -> u32 (0 directory, 1 file)
        DWORD a = host_path(x, 0, p, sizeof p) ? GetFileAttributesA(p) : INVALID_FILE_ATTRIBUTES;
        if (a == INVALID_FILE_ATTRIBUTES) { x->result = FS_PATH_NOT_FOUND; return; }
        ipc_out32(x, (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : 1);
        return;
    }
    case 8: {                                               // OpenFile(u32 mode: 1 read, 2 write, 4 append)
        uint32_t mode = ipc_in32(x, 0);
        if (!host_path(x, 0, p, sizeof p)) { x->result = FS_PATH_NOT_FOUND; return; }
        DWORD acc = GENERIC_READ | ((mode & 6) ? GENERIC_WRITE : 0);
        HANDLE h = CreateFileA(p, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) { x->result = win_err(); return; }
        HostFile *f = calloc(1, sizeof *f);
        f->h = h, f->mode = mode;
        ach_save_open(p, mode);
        ipc_out_object(x, &file_iface, f);
        return;
    }
    case 9: {                                               // OpenDirectory(u32 mode: 1 dirs, 2 files)
        if (!host_path(x, 0, p, sizeof p)) { x->result = FS_PATH_NOT_FOUND; return; }
        DWORD a = GetFileAttributesA(p);
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) { x->result = FS_PATH_NOT_FOUND; return; }
        HostDir *d = calloc(1, sizeof *d);
        memcpy(d->path, p, sizeof d->path);
        d->mode = ipc_in32(x, 0);
        ipc_out_object(x, &dir_iface, d);
        return;
    }
    case 10: return;                                        // Commit
    case 11: ipc_out64(x, 512ull << 20); return;            // GetFreeSpaceSize
    case 12: ipc_out64(x, 1ull << 30); return;              // GetTotalSpaceSize
    case 14: {                                              // GetFileTimeStampRaw -> 0x20 bytes
        for (int i = 0; i < 8; i++) ipc_out32(x, 0);
        return;
    }
    default: x->unhandled = 1;
    }
}
static const Interface fs_iface = {"fsp-srv IFileSystem", fs_dispatch};

// ---------------------------------------------------------------- fsp-srv
static void fsp_dispatch(IpcCtx *x) {
    switch (x->cmd) {
    case 1: return;                                         // SetCurrentProcess
    case 18:                                                // OpenSdCardFileSystem
        ipc_out_object(x, &fs_iface, hostfs_new("sdmc"));
        return;
    case 22: return;                                        // CreateSaveDataFileSystem: the folder is made on open
    case 51: case 53: {                                     // OpenSaveDataFileSystem(ReadOnly)(u8 space, SaveDataAttribute)
        // attribute: program id u64 at 8, user id u128 at 16, system save id u64 at 32, type u8 at 40
        uint64_t prog = ipc_in64(x, 8), uid0 = ipc_in64(x, 16), uid1 = ipc_in64(x, 24);
        uint32_t type = ipc_in32(x, 40) & 0xFF;
        // another title's save (the game looks for its demo's, to offer a transfer): none here. Mapped onto our own
        // folder, an empty save read as a demo save ("Save data from the demo version detected").
        if (prog && prog != 0x0100F4C009322000ull) {
            LOG("[fs] OpenSaveDataFileSystem type %u of program %016llx: not found\n", type, (unsigned long long)prog);
            x->result = 0x7D402u;                           // (TargetNotFound)
            return;
        }
        char sub[96];
        snprintf(sub, sizeof sub, "save\\%u_%016llx%016llx", type, (unsigned long long)uid1, (unsigned long long)uid0);
        HostFs *f = hostfs_new(sub);
        if (type == 1 && g_user_save_dir) {                 // the account save: the old build's one user folder
            snprintf(f->root, sizeof f->root, "%s", g_user_save_dir);
            mkdirs(f->root);
        }
        LOG("[fs] OpenSaveDataFileSystem type %u -> %s\n", type, f->root);
        ipc_out_object(x, &fs_iface, f);
        return;
    }
    case 52: {                                              // OpenSaveDataFileSystemBySystemSaveDataId
        char sub[64];
        snprintf(sub, sizeof sub, "system\\%016llx", (unsigned long long)ipc_in64(x, 32));
        ipc_out_object(x, &fs_iface, hostfs_new(sub));
        return;
    }
    case 200:                                               // OpenDataStorageByCurrentProcess
        InitOnceExecuteOnce(&g_rl_once, rl_init, NULL, NULL);
        if (!g_rl_ok) { x->result = FS_PATH_NOT_FOUND; return; }
        ipc_out_object(x, &storage_iface, NULL);
        return;
    case 203:                                               // OpenPatchDataStorageByCurrentProcess: no update RomFS
        x->result = 0x7D402u;
        return;
    case 1003: case 1004: case 1006: return;                // DisableAutoSaveDataCreation, SetGlobalAccessLogMode, OutputAccessLog
    case 1005: ipc_out32(x, 0); return;                     // GetGlobalAccessLogMode
    default: x->unhandled = 1;
    }
}
const Interface fsp_iface = {"fsp-srv", fsp_dispatch};
