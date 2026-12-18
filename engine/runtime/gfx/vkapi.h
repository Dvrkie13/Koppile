// Copyright (c) 2026 Koppile contributors (MIT).
// Vulkan for the engine's modules: the headers without prototypes and the function pointers gfx.c loads.
#pragma once
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define VKG(n) extern PFN_##n n;
#define VKI(n) extern PFN_##n n;
#define VKD(n) extern PFN_##n n;
#include "vkfn.h"

typedef struct {
    VkInstance inst;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem;
    VkDevice dev;
    VkQueue queue;
    uint32_t qfam;
    int marker;   // VK_AMD_buffer_marker enabled (vk.c's breadcrumbs for a device lost)
} GfxVk;

const GfxVk *gfx_vk(void);  // NULL when there is no window (headless) or no device
void gfx_fault_log(void);    // after a VK_ERROR_DEVICE_LOST: logs what the GPU faulted on, when the driver says

// Presenting (from the renderer's thread). gfx_acquire: the next swapchain image (-1: none now, e.g. minimised);
// `sem` is signalled when it may be written. gfx_queue_present: shows it once `wait` is signalled.
typedef struct { VkImage image; VkImageView view; VkFormat format; uint32_t width, height, count; } GfxTarget;
// a PNG of w x h pixels (4 bytes each, B G R x when bgr, else R G B x; alpha ignored); 1 when written
int gfx_save_png(const char *path, const void *px, int w, int h, int pitch, int bgr);
int gfx_acquire(VkSemaphore sem, GfxTarget *out);
// content: what the image shows (the same value for the same picture); returns its present id (0: true frames off)
uint64_t gfx_queue_present(int index, VkSemaphore wait, uint64_t content);
void gfx_note_hash(uint64_t id, uint32_t hash);   // (KOPPILE_TRUEFRAMES=1) that present's picture hash
double gfx_refresh_hz(void);   // the window's display (60 until known)
