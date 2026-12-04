// Copyright (c) 2026 Peiikai (MIT). From LAS Recomp runtime/romfs_build.h (the layout part).
// Copyright (c) 2026 Koppile contributors (MIT).
// The game's RomFS image, laid out from a folder of game files (romfs_build.c). The game reads its data through one raw
// RomFS image; fsp-srv serves that image from this layout - the header and tables in memory, each file's data straight
// from its file in the dump's romfs/ folder - so no second copy of the game data is kept.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ROMFS_DATA_START 0x200u
typedef struct { uint64_t start, size; char *path; } RomfsLayoutFile;  // start: offset in the image
typedef struct {
    uint8_t header[ROMFS_DATA_START];  // the image's first bytes (the 0x50-byte header, then zeros)
    uint64_t tables_off, tables_size;  // dir hash, dir entries, file hash and file entries, one blob
    uint8_t *tables;
    RomfsLayoutFile *files;  // sorted by start; the bytes between files read as zeros
    int nfiles;
    uint64_t size;  // the whole image
} RomfsLayout;

// Lays out the RomFS image of the folder `dir`. false = failed (why: a short message).
bool romfs_layout(const char *dir, RomfsLayout *out, char *why, size_t why_size);
void romfs_layout_free(RomfsLayout *l);
