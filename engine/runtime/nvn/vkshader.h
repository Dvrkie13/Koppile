// Copyright (c) 2026 Koppile contributors (MIT).
// GLSL -> SPIR-V (vkshader.c, shaderc loaded at run time).
#pragma once
#include <stddef.h>
#include <stdint.h>

int vkshader_init(void);  // 0: no shader compiler (nothing can be drawn)
uint32_t *vkshader_compile(const char *src, int stage, const char *name, size_t *nwords);  // malloc'd; NULL on error
