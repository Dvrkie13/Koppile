// Copyright (c) 2026 Koppile contributors (MIT).
// Koppile.ini, the settings file the old build writes: KOPPILE_INI, else Koppile.ini in the current folder. The
// engine reads it once (ini_text) and the F1 menu changes single keys (ini_set): the line is replaced where it is,
// or added to its section, so the rest of the file (comments, the old build's other keys) stays as it was.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "kernel.h"

#define INI_MAX (256 * 1024)
static char g_text[INI_MAX];
static int g_loaded;
static SRWLOCK g_lock = SRWLOCK_INIT;

const char *ini_path(void) { return getenv("KOPPILE_INI") ? getenv("KOPPILE_INI") : "Koppile.ini"; }

// the whole file ("" if there is none); 0 = no file
int ini_load(void) {
    if (g_loaded) return g_text[0] != 0;
    g_loaded = 1;
    FILE *f = fopen(ini_path(), "rb");
    if (!f) return 0;
    size_t n = fread(g_text, 1, INI_MAX - 1, f);
    fclose(f);
    g_text[n] = 0;
    return 1;
}
const char *ini_text(void) { ini_load(); return g_text; }

// the line holding `key = ...` (case-insensitive, any section), or NULL
static char *find_key(const char *key) {
    size_t kl = strlen(key);
    for (char *p = g_text; *p; p += strcspn(p, "\n"), p += *p == '\n') {
        char *q = p;
        while (*q == ' ' || *q == '\t') q++;
        if (_strnicmp(q, key, kl)) continue;
        q += kl;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == '=') return p;
    }
    return NULL;
}

// the value of key, trimmed, into out; 0 if it isn't there
int ini_get(const char *key, char *out, size_t n) {
    ini_load();
    AcquireSRWLockShared(&g_lock);
    char *l = find_key(key);
    if (l) {
        char *v = strchr(l, '=') + 1;
        while (*v == ' ' || *v == '\t') v++;
        size_t len = strcspn(v, "\r\n");                       // a comment starts at # or ; after a space (accent=#rrggbb)
        for (size_t i = 1; i < len; i++)
            if ((v[i] == '#' || v[i] == ';') && (v[i - 1] == ' ' || v[i - 1] == '\t')) { len = i; break; }
        while (len && isspace((unsigned char)v[len - 1])) len--;
        if (len >= n) len = n - 1;
        memcpy(out, v, len);
        out[len] = 0;
    }
    ReleaseSRWLockShared(&g_lock);
    return l != NULL;
}

// key = value: replaced in place, else added at the end of [section] (made if missing), after "; note" when there is
// one (a key the file doesn't have yet gets its comment once). Written through a temp file.
int ini_set_note(const char *section, const char *key, const char *value, const char *note) {
    ini_load();
    AcquireSRWLockExclusive(&g_lock);
    static char out[INI_MAX];
    size_t len = strlen(g_text), at, cut;
    char line[768];
    char *l = find_key(key);
    int nl = l || !note ? snprintf(line, sizeof line, "%s=%s\r\n", key, value)
                        : snprintf(line, sizeof line, "; %s\r\n%s=%s\r\n", note, key, value);
    if (l) {
        at = (size_t)(l - g_text);
        cut = strcspn(l, "\n");
        cut += l[cut] == '\n';
    } else {
        char hdr[128];
        snprintf(hdr, sizeof hdr, "[%s]", section);
        char *s = NULL;
        for (char *p = g_text; *p && !s; p += strcspn(p, "\n"), p += *p == '\n')
            if (!_strnicmp(p, hdr, strlen(hdr))) s = p;
        if (s) {                                   // after the section's last key, before the next section
            char *p = s + strcspn(s, "\n");
            p += *p == '\n';
            char *end = p;
            for (; *p && *p != '['; p += strcspn(p, "\n"), p += *p == '\n')
                if (strspn(p, " \t\r\n") < strcspn(p, "\n")) end = p + strcspn(p, "\n") + (p[strcspn(p, "\n")] == '\n');
            at = (size_t)(end - g_text);
        } else {
            at = len;
            nl = note ? snprintf(line, sizeof line, "[%s]\r\n; %s\r\n%s=%s\r\n", section, note, key, value)
                      : snprintf(line, sizeof line, "[%s]\r\n%s=%s\r\n", section, key, value);
        }
        cut = 0;
        if (at && g_text[at - 1] != '\n') {      // the file's last line had no line break
            memmove(line + 2, line, (size_t)nl + 1);
            memcpy(line, "\r\n", 2);
            nl += 2;
        }
    }
    if (len - cut + (size_t)nl >= INI_MAX) { ReleaseSRWLockExclusive(&g_lock); return 0; }
    memcpy(out, g_text, at);
    memcpy(out + at, line, (size_t)nl);
    memcpy(out + at + nl, g_text + at + cut, len - at - cut + 1);
    memcpy(g_text, out, len - cut + (size_t)nl + 1);
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s.tmp", ini_path());
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(g_text, 1, strlen(g_text), f) == strlen(g_text);
    if (f) ok &= fclose(f) == 0;
    ok = ok && MoveFileExA(tmp, ini_path(), MOVEFILE_REPLACE_EXISTING);
    ReleaseSRWLockExclusive(&g_lock);
    if (!ok) LOG("[ini] could not write %s\n", ini_path());
    return ok;
}
int ini_set(const char *section, const char *key, const char *value) { return ini_set_note(section, key, value, NULL); }
