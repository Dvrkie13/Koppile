// Copyright (c) 2026 Koppile contributors (MIT).
// Texture packs and texture dumps (texpack.c).
#pragma once
#include <stdint.h>
#include "nvn.h"

void texpack_init(void);
int texpack_active(void);
uint64_t texpack_hash(const NvnTexture *t);
// t's pack entry (dumping t first when dumps are on), or NULL. The entry holds the renderer's image for it (*slot);
// while that is NULL, *rgba is the PNG's pixels (malloc'd, w x h RGBA8) for the caller to upload and free.
void **texpack_find(const NvnTexture *t, void **rgba, uint32_t *w, uint32_t *h);
