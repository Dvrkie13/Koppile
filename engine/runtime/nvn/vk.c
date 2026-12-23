// Copyright (c) 2026 Koppile contributors (MIT).
// The NVN renderer on Vulkan 1.3. The format, vertex format, blend, compare and stencil tables follow LAS Recomp's
// runtime/nvn/vulkan (Copyright (c) 2026 Peiikai, MIT); the renderer itself is ours.
//
// Each list the game submits (backend_execute -> render_execute) is walked on the submitting thread and recorded into
// the frame's Vulkan command buffer; the game's present ends the frame: the window texture is scaled into the
// swapchain image and shown. Two frames are in flight.
//
// Kept simple on purpose (correct first, fast later):
//  - every image stays in VK_IMAGE_LAYOUT_GENERAL; a full memory barrier sits between passes, copies and uploads.
//  - guest data a draw reads (vertex, index and constant buffers) is copied into a per-frame host-visible ring when the
//    list is executed (the game has finished writing it by then). Textures are uploaded from guest memory once
//    (block-linear -> linear, tegra.c), again only after WriteTexels; textures the GPU writes are never read back.
//  - shaders: the game's Maxwell code -> GLSL (maxwell/translate.c, from LAS Recomp) -> SPIR-V (shaderc).
//  - pipelines use Vulkan 1.3 dynamic state for everything but blending, vertex layout, formats and topology class.
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include "nvn.h"
#include "maxwell/shader.h"
#include "vkshader.h"
#include "../gfx/vkapi.h"
#include "../ui/menu.h"
#include "interp.h"
#include "texpack.h"
#include "../kernel.h"

#define FRAMES 2
#define RING_SIZE (192ull << 20)
static void device_lost_log(void);
#define VKC(x) do { VkResult r_ = (x); if (r_ == VK_ERROR_DEVICE_LOST) device_lost_log(); if (r_ != VK_SUCCESS) FATAL("[vk] %s failed: %d\n", #x, (int)r_); } while (0)

static const GfxVk *V;
static int g_state;  // 0 not started, 1 on, -1 off (no window / no compiler)
static uint64_t g_frame_no;
static const char *g_last_fs;   // the last draw's fragment shader (KOPPILE_VK_LOG_LAST)

// ================================================================== memory
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < V->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (V->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static VkDeviceMemory alloc_mem(VkMemoryRequirements rq, VkMemoryPropertyFlags want, VkMemoryPropertyFlags fallback) {
    uint32_t t = mem_type(rq.memoryTypeBits, want);
    if (t == UINT32_MAX) t = mem_type(rq.memoryTypeBits, fallback);
    if (t == UINT32_MAX) FATAL("[vk] no memory type for %#x\n", (unsigned)want);
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = t};
    VkDeviceMemory m;
    VKC(vkAllocateMemory(V->dev, &ai, NULL, &m));
    return m;
}

typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *ptr; VkDeviceSize size, used; } Ring;
// what each image shows, for true frames (gfx.c): the game frame's serial << 3, + 1..5 for its in-betweens
static uint64_t g_serial = 1;

static void make_buffer(Ring *r, VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VKC(vkCreateBuffer(V->dev, &bi, NULL, &r->buf));
    VkMemoryRequirements rq;
    vkGetBufferMemoryRequirements(V->dev, r->buf, &rq);
    // readbacks (transfer destination only) want cached memory: reading 3.6 MB of uncached BAR memory took 100 ms
    VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    r->mem = alloc_mem(rq, usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT ? hv | VK_MEMORY_PROPERTY_HOST_CACHED_BIT : hv | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, hv);
    VKC(vkBindBufferMemory(V->dev, r->buf, r->mem, 0));
    VKC(vkMapMemory(V->dev, r->mem, 0, VK_WHOLE_SIZE, 0, (void **)&r->ptr));
    r->size = size;
    r->used = 0;
}

// GPU breadcrumbs (VK_AMD_buffer_marker, when gfx.c enabled it): each mark writes its number at the top of the pipe into
// word 0 (the GPU got there) and at the bottom into word 1 (everything before it finished); a ring keeps what each
// number was. After a device lost, the marks after word 1's are where the GPU hung (the AMD driver's fault report
// names nothing: "0 addresses, 0 vendor records"). Marks go only into the frames' primary command buffers, whose
// recording order is the GPU's order.
static PFN_vkCmdWriteBufferMarkerAMD g_mk_fn;
static Ring g_mk;
static uint32_t g_mk_seq;
static struct { const char *what; uint64_t a; } g_mk_ring[4096];
static void mark(VkCommandBuffer cb, const char *what, uint64_t a) {
    if (!g_mk_fn) return;
    uint32_t s = ++g_mk_seq;
    g_mk_ring[s & 4095].what = what, g_mk_ring[s & 4095].a = a;
    g_mk_fn(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_mk.buf, 0, s);
    g_mk_fn(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_mk.buf, 4, s);
}
static void marks_start(void) {
    if (!V->marker || !(g_mk_fn = (PFN_vkCmdWriteBufferMarkerAMD)vkGetDeviceProcAddr(V->dev, "vkCmdWriteBufferMarkerAMD"))) return;
    make_buffer(&g_mk, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memset(g_mk.ptr, 0, 8);
}
static void device_lost_log(void) {
    gfx_fault_log();
    if (!g_mk_fn) return;
    uint32_t got = ((volatile uint32_t *)g_mk.ptr)[0], done = ((volatile uint32_t *)g_mk.ptr)[1];
    LOG("[vk] device lost: the GPU reached mark %u, finished everything before mark %u (last recorded %u)\n", got, done, g_mk_seq);
    for (uint32_t s = done > 3 ? done - 3 : 1; s <= got + 3 && s <= g_mk_seq && s + 4096 > g_mk_seq; s++)
        LOG("[vk]   mark %u%s: %s %llu\n", s, s == done ? " (finished)" : s > done && s <= got ? " (running)" : "",
            g_mk_ring[s & 4095].what ? g_mk_ring[s & 4095].what : "?", (unsigned long long)g_mk_ring[s & 4095].a);
}

// ================================================================== frames
typedef struct {
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkCommandBuffer init;   // new images' first layout change, submitted just before cmd (init_cmd)
    int init_open;
    VkFence fence;
    VkSemaphore acquired;
    VkDescriptorPool dpool;
    Ring ring;
    int open;
    int timed;   // both GPU timestamps were recorded
    int kind;    // what was submitted: 0 the game's frame, 1 an in-between (interp.c), 2 the game's image put back
    uint64_t subno;   // the number of its last submission (g_submits)
} Frame;
static Frame fr[FRAMES];
static int cur;
// The frame's cassette (frame interpolation): its first in-between's replay recorded once into a secondary command
// buffer with a ring and descriptor pool of its own, then executed again for the frame's other in-betweens with only
// the blended uniform copies rewritten (g_patch: a GPU copy from the in-between's own ring). A replay re-walked every
// draw (~4.3 ms of render-thread time at 180 Hz, a third of it the driver); a played cassette is a copy and a call.
// KOPPILE_INTERP_CASSETTE=0: every in-between replays as before.
static Frame g_cas;
static int g_cas_rec, g_cas_bad, g_cas_ok;   // recording into it now; it failed (ring / pool full); it holds this frame
#define FRC (g_cas_rec ? &g_cas : &fr[cur])  // the frame whose ring and descriptor pool a draw uses
typedef struct { VkDeviceSize off; int32_t cb; uint32_t size; } Patch;
static Patch *g_patch;
static uint32_t g_npatch, g_patch_cap;
static uint64_t g_grave_adds, g_cas_graves;   // images replaced since the cassette was recorded: it is not played
static VkSemaphore g_rendered[8];
static int g_ring_full;
static uint64_t g_submits;   // submissions so far

static VkCommandBuffer cmd(void);
static VkCommandBuffer init_cmd(void);
static int g_trace;  // KOPPILE_VK_TRACE=n[,m...]: log every command of presents n, m
static double now_ms(void);
static double g_fence_ms;   // time this present spent waiting for an older frame's GPU work
static double g_wait_total_ms;   // all the waits for fences and swapchain images (render_wait_ms)
static VkQueryPool g_tsq;   // two GPU timestamps a frame (start, end), for the F7 overlay; NULL if the queue has none
static double g_gpu_ms;     // the GPU time of the last frame whose fence was waited for
static double g_game_gpu_ms = -1;   // the game's frames' GPU time, moving average (interp.c's budget; -1: not yet)
double pace_gpu_frame_ms(void) { return g_game_gpu_ms; }
static int g_frame_kind;    // Frame.kind of what is being recorded now

// `size` bytes in the frame's ring, aligned; returns the offset (UINT64_MAX when the ring is full: the draw is dropped)
static VkDeviceSize ring_alloc_in(Ring *r, VkDeviceSize size, VkDeviceSize align, void **ptr) {
    VkDeviceSize off = (r->used + align - 1) & ~(align - 1);
    if (off + size > r->size) return UINT64_MAX;
    r->used = off + size;
    *ptr = r->ptr + off;
    return off;
}
static VkDeviceSize ring_alloc(VkDeviceSize size, VkDeviceSize align, void **ptr) {
    Ring *r = &FRC->ring;
    VkDeviceSize off = (r->used + align - 1) & ~(align - 1);
    if (off + size > r->size) {
        if (g_cas_rec) { g_cas_bad = 1; return UINT64_MAX; }   // (the cassette's ring: that in-between replays as before)
        if (!g_ring_full++) LOG("[vk] frame memory full (%llu MB): dropping draws this frame\n", (unsigned long long)(r->size >> 20));
        return UINT64_MAX;
    }
    r->used = off + size;
    *ptr = r->ptr + off;
    return off;
}

static void barrier_all(void) {
    VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                          .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                          .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cmd(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void image_barrier(VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
                              .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(cmd(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void dedupe_reset(void);
static int g_dyn_ok;

// Images replaced by fit_scale, destroyed once every command buffer that could use them has finished (FRAMES + 1
// command buffers later)
typedef struct TexView { struct TexView *next; uint32_t key[6]; VkImageView v; } TexView;
typedef struct { VkImage img; VkDeviceMemory mem; TexView *views; uint64_t at; } Grave;
static Grave g_grave[256];
static int g_ngrave;
static uint64_t g_opens;
static void grave_sweep(void) {
    g_opens++;
    for (int i = 0; i < g_ngrave; i++) {
        if (g_opens < g_grave[i].at + FRAMES + 1) continue;
        for (TexView *v = g_grave[i].views, *n; v; v = n) n = v->next, vkDestroyImageView(V->dev, v->v, NULL), free(v);
        vkDestroyImage(V->dev, g_grave[i].img, NULL);
        vkFreeMemory(V->dev, g_grave[i].mem, NULL);
        g_grave[i--] = g_grave[--g_ngrave];
    }
}

static double g_part_ms;   // GPU time of render_flush's submissions since the game's last (added to its frame's)
// the frame's command buffer, begun on first use (waits for the frame that last used these resources)
static VkCommandBuffer frame_cmd(void) {
    Frame *f = &fr[cur];
    if (!f->open) {
        double t0 = now_ms();
        VKC(vkWaitForFences(V->dev, 1, &f->fence, VK_TRUE, UINT64_MAX));
        g_fence_ms += now_ms() - t0;
        g_wait_total_ms += now_ms() - t0;
        VKC(vkResetFences(V->dev, 1, &f->fence));
        grave_sweep();
        if (g_tsq && f->timed) {                               // (the fence is signalled: both timestamps are written)
            uint64_t ts[2];
            if (vkGetQueryPoolResults(V->dev, g_tsq, (uint32_t)(f - fr) * 2, 2, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                double ms = (double)(ts[1] - ts[0]) * V->props.limits.timestampPeriod / 1e6;
                if (f->kind == 1) interp_replay_gpu(ms), interp_compose_gpu(0);   // (the blit is in the same submission)
                else if (f->kind == 3) g_part_ms += ms;   // (render_flush: part of the game's frame)
                else if (f->kind == 0) {
                    ms += g_part_ms, g_part_ms = 0;
                    g_gpu_ms = ms;
                    g_game_gpu_ms = g_game_gpu_ms < 0 ? ms : g_game_gpu_ms + (ms - g_game_gpu_ms) * 0.1;
                }
            }
        }
        f->timed = 0;
        VKC(vkResetCommandBuffer(f->cmd, 0));
        VKC(vkResetDescriptorPool(V->dev, f->dpool, 0));
        f->ring.used = 0;
        g_ring_full = 0;
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VKC(vkBeginCommandBuffer(f->cmd, &bi));
        mark(f->cmd, "frame", g_frame_no);
        if (g_tsq) {
            vkCmdResetQueryPool(f->cmd, g_tsq, (uint32_t)(f - fr) * 2, 2);
            vkCmdWriteTimestamp(f->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_tsq, (uint32_t)(f - fr) * 2);
        }
        f->open = 1;
        g_dyn_ok = 0;
        dedupe_reset();
    }
    return f->cmd;
}
static VkCommandBuffer cmd(void) { return g_cas_rec ? g_cas.cmd : frame_cmd(); }
static VkCommandBuffer init_cmd(void) {
    frame_cmd();                                               // (the slot open: its last use is done)
    Frame *f = &fr[cur];
    if (!f->init_open) {
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VKC(vkBeginCommandBuffer(f->init, &bi));
        f->init_open = 1;
    }
    return f->init;
}
// the slot's command buffers for its submission: the init buffer (if used) first
static uint32_t frame_cbs(Frame *f, VkCommandBuffer out[2]) {
    uint32_t n = 0;
    if (f->init_open) {
        VKC(vkEndCommandBuffer(f->init));
        out[n++] = f->init, f->init_open = 0;
    }
    out[n++] = f->cmd;
    return n;
}

// ================================================================== formats (tables after LAS Recomp textures.c / exec.c)
static VkFormat tex_format(uint32_t f) {
    switch (f) {
    case 0x01: return VK_FORMAT_R8_UNORM;
    case 0x02: return VK_FORMAT_R8_SNORM;
    case 0x03: return VK_FORMAT_R8_UINT;
    case 0x04: return VK_FORMAT_R8_SINT;
    case 0x05: return VK_FORMAT_R16_SFLOAT;
    case 0x06: return VK_FORMAT_R16_UNORM;
    case 0x07: return VK_FORMAT_R16_SNORM;
    case 0x08: return VK_FORMAT_R16_UINT;
    case 0x09: return VK_FORMAT_R16_SINT;
    case 0x0A: return VK_FORMAT_R32_SFLOAT;
    case 0x0B: return VK_FORMAT_R32_UINT;
    case 0x0C: return VK_FORMAT_R32_SINT;
    case 0x0D: return VK_FORMAT_R8G8_UNORM;
    case 0x0E: return VK_FORMAT_R8G8_SNORM;
    case 0x0F: return VK_FORMAT_R8G8_UINT;
    case 0x10: return VK_FORMAT_R8G8_SINT;
    case 0x11: return VK_FORMAT_R16G16_SFLOAT;
    case 0x12: return VK_FORMAT_R16G16_UNORM;
    case 0x13: return VK_FORMAT_R16G16_SNORM;
    case 0x14: return VK_FORMAT_R16G16_UINT;
    case 0x15: return VK_FORMAT_R16G16_SINT;
    case 0x16: return VK_FORMAT_R32G32_SFLOAT;
    case 0x17: return VK_FORMAT_R32G32_UINT;
    case 0x18: return VK_FORMAT_R32G32_SINT;
    case 0x25: return VK_FORMAT_R8G8B8A8_UNORM;
    case 0x26: return VK_FORMAT_R8G8B8A8_SNORM;
    case 0x27: return VK_FORMAT_R8G8B8A8_UINT;
    case 0x28: return VK_FORMAT_R8G8B8A8_SINT;
    case 0x29: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 0x2A: return VK_FORMAT_R16G16B16A16_UNORM;
    case 0x2B: return VK_FORMAT_R16G16B16A16_SNORM;
    case 0x2C: return VK_FORMAT_R16G16B16A16_UINT;
    case 0x2D: return VK_FORMAT_R16G16B16A16_SINT;
    case 0x2E: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 0x2F: return VK_FORMAT_R32G32B32A32_UINT;
    case 0x30: return VK_FORMAT_R32G32B32A32_SINT;
    case 0x31: return VK_FORMAT_S8_UINT;
    case 0x32: return VK_FORMAT_D16_UNORM;
    case 0x33: case 0x34: return VK_FORMAT_D32_SFLOAT;
    case 0x35: case 0x36: return VK_FORMAT_D32_SFLOAT_S8_UINT;
    case 0x37: case 0x38: return VK_FORMAT_R8G8B8A8_SRGB;
    case 0x39: return VK_FORMAT_R4G4B4A4_UNORM_PACK16;
    case 0x3A: case 0x3C: return VK_FORMAT_R5G6B5_UNORM_PACK16;
    case 0x3B: return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
    case 0x3D: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case 0x3E: return VK_FORMAT_A2B10G10R10_UINT_PACK32;
    case 0x3F: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case 0x40: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    case 0x41: case 0x42: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case 0x43: return VK_FORMAT_BC2_UNORM_BLOCK;
    case 0x44: return VK_FORMAT_BC3_UNORM_BLOCK;
    case 0x45: case 0x46: return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
    case 0x47: return VK_FORMAT_BC2_SRGB_BLOCK;
    case 0x48: return VK_FORMAT_BC3_SRGB_BLOCK;
    case 0x49: return VK_FORMAT_BC4_UNORM_BLOCK;
    case 0x4A: return VK_FORMAT_BC4_SNORM_BLOCK;
    case 0x4B: return VK_FORMAT_BC5_UNORM_BLOCK;
    case 0x4C: return VK_FORMAT_BC5_SNORM_BLOCK;
    case 0x4D: return VK_FORMAT_BC7_UNORM_BLOCK;
    case 0x4E: return VK_FORMAT_BC7_SRGB_BLOCK;
    case 0x4F: return VK_FORMAT_BC6H_SFLOAT_BLOCK;
    case 0x50: return VK_FORMAT_BC6H_UFLOAT_BLOCK;
    case 0x6D: return VK_FORMAT_R8G8B8A8_UNORM;
    case 0x71: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 0x76: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 0x79: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    case 0x7A: return VK_FORMAT_ASTC_5x4_UNORM_BLOCK;
    case 0x7B: return VK_FORMAT_ASTC_5x5_UNORM_BLOCK;
    case 0x7C: return VK_FORMAT_ASTC_6x5_UNORM_BLOCK;
    case 0x7D: return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
    case 0x7E: return VK_FORMAT_ASTC_8x5_UNORM_BLOCK;
    case 0x7F: return VK_FORMAT_ASTC_8x6_UNORM_BLOCK;
    case 0x80: return VK_FORMAT_ASTC_8x8_UNORM_BLOCK;
    case 0x81: return VK_FORMAT_ASTC_10x5_UNORM_BLOCK;
    case 0x82: return VK_FORMAT_ASTC_10x6_UNORM_BLOCK;
    case 0x83: return VK_FORMAT_ASTC_10x8_UNORM_BLOCK;
    case 0x84: return VK_FORMAT_ASTC_10x10_UNORM_BLOCK;
    case 0x85: return VK_FORMAT_ASTC_12x10_UNORM_BLOCK;
    case 0x86: return VK_FORMAT_ASTC_12x12_UNORM_BLOCK;
    case 0x87: return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    case 0x88: return VK_FORMAT_ASTC_5x4_SRGB_BLOCK;
    case 0x89: return VK_FORMAT_ASTC_5x5_SRGB_BLOCK;
    case 0x8A: return VK_FORMAT_ASTC_6x5_SRGB_BLOCK;
    case 0x8B: return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
    case 0x8C: return VK_FORMAT_ASTC_8x5_SRGB_BLOCK;
    case 0x8D: return VK_FORMAT_ASTC_8x6_SRGB_BLOCK;
    case 0x8E: return VK_FORMAT_ASTC_8x8_SRGB_BLOCK;
    case 0x8F: return VK_FORMAT_ASTC_10x5_SRGB_BLOCK;
    case 0x90: return VK_FORMAT_ASTC_10x6_SRGB_BLOCK;
    case 0x91: return VK_FORMAT_ASTC_10x8_SRGB_BLOCK;
    case 0x92: return VK_FORMAT_ASTC_10x10_SRGB_BLOCK;
    case 0x93: return VK_FORMAT_ASTC_12x10_SRGB_BLOCK;
    case 0x94: return VK_FORMAT_ASTC_12x12_SRGB_BLOCK;
    case 0x95: case 0x96: case 0x97: return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
    case 0x98: case 0x99: return VK_FORMAT_B8G8R8A8_UNORM;
    case 0x9A: case 0x9B: return VK_FORMAT_B8G8R8A8_SRGB;
    default: return VK_FORMAT_UNDEFINED;
    }
}
// formats whose alpha reads as one (RGBX)
static int alpha_one(uint32_t f) { return f == 0x37 || f == 0x6D || f == 0x71 || f == 0x76 || f == 0x98 || f == 0x9A; }
static int is_depth_fmt(uint32_t f) { return f >= 0x31 && f <= 0x36; }
static VkImageAspectFlags aspect_of(uint32_t f) {
    if (f == 0x31) return VK_IMAGE_ASPECT_STENCIL_BIT;
    if (f == 0x35 || f == 0x36) return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    if (is_depth_fmt(f)) return VK_IMAGE_ASPECT_DEPTH_BIT;
    return VK_IMAGE_ASPECT_COLOR_BIT;
}
static VkFormatFeatureFlags fmt_features(VkFormat f) {
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(V->phys, f, &p);
    return p.optimalTilingFeatures;
}

static int attr_kind(uint32_t fmt) {
    switch (fmt) {
    case 0x03: case 0x08: case 0x0B: case 0x0F: case 0x14: case 0x17: case 0x1B: case 0x20: case 0x23:
    case 0x27: case 0x2C: case 0x2F: case 0x3E: return 2;
    case 0x04: case 0x09: case 0x0C: case 0x10: case 0x15: case 0x18: case 0x1C: case 0x21: case 0x24:
    case 0x28: case 0x2D: case 0x30: return 1;
    default: return 0;
    }
}
static int rt_kind(uint32_t f) {
    switch (f) {
    case 0x03: case 0x08: case 0x0B: case 0x0F: case 0x14: case 0x17: case 0x27: case 0x2C: case 0x2F: case 0x3E: return 2;
    case 0x04: case 0x09: case 0x0C: case 0x10: case 0x15: case 0x18: case 0x28: case 0x2D: case 0x30: return 1;
    default: return 0;
    }
}

static VkFormat vertex_format(uint32_t f) {
    switch (f) {
    case 0x01: return VK_FORMAT_R8_UNORM;
    case 0x02: return VK_FORMAT_R8_SNORM;
    case 0x03: return VK_FORMAT_R8_UINT;
    case 0x04: return VK_FORMAT_R8_SINT;
    case 0x05: return VK_FORMAT_R16_SFLOAT;
    case 0x06: return VK_FORMAT_R16_UNORM;
    case 0x07: return VK_FORMAT_R16_SNORM;
    case 0x08: return VK_FORMAT_R16_UINT;
    case 0x09: return VK_FORMAT_R16_SINT;
    case 0x0A: return VK_FORMAT_R32_SFLOAT;
    case 0x0B: return VK_FORMAT_R32_UINT;
    case 0x0C: return VK_FORMAT_R32_SINT;
    case 0x0D: return VK_FORMAT_R8G8_UNORM;
    case 0x0E: return VK_FORMAT_R8G8_SNORM;
    case 0x0F: return VK_FORMAT_R8G8_UINT;
    case 0x10: return VK_FORMAT_R8G8_SINT;
    case 0x11: return VK_FORMAT_R16G16_SFLOAT;
    case 0x12: return VK_FORMAT_R16G16_UNORM;
    case 0x13: return VK_FORMAT_R16G16_SNORM;
    case 0x14: return VK_FORMAT_R16G16_UINT;
    case 0x15: return VK_FORMAT_R16G16_SINT;
    case 0x16: return VK_FORMAT_R32G32_SFLOAT;
    case 0x17: return VK_FORMAT_R32G32_UINT;
    case 0x18: return VK_FORMAT_R32G32_SINT;
    case 0x19: return VK_FORMAT_R8G8B8_UNORM;
    case 0x1A: return VK_FORMAT_R8G8B8_SNORM;
    case 0x1B: return VK_FORMAT_R8G8B8_UINT;
    case 0x1C: return VK_FORMAT_R8G8B8_SINT;
    case 0x1D: return VK_FORMAT_R16G16B16_SFLOAT;
    case 0x1E: return VK_FORMAT_R16G16B16_UNORM;
    case 0x1F: return VK_FORMAT_R16G16B16_SNORM;
    case 0x20: return VK_FORMAT_R16G16B16_UINT;
    case 0x21: return VK_FORMAT_R16G16B16_SINT;
    case 0x22: return VK_FORMAT_R32G32B32_SFLOAT;
    case 0x23: return VK_FORMAT_R32G32B32_UINT;
    case 0x24: return VK_FORMAT_R32G32B32_SINT;
    case 0x25: return VK_FORMAT_R8G8B8A8_UNORM;
    case 0x26: return VK_FORMAT_R8G8B8A8_SNORM;
    case 0x27: return VK_FORMAT_R8G8B8A8_UINT;
    case 0x28: return VK_FORMAT_R8G8B8A8_SINT;
    case 0x29: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 0x2A: return VK_FORMAT_R16G16B16A16_UNORM;
    case 0x2B: return VK_FORMAT_R16G16B16A16_SNORM;
    case 0x2C: return VK_FORMAT_R16G16B16A16_UINT;
    case 0x2D: return VK_FORMAT_R16G16B16A16_SINT;
    case 0x2E: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case 0x2F: return VK_FORMAT_R32G32B32A32_UINT;
    case 0x30: return VK_FORMAT_R32G32B32A32_SINT;
    case 0x3D: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case 0x69: return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    case 0x3F: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case 0x40: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    case 0x51: return VK_FORMAT_R8_UINT;
    default: return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
}
// 3-component 8/16-bit vertex formats aren't universally supported: read 4 components
static VkFormat vertex_format_ok(VkFormat f) {
    static uint8_t known[256];
    uint32_t i = f < 256 ? f : 0;
    if (!known[i]) {
        VkFormatProperties p;
        vkGetPhysicalDeviceFormatProperties(V->phys, f, &p);
        known[i] = (p.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? 1 : 2;
    }
    if (known[i] == 1) return f;
    switch (f) {
    case VK_FORMAT_R8G8B8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R8G8B8_SNORM: return VK_FORMAT_R8G8B8A8_SNORM;
    case VK_FORMAT_R8G8B8_UINT: return VK_FORMAT_R8G8B8A8_UINT;
    case VK_FORMAT_R8G8B8_SINT: return VK_FORMAT_R8G8B8A8_SINT;
    case VK_FORMAT_R16G16B16_SFLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case VK_FORMAT_R16G16B16_UNORM: return VK_FORMAT_R16G16B16A16_UNORM;
    case VK_FORMAT_R16G16B16_SNORM: return VK_FORMAT_R16G16B16A16_SNORM;
    case VK_FORMAT_R16G16B16_UINT: return VK_FORMAT_R16G16B16A16_UINT;
    case VK_FORMAT_R16G16B16_SINT: return VK_FORMAT_R16G16B16A16_SINT;
    default: return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
}

static VkBlendFactor blend_factor(uint8_t f) {
    switch (f) {
    case 1: return VK_BLEND_FACTOR_ZERO;
    case 2: return VK_BLEND_FACTOR_ONE;
    case 3: return VK_BLEND_FACTOR_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_DST_ALPHA;
    case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9: return VK_BLEND_FACTOR_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 0x10: return VK_BLEND_FACTOR_SRC1_COLOR;
    case 0x11: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case 0x12: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case 0x13: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    case 0x61: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 0x62: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 0x63: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case 0x64: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    default: return VK_BLEND_FACTOR_ONE;
    }
}
static VkBlendOp blend_op(uint8_t e) {
    switch (e) {
    case 2: return VK_BLEND_OP_SUBTRACT;
    case 3: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case 4: return VK_BLEND_OP_MIN;
    case 5: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
    }
}
static VkCompareOp compare_fn(uint32_t f) {
    switch (f) {
    case 1: return VK_COMPARE_OP_NEVER;
    case 2: return VK_COMPARE_OP_LESS;
    case 3: return VK_COMPARE_OP_EQUAL;
    case 4: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case 5: return VK_COMPARE_OP_GREATER;
    case 6: return VK_COMPARE_OP_NOT_EQUAL;
    case 7: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}
static VkStencilOp stencil_op(uint32_t o) {
    switch (o) {
    case 2: return VK_STENCIL_OP_ZERO;
    case 3: return VK_STENCIL_OP_REPLACE;
    case 4: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case 5: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case 6: return VK_STENCIL_OP_INVERT;
    case 7: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case 8: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

// ================================================================== textures
typedef struct {
    VkImage img;
    VkDeviceMemory mem;
    VkFormat fmt;
    VkImageAspectFlags aspect;
    uint32_t w, h, d, layers, levels, samples;
    int is3d, cube, uploaded, gpu;   // gpu: the GPU wrote it (never uploaded from guest memory again)
    int pack;                        // a texture pack's PNG (texpack.c): never uploaded from guest memory
    float sc;                        // render scale: the image is the game's size times sc (fit_scale)
    int bh;                          // Big head mode: 0 not looked at, 1..3 a captain's face, -1 not one
    TexView *views;
} TexBk;

static TexBk *g_dummy2d, *g_dummycube, *g_dummy3d;
static uint64_t g_uploads, g_upload_bytes;

static TexBk *make_image(uint32_t nvnfmt, VkFormat vf, uint32_t target, uint32_t w, uint32_t h, uint32_t d, uint32_t layers,
                         uint32_t levels, uint32_t samples) {
    TexBk *b = calloc(1, sizeof *b);
    b->fmt = vf;
    b->aspect = aspect_of(nvnfmt);
    b->w = w ? w : 1; b->h = h ? h : 1; b->d = d ? d : 1; b->layers = layers ? layers : 1;
    b->levels = levels ? levels : 1; b->samples = samples > 1 ? samples : 1;
    b->is3d = target == 2;
    b->sc = 1;
    // (a 2D array of 6 square layers too: the game views one as a cube, an environment map in Mission stage 1, and a
    // cube view needs this flag; without it the view fell back to 2D and the validation layer flagged every such draw)
    b->cube = (target == 8 || target == 9 || target == 4) && b->layers % 6 == 0 && b->w == b->h && b->samples == 1;
    VkFormatFeatureFlags ff = fmt_features(vf);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (ff & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (ff & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VkImageCreateFlags flags = 0;
    if (b->cube) flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (b->aspect == VK_IMAGE_ASPECT_COLOR_BIT) flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    if (b->is3d) flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = flags,
                            .imageType = target == 0 || target == 3 ? VK_IMAGE_TYPE_1D : b->is3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
                            .format = vf, .extent = {b->w, target == 0 || target == 3 ? 1 : b->h, b->is3d ? b->d : 1},
                            .mipLevels = b->levels, .arrayLayers = b->is3d ? 1 : b->layers,
                            .samples = (VkSampleCountFlagBits)b->samples, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
                            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (b->samples > 1) ci.mipLevels = 1, b->levels = 1;
    VkResult r = vkCreateImage(V->dev, &ci, NULL, &b->img);
    if (r != VK_SUCCESS) {
        LOG("[vk] image %ux%ux%u fmt %#x (vk %d) target %u: vkCreateImage %d\n", w, h, d, nvnfmt, (int)vf, target, (int)r);
        free(b);
        return NULL;
    }
    VkMemoryRequirements rq;
    vkGetImageMemoryRequirements(V->dev, b->img, &rq);
    static uint64_t nimg, img_bytes;
    nimg++;
    img_bytes += rq.size;
    if ((nimg & 255) == 0) LOG("[vk] %llu images made so far, %llu MB\n", (unsigned long long)nimg, (unsigned long long)(img_bytes >> 20));
    b->mem = alloc_mem(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VKC(vkBindImageMemory(V->dev, b->img, b->mem, 0));
    // (into the init buffer: an image first made mid-draw is made inside a render pass, where a layout change isn't
    // allowed - the validation layer's VUID-vkCmdPipelineBarrier-None-09553 / oldLayout-01181)
    VkImageMemoryBarrier ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = b->img,
                               .subresourceRange = {b->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(init_cmd(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    return b;
}

static void upload(NvnTexture *t, TexBk *b);
static void pass_end(void);

// Images by guest address: the game often makes a second NVN texture over the same memory (a render target and the
// texture that samples it). Both must share one image, or the sampler sees a blank copy.
#define ALIAS_N 4096
typedef struct Alias { struct Alias *next; uint64_t addr; NvnTexture *t; TexBk *b; } Alias;
static Alias *g_alias[ALIAS_N];
static uint32_t alias_hash(uint64_t a) { return (uint32_t)((a * 0x9E3779B97F4A7C15ull) >> 52) & (ALIAS_N - 1); }

static int same_shape(const NvnTexture *a, const NvnTexture *b) {
    return a->width == b->width && a->height == b->height && a->levels == b->levels && a->samples == b->samples &&
           a->target == b->target && a->layout.layers == b->layout.layers && a->layout.depth == b->layout.depth;
}

// Where a texture's texels live, for sharing images: its guest address, or (a pool with no guest storage) pool and offset
static uint64_t alias_key(const NvnTexture *t) {
    if (t->addr) return t->addr;
    return t->pool ? (1ull << 63) | ((uint64_t)(uintptr_t)t->pool << 20) ^ t->pool_offset : 0;
}

// the image of a texture (made on first use)
static TexBk *tex_bk(NvnTexture *t) {
    if (!t) return NULL;
    if (t->backend) return t->backend;
    if (!t->layout.fmt) return NULL;
    uint64_t key = alias_key(t);
    if (key) {
        // A live texture of the same shape shares its image. So does a finalized one: the game re-creates its
        // transient render targets every frame over the same memory, and an image each time ran the GPU out of memory.
        Alias *dead = NULL;
        for (Alias *a = g_alias[alias_hash(key)]; a; a = a->next) {
            if (a->addr != key) continue;
            if (same_shape(a->t, t) && tex_format(a->t->format) == tex_format(t->format)) {
                if (a->t->finalized) { if (!dead) dead = a; continue; }
                t->backend = a->b;
                return a->b;
            }
            static int nlog;
            if (nlog++ < 16)
                LOG("[vk] texture %ux%u fmt %#x at %08llx overlaps %ux%u fmt %#x: separate images\n", t->width, t->height,
                    t->format, (unsigned long long)t->addr, a->t->width, a->t->height, a->t->format);
        }
        if (dead) {
            dead->t = t;
            if (!dead->b->gpu) dead->b->uploaded = 0;   // the CPU may have put new texels there: upload again
            dead->b->bh = 0;
            t->backend = dead->b;
            return dead->b;
        }
    }
    VkFormat vf = tex_format(t->format);
    VkFormatFeatureFlags want = is_depth_fmt(t->format) ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (vf == VK_FORMAT_UNDEFINED || !(fmt_features(vf) & want)) {
        static int nlog;
        if (nlog++ < 8) LOG("[vk] texture format %#x (%s) not supported here yet: RGBA8 instead\n", t->format, t->layout.fmt->name);
        vf = VK_FORMAT_R8G8B8A8_UNORM;
    }
    uint32_t layers = t->layout.layers, depth = t->layout.depth;
    TexBk *b = make_image(t->format, vf, t->target, t->width, t->height, depth, layers, t->levels, t->samples);
    if (!b) return NULL;
    if (vf != tex_format(t->format)) b->uploaded = 1;   // (unsupported: left blank)
    t->backend = b;
    if (g_trace) LOG("[trace]   new image for %ux%u fmt %#x levels %u at %08llx (texture %p, id %llu)\n", t->width, t->height, t->format,
                     t->levels, (unsigned long long)t->addr, (void *)t, (unsigned long long)t->debug_id);
    if (key) {
        Alias *a = calloc(1, sizeof *a);
        a->addr = key; a->t = t; a->b = b;
        a->next = g_alias[alias_hash(key)];
        g_alias[alias_hash(key)] = a;
    }
    return b;
}

static int srgb_fmt(uint32_t f) { return f == 0x37 || f == 0x38 || (f >= 0x45 && f <= 0x48) || f == 0x4E || (f >= 0x87 && f <= 0x94) || f == 0x9A || f == 0x9B; }
// A texture pack's image for t (texpack.c), or NULL: 2D textures (or one-layer arrays: font sheets) the CPU filled, first used by a draw and not
// sharing memory with a render target. RGBA8 at the PNG's size (sRGB if the game's is), mipmaps made by blits when the
// game's texture has them. Not in the alias table: guest writes never reach it, and one image serves every texture
// with that hash. shortcut: the PNG loads on the render thread at first use (a hitch); a loader thread if packs grow.
static TexBk *pack_bk(NvnTexture *t) {
    if (!texpack_active() || !t->addr || !t->layout.fmt || (t->target != 1 && t->target != 4 && t->target != 7) || t->layout.layers > 1 ||
        t->samples > 1 || aspect_of(t->format) != VK_IMAGE_ASPECT_COLOR_BIT)
        return NULL;
    for (Alias *a = g_alias[alias_hash(t->addr)]; a; a = a->next) if (a->addr == t->addr) return NULL;
    void *px = NULL;
    uint32_t w = 0, h = 0;
    void **slot = texpack_find(t, &px, &w, &h);
    if (!slot) return NULL;
    if (*slot) return *slot;
    uint32_t lv = 1;
    if (t->levels > 1) for (uint32_t m = w > h ? w : h; m > 1; m >>= 1) lv++;
    TexBk *b = make_image(0x25, srgb_fmt(t->format) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, 1, w, h, 1, 1, lv, 1);
    void *dst;
    VkDeviceSize off = 0;
    if (b) pass_end(), off = ring_alloc((VkDeviceSize)w * h * 4, 16, &dst);
    if (!b || off == UINT64_MAX) { free(px); return NULL; }   // (the frame's memory is full: tried again next use)
    memcpy(dst, px, (size_t)w * h * 4);
    free(px);
    VkBufferImageCopy r = {.bufferOffset = off, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
    vkCmdCopyBufferToImage(cmd(), FRC->ring.buf, b->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    for (uint32_t i = 1; i < lv; i++) {
        barrier_all();
        int32_t sw = (int32_t)(w >> (i - 1)), sh = (int32_t)(h >> (i - 1));
        VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1}, .srcOffsets = {{0, 0, 0}, {sw ? sw : 1, sh ? sh : 1, 1}},
                          .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1},
                          .dstOffsets = {{0, 0, 0}, {sw > 1 ? sw / 2 : 1, sh > 1 ? sh / 2 : 1, 1}}};
        vkCmdBlitImage(cmd(), b->img, VK_IMAGE_LAYOUT_GENERAL, b->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
    }
    barrier_all();
    b->uploaded = b->pack = 1;
    g_uploads++;
    return *slot = b;
}

// the image of a texture a draw samples: a pack's, else its own
static TexBk *sampled_bk(NvnTexture *t) {
    TexBk *b = t && !t->backend ? pack_bk(t) : NULL;
    if (b) t->backend = b;
    return b ? b : tex_bk(t);
}

static VkImageViewType view_type(TexBk *b, int textype) {
    if (b->is3d) return VK_IMAGE_VIEW_TYPE_3D;                 // (2D-array views of a 3D image are for targets only)
    switch (textype) {
    case TEXTYPE_1D: return VK_IMAGE_VIEW_TYPE_1D;
    case TEXTYPE_1D_ARRAY: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
    case TEXTYPE_3D: return b->is3d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    case TEXTYPE_CUBE: return b->cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
    case TEXTYPE_CUBE_ARRAY: return b->cube ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case TEXTYPE_2D_ARRAY: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    default: return VK_IMAGE_VIEW_TYPE_2D;
    }
}

static VkImageView get_view(TexBk *b, VkImageViewType type, VkFormat fmt, uint32_t lv0, uint32_t nlv, uint32_t ly0,
                            uint32_t nly, VkComponentMapping sw, VkImageAspectFlags aspect) {
    // A 3D image: sampled whole; as a target, one depth slice through a 2D-array view (the game draws its 8x8x8
    // colour-grading LUTs with 8 targets, one slice each).
    if (b->is3d && type != VK_IMAGE_VIEW_TYPE_3D && type != VK_IMAGE_VIEW_TYPE_2D_ARRAY) { type = VK_IMAGE_VIEW_TYPE_3D; ly0 = 0; nly = 1; }
    if (!b->is3d && type == VK_IMAGE_VIEW_TYPE_3D) type = VK_IMAGE_VIEW_TYPE_2D;
    if (type == VK_IMAGE_VIEW_TYPE_2D || type == VK_IMAGE_VIEW_TYPE_1D) nly = 1;
    if (type == VK_IMAGE_VIEW_TYPE_CUBE) nly = 6;
    if (type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) nly -= nly % 6;
    uint32_t nlayer = !b->is3d ? b->layers : type == VK_IMAGE_VIEW_TYPE_3D ? 1 : (b->d >> lv0) ? b->d >> lv0 : 1;
    if (ly0 + nly > nlayer) { ly0 = 0; nly = type == VK_IMAGE_VIEW_TYPE_2D_ARRAY && b->is3d ? 1 : nlayer; }
    if (lv0 >= b->levels) lv0 = b->levels - 1;
    if (!nlv || lv0 + nlv > b->levels) nlv = b->levels - lv0;
    uint32_t key[6] = {(uint32_t)type, (uint32_t)fmt, lv0 | nlv << 8 | (uint32_t)aspect << 16, ly0 | nly << 16,
                       (uint32_t)sw.r | sw.g << 8 | sw.b << 16 | sw.a << 24, 0};
    for (TexView *v = b->views; v; v = v->next)
        if (!memcmp(v->key, key, sizeof key)) return v->v;
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = b->img, .viewType = type,
                                .format = fmt, .components = sw, .subresourceRange = {aspect, lv0, nlv, ly0, nly}};
    VkImageView view;
    VkResult r = vkCreateImageView(V->dev, &ci, NULL, &view);
    if (r != VK_SUCCESS) {
        static int nlog;
        if (nlog++ < 8) LOG("[vk] image view type %d fmt %d: %d\n", (int)type, (int)fmt, (int)r);
        return VK_NULL_HANDLE;
    }
    TexView *v = calloc(1, sizeof *v);
    memcpy(v->key, key, sizeof key);
    v->v = view;
    v->next = b->views;
    b->views = v;
    return view;
}

static const VkComponentMapping IDENTITY = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                            VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};

// a sampled view of texture t through NVN view v (may be NULL) as shader texture type `textype`
static VkImageView sample_view(NvnTexture *t, const NvnTextureView *v, int textype) {
    TexBk *b = sampled_bk(t);
    if (!b) return VK_NULL_HANDLE;
    if (!b->uploaded && !b->gpu) upload(t, b);
    VkFormat fmt = b->fmt;
    if (v && (v->setmask & 4) && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT) {
        VkFormat vf = tex_format(v->format);
        if (vf != VK_FORMAT_UNDEFINED && fmt == tex_format(t->format)) fmt = vf;   // (compatible formats assumed)
    }
    uint32_t lv0 = v && (v->setmask & 1) ? v->base_level : 0, nlv = v && (v->setmask & 1) ? v->num_levels : 0;
    uint32_t ly0 = v && (v->setmask & 2) ? v->min_layer : 0, nly = v && (v->setmask & 2) && v->num_layers ? v->num_layers : b->layers - (ly0 < b->layers ? ly0 : 0);
    VkComponentMapping sw = IDENTITY;
    VkImageAspectFlags aspect = b->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : b->aspect;
    if (b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && b->samples == 1) {
        const uint8_t *s = v && (v->setmask & 8) ? v->swizzle : t->swizzle;
        uint8_t c[4];
        for (int i = 0; i < 4; i++) c[i] = s[i] <= 5 ? s[i] : (uint8_t)(2 + i);
        if (c[0] || c[1] || c[2] || c[3]) {
            if (alpha_one(t->format)) for (int i = 0; i < 4; i++) if (c[i] == 5) c[i] = 1;
            sw = (VkComponentMapping){(VkComponentSwizzle)(c[0] + 1), (VkComponentSwizzle)(c[1] + 1),
                                      (VkComponentSwizzle)(c[2] + 1), (VkComponentSwizzle)(c[3] + 1)};
        } else if (alpha_one(t->format)) sw.a = VK_COMPONENT_SWIZZLE_ONE;
    }
    return get_view(b, view_type(b, textype), fmt, lv0, nlv, ly0, nly, sw, aspect);
}

// an attachment view: one level and layer
static VkImageView target_view(NvnTexture *t, const NvnTextureView *v, TexBk **out) {
    TexBk *b = tex_bk(t);
    *out = b;
    if (!b) return VK_NULL_HANDLE;
    // a target starts with what the game put in its memory, as on the console (the radar's explored-area mask is
    // drawn into with MIN blending, so starting at 0 kept it black). Colour only: raw Z24S8 doesn't fit Vulkan's
    // depth layout. Virtual pools have no guest storage.
    if (!b->uploaded && !b->gpu && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && t->pool && t->pool->storage) upload(t, b);
    b->gpu = 1;
    b->uploaded = 1;
    uint32_t lv = v &&(v->setmask & 1) ? v->base_level : 0, ly = v && (v->setmask & 2) ? v->min_layer : 0;
    return get_view(b, b->is3d ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, b->fmt, lv, 1, ly, 1, IDENTITY, b->aspect);
}

static void pass_end(void);

// guest texels -> image: every level and layer (block-linear -> linear in the ring, then a buffer copy)
static void upload(NvnTexture *t, TexBk *b) {
    b->uploaded = 1;
    if (b->pack || !t->addr || !t->layout.fmt) return;
    pass_end();
    const FormatInfo *fi = t->layout.fmt;
    uint64_t layer_size = tegra_layer_size(&t->layout);
    uint32_t nlayers = b->is3d ? 1 : b->layers;
    VkBufferImageCopy regs[16 * 8];
    int nreg = 0;
    for (uint32_t ly = 0; ly < nlayers; ly++) {
        for (uint32_t lv = 0; lv < b->levels && lv < 16; lv++) {
            LevelLayout l = tegra_level(&t->layout, lv);
            uint64_t n = (uint64_t)l.wb * l.hb * l.d * fi->bpb;
            void *dst;
            VkDeviceSize off = ring_alloc(n, 16, &dst);
            if (off == UINT64_MAX) { b->uploaded = 0; return; }
            const uint8_t *src = rt_mem + t->addr + ly * layer_size + l.offset;
            if (t->stride && lv == 0) {                        // linear (pitch) texture
                for (uint32_t y = 0; y < l.hb; y++) memcpy((uint8_t *)dst + (uint64_t)y * l.wb * fi->bpb, src + y * t->stride, (size_t)l.wb * fi->bpb);
            } else {
                tegra_deswizzle(src, dst, l.wb, l.hb, l.d, fi->bpb, l.block_height_log2, l.block_depth_log2);
            }
            g_upload_bytes += n;
            VkBufferImageCopy *r = &regs[nreg++];
            *r = (VkBufferImageCopy){.bufferOffset = off, .bufferRowLength = l.wb * fi->bw, .bufferImageHeight = l.hb * fi->bh,
                                     .imageSubresource = {b->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : b->aspect, lv, b->is3d ? 0 : ly, 1},
                                     .imageExtent = {l.w ? l.w : 1, l.h ? l.h : 1, b->is3d ? (l.d ? l.d : 1) : 1}};
            if (nreg == (int)(sizeof regs / sizeof regs[0])) {
                vkCmdCopyBufferToImage(cmd(), FRC->ring.buf, b->img, VK_IMAGE_LAYOUT_GENERAL, (uint32_t)nreg, regs);
                nreg = 0;
            }
        }
    }
    if (b->aspect != VK_IMAGE_ASPECT_COLOR_BIT && b->aspect != VK_IMAGE_ASPECT_DEPTH_BIT) nreg = 0;  // (depth-stencil: later)
    if (nreg) vkCmdCopyBufferToImage(cmd(), FRC->ring.buf, b->img, VK_IMAGE_LAYOUT_GENERAL, (uint32_t)nreg, regs);
    barrier_all();
    g_uploads++;
}

void render_texture_written(NvnTexture *t) {
    if (t && t->backend) { TexBk *b = t->backend; b->uploaded = 0; b->gpu = 0; }
}

// Textures the CPU fills (not the GPU) overlapping [addr, +size) upload again before their next use. Runs on the
// game's thread while the renderer may add aliases: entries are only ever pushed at a bucket's head, so a walk sees
// a consistent list.
void render_range_written(uint32_t addr, uint32_t size) {
    if (!size) return;
    uint64_t lo = addr, hi = (uint64_t)addr + size;
    for (int i = 0; i < ALIAS_N; i++)
        for (Alias *a = g_alias[i]; a; a = a->next) {
            if (a->addr >> 63 || a->b->gpu || !a->b->uploaded) continue;
            uint64_t end = a->addr + tegra_total_size(&a->t->layout);
            if (a->addr < hi && end > lo) a->b->uploaded = 0;
        }
}

// ================================================================== samplers
typedef struct { NvnSamplerDesc d; VkSampler s; int raise; } SampEnt;
static SampEnt *g_samp;
static int g_nsamp, g_capsamp;
static VkSampler g_default_sampler;

#define SAMP_H 4096                                            // hash -> index + 1 (linear probing; samplers are few)
static int g_samp_h[SAMP_H];
static uint32_t samp_hash(const NvnSamplerDesc *d) {
    const uint32_t *w = (const uint32_t *)d;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < offsetof(NvnSamplerDesc, backend) / 4; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}
int ini_get(const char *key, char *out, size_t n);
// [Graphics] tex_filter: af2 .. af16 raise mipmapped, filtered samplers to that anisotropy (read once: samplers are kept)
static float aniso_wanted(void) {
    static float af = -1;
    if (af < 0) {
        char v[16] = "";
        ini_get("tex_filter", v, sizeof v);
        af = !_strnicmp(v, "af", 2) ? (float)atoi(v + 2) : 1;
        if (af > V->props.limits.maxSamplerAnisotropy) af = V->props.limits.maxSamplerAnisotropy;
        if (af > 1) LOG("[vk] texture filtering: anisotropic %gx\n", af);
    }
    return af;
}
// raise: tex_filter may raise this lookup's anisotropy (the texture is 2D with mip levels; a render target or a
// single-level texture keeps the game's: raised, their screen-space lookups speckled the decals and light discs)
static VkSampler make_sampler(const NvnSamplerDesc *d, int raise) {
    uint32_t h = (samp_hash(d) ^ (uint32_t)raise) & (SAMP_H - 1);
    for (; g_samp_h[h]; h = (h + 1) & (SAMP_H - 1))
        if (g_samp[g_samp_h[h] - 1].raise == raise && !memcmp(&g_samp[g_samp_h[h] - 1].d, d, offsetof(NvnSamplerDesc, backend))) return g_samp[g_samp_h[h] - 1].s;
    if (g_nsamp >= SAMP_H / 2) FATAL("[vk] over %d samplers\n", SAMP_H / 2);
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = d->mag_filter == 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    uint32_t mf = d->min_filter;
    si.minFilter = (mf == 1 || mf == 3 || mf == 5) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.mipmapMode = mf == 4 || mf == 5 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkSamplerAddressMode m[3];
    int border = 0;
    for (int i = 0; i < 3; i++) {
        switch (d->wrap[i]) {
        case 0: case 7: m[i] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; break;
        case 2: case 3: m[i] = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; break;
        case 4: case 5: m[i] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; border = 1; break;
        case 6: m[i] = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; break;
        default: m[i] = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    }
    si.addressModeU = m[0]; si.addressModeV = m[1]; si.addressModeW = m[2];
    si.minLod = d->lod_min;
    si.maxLod = d->lod_max > 1000 ? VK_LOD_CLAMP_NONE : d->lod_max;
    if (mf <= 1) si.maxLod = si.minLod + 0.25f;                // not mipmapped: the base level
    if (si.maxLod < si.minLod) si.maxLod = si.minLod;
    si.mipLodBias = d->lod_bias;
    if (d->max_aniso > 1) { si.anisotropyEnable = VK_TRUE; si.maxAnisotropy = fminf(d->max_aniso, 16); }
    float af = aniso_wanted();
    if (raise && af > 1 && mf >= 2 && si.minFilter == VK_FILTER_LINEAR && !d->compare_mode && af > si.maxAnisotropy)
        si.anisotropyEnable = VK_TRUE, si.maxAnisotropy = af;
    if (d->compare_mode) { si.compareEnable = VK_TRUE; si.compareOp = compare_fn(d->compare_func); }
    if (border) {
        const float *c = d->border;
        si.borderColor = c[3] == 0 ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK
                         : (c[0] == 1 && c[1] == 1 && c[2] == 1) ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    }
    VkSampler s;
    VKC(vkCreateSampler(V->dev, &si, NULL, &s));
    if (g_nsamp == g_capsamp) { g_capsamp = g_capsamp ? g_capsamp * 2 : 64; g_samp = realloc(g_samp, g_capsamp * sizeof *g_samp); }
    g_samp[g_nsamp].d = *d, g_samp[g_nsamp].raise = raise;
    g_samp[g_nsamp++].s = s;
    g_samp_h[h] = g_nsamp;
    return s;
}

// ================================================================== state
typedef struct { uint64_t addr, size; } Range;
static struct {
    NvnProgram *prog;
    uint8_t blend[8][8];
    uint32_t chmask;
    uint8_t color[4], ds[8], poly[4], ms[0x18];
    uint32_t attrib[32], stream[32][2];
    int nattrib, nstream;
    Range vb[32], ubo[6][18], ssbo[6][16];
    uint64_t tex[6][32];
    NvnDescPool *tpool, *spool;
    NvnTexture *color_t[8];
    NvnTextureView cview[8];
    uint8_t has_cview[8];
    int ncolor;
    NvnTexture *depth_t;
    NvnTextureView dview;
    uint8_t has_dview;
    float vp[4], dr[2], blendc[4], poly_offset[3], line_width;
    int32_t sc[4];
    uint32_t st_ref[2], st_wmask[2], st_vmask[2], prim_restart, restart_index;
} st;

static void state_defaults(void) {
    memset(&st, 0, sizeof st);
    for (int i = 0; i < 8; i++) { uint8_t b[8] = {(uint8_t)i, 2, 1, 2, 1, 1, 1, 0}; memcpy(st.blend[i], b, 8); }
    st.chmask = 0xFFFFFFFF;
    st.color[1] = 3; st.color[2] = 8;
    uint8_t ds[8] = {0, 1, 2, 0, 0x88, 0x11, 0x11, 0x11};
    memcpy(st.ds, ds, 8);
    st.poly[1] = 1; st.poly[2] = 2;
    st.sc[2] = st.sc[3] = 0x7FFFFFFF;
    st.dr[1] = 1;
    st.line_width = 1;
    st.st_wmask[0] = st.st_wmask[1] = st.st_vmask[0] = st.st_vmask[1] = 0xFF;
}

// ================================================================== render scale
// [Graphics] render_scale (1, 1.5, 2, 3, 4 or window: the window's height / 720) draws the game's screen-shaped render
// targets (2D, 16:9 within 4%: 1280x720 down to its 20x11 luminance chain) that many times larger; shadows=2 draws
// the sun's shadow map (the only 1024x2048 DEPTH16 target in the Story area and Mission 1) twice as large. An image
// becomes scaled when the game first renders into it (fit_scale; it starts at the game's size). The translated
// shaders read fragment positions, texel fetches and size queries in the game's units through the rscale table
// (rscale_table). shortcut: constant texel offsets (textureOffset) stay in the larger image's texels, so a blur or PCF
// tap reaches 1/sc as far; scaling the offsets needs integer scales; upgrade if a scaled blur looks too sharp.
static float g_rs = 1, g_shadow_sc = 1;
static int g_rs_window, g_up_off = 1;   // g_up_off: [Graphics] upscale=off (the default): never drawn below the window's size
static uint32_t g_win_h = 720, g_win_w = 1280;
static float rs_now(void) {
    float s = (float)g_win_h / 720.0f;
    s = s < 1 ? 1 : s > 4 ? 4 : s;
    return g_rs_window || (g_up_off && g_rs < s) ? s : g_rs;
}
static float want_scale(const NvnTexture *t) {
    if ((t->target != 1 && t->target != 4) || t->samples > 1) return 1;
    if (g_shadow_sc > 1 && t->format == 0x32 && t->width == 1024 && t->height == 2048) return g_shadow_sc;
    float s = rs_now();
    long d = (long)t->width * 9 - (long)t->height * 16;
    if (s > 1 && t->width >= 16 && labs(d) <= (long)t->width * 9 / 25) return s;
    return 1;
}
static uint32_t scaled(uint32_t n, float s) { return s == 1 ? n : (uint32_t)ceilf((float)n * s); }
// a render target's image at the wanted scale: a new image (the old one's colour blitted in, so a setting change
// keeps the picture), the old one destroyed when no frame uses it
static void fit_scale(NvnTexture *t) {
    TexBk *b = tex_bk(t);
    if (!b || b->pack) return;
    float s = want_scale(t);
    if (b->sc == s || g_ngrave == 256) return;
    TexBk *n = make_image(t->format, b->fmt, t->target, scaled(t->width, s), scaled(t->height, s), t->layout.depth,
                          t->layout.layers, b->levels, t->samples);
    if (!n) return;
    if (b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && b->samples == 1) {
        if (!b->uploaded && !b->gpu && t->pool && t->pool->storage) upload(t, b);   // (as target_view would)
        for (uint32_t l = 0; l < b->levels && l < n->levels; l++) {
            int32_t sw = (int32_t)(b->w >> l), sh = (int32_t)(b->h >> l), dw = (int32_t)(n->w >> l), dh = (int32_t)(n->h >> l);
            VkImageBlit bl = {{b->aspect, l, 0, b->layers}, {{0, 0, 0}, {sw ? sw : 1, sh ? sh : 1, 1}},
                              {b->aspect, l, 0, b->layers}, {{0, 0, 0}, {dw ? dw : 1, dh ? dh : 1, 1}}};
            vkCmdBlitImage(cmd(), b->img, VK_IMAGE_LAYOUT_GENERAL, n->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
        }
        barrier_all();
    }
    g_grave[g_ngrave++] = (Grave){b->img, b->mem, b->views, g_opens};
    g_grave_adds++;
    b->img = n->img, b->mem = n->mem, b->w = n->w, b->h = n->h, b->views = NULL, b->sc = s, b->gpu = b->uploaded = 1;
    free(n);
    static int nlog;
    if (nlog++ < 64) LOG("[vk] render target %ux%u fmt %#x drawn at %gx: %ux%u\n", t->width, t->height, t->format, s, b->w, b->h);
}

// ================================================================== render passes
static struct {
    int active;
    VkExtent2D ext;
    VkFormat color[8], depth, stencil;
    uint32_t ncolor, samples;
    TexBk *cb[8], *db;
    float sc;                  // the attachments' render scale
} pass;
static uint64_t g_passes;

static void pass_end(void) {
    if (!pass.active) return;
    vkCmdEndRendering(cmd());
    barrier_all();
    pass.active = 0;
}

static int pass_begin(void) {
    if (pass.active) return 1;
    VkRenderingAttachmentInfo ca[8] = {{0}}, da = {0}, sa = {0};
    uint32_t w = 0x7FFFFFFF, h = 0x7FFFFFFF;
    memset(pass.color, 0, sizeof pass.color);
    pass.depth = pass.stencil = VK_FORMAT_UNDEFINED;
    pass.samples = 1;
    int any = 0;
    for (int i = 0; i < st.ncolor; i++) {
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        if (!st.color_t[i]) continue;
        TexBk *b;
        fit_scale(st.color_t[i]);
        VkImageView v = target_view(st.color_t[i], st.has_cview[i] ? &st.cview[i] : NULL, &b);
        if (!v) continue;
        uint32_t lv = st.has_cview[i] && (st.cview[i].setmask & 1) ? st.cview[i].base_level : 0;
        ca[i].imageView = v;
        ca[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        static int probe = -1;                                 // KOPPILE_VK_PROBE=1: passes start magenta (debugging)
        if (probe < 0) probe = getenv("KOPPILE_VK_PROBE") != NULL;
        if (probe) ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, ca[i].clearValue.color = (VkClearColorValue){{1, 0, 1, 1}};
        pass.color[i] = b->fmt;
        pass.samples = b->samples;
        pass.cb[i] = b;
        uint32_t bw = b->w >> lv, bh = b->h >> lv;
        if (bw < w) w = bw ? bw : 1;
        if (bh < h) h = bh ? bh : 1;
        any = 1;
    }
    pass.sc = 0;
    for (int i = 0; i < st.ncolor; i++) if (pass.cb[i] && st.color_t[i] && st.color_t[i]->backend == pass.cb[i]) { pass.sc = pass.cb[i]->sc; break; }
    if (st.depth_t) {
        TexBk *b;
        fit_scale(st.depth_t);
        VkImageView v = target_view(st.depth_t, st.has_dview ? &st.dview : NULL, &b);
        if (v) {
            uint32_t lv = st.has_dview && (st.dview.setmask & 1) ? st.dview.base_level : 0;
            VkRenderingAttachmentInfo a = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v,
                                           .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                           .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
            if (b->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) { da = a; pass.depth = b->fmt; }
            if (b->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) { sa = a; pass.stencil = b->fmt; }
            pass.db = b;
            pass.samples = b->samples;
            if (!pass.sc) pass.sc = b->sc;
            else if (b->sc != pass.sc) {
                static int nlog;
                if (nlog++ < 8) LOG("[vk] a pass's targets at different scales (%g, %g)\n", pass.sc, b->sc);
            }
            if ((b->w >> lv) < w) w = (b->w >> lv) ? b->w >> lv : 1;
            if ((b->h >> lv) < h) h = (b->h >> lv) ? b->h >> lv : 1;
            any = 1;
        }
    }
    if (!any) return 0;
    if (!pass.sc) pass.sc = 1;
    pass.ext = (VkExtent2D){w, h};
    pass.ncolor = (uint32_t)st.ncolor;
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = (uint32_t)st.ncolor, .pColorAttachments = ca,
                          .pDepthAttachment = da.imageView ? &da : NULL, .pStencilAttachment = sa.imageView ? &sa : NULL};
    if (!g_cas_rec) mark(cmd(), "pass", g_passes);
    vkCmdBeginRendering(cmd(), &ri);
    pass.active = 1;
    g_passes++;
    return 1;
}

// the scissor rectangle inside the pass
static VkRect2D scissor_rect(void) {
    int64_t x0 = st.sc[0], y0 = st.sc[1], x1 = x0 + (int64_t)st.sc[2], y1 = y0 + (int64_t)st.sc[3];
    if (pass.sc != 1 && pass.sc > 0) {   // (render scale: the game's pixels -> the image's)
        float k = pass.sc;
        x0 = (int64_t)floorf((float)x0 * k), y0 = (int64_t)floorf((float)y0 * k);
        x1 = x1 >= 0x7FFFFFFF ? x1 : (int64_t)ceilf((float)x1 * k), y1 = y1 >= 0x7FFFFFFF ? y1 : (int64_t)ceilf((float)y1 * k);
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > pass.ext.width) x1 = pass.ext.width;
    if (y1 > pass.ext.height) y1 = pass.ext.height;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    return (VkRect2D){{(int32_t)x0, (int32_t)y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
}

// ================================================================== guest data for a draw
// Per frame, guest ranges already copied (vertex / index / constant data): address and size -> ring offset
#define DD_N 8192
typedef struct { uint64_t addr, size, pad, off; uint64_t gen; } DdEnt;
static DdEnt g_dd[DD_N], g_gd[DD_N];   // g_dd: the command buffer's ring; g_gd: the game frame's geometry (geo_copy)
static uint64_t g_dd_gen = 1;
static void dedupe_reset(void) { g_dd_gen++; }

// Vertices and indices go into a geometry ring that lasts a whole game frame (3 in turn), shared by the frame's own
// draws and frame interpolation's replays of it: a replay copies no geometry (it was ~2.8 ms of each), and draws the
// frame's own (the game may already be writing the next one's). render_geo_next starts a frame's ring; it is reused
// only once the GPU has done the last submission that could read it, else that frame copies into the ring as before.
#define GEO_N 3
#define GEO_SIZE (64ull << 20)
static Ring g_geo[GEO_N];
static uint64_t g_geo_last[GEO_N];   // the last submission that may read each
static int g_geo_cur, g_geo_ok;
static uint64_t g_geo_gen = 1;

static uint64_t g_copy_bytes, g_vtx_bytes, g_idx_bytes;   // copied into the ring (KOPPILE_VK_PROFILE's line)
static VkDeviceSize table_copy(DdEnt *t, uint64_t gen, Ring *r, uint64_t addr, uint64_t size, uint64_t pad_to) {
    if (pad_to < size) pad_to = size;
    uint32_t h = (uint32_t)((addr * 0x9E3779B97F4A7C15ull) >> 51) & (DD_N - 1);
    for (int k = 0; k < 8; k++) {
        uint32_t i = (h + k) & (DD_N - 1);
        if (t[i].gen == gen && t[i].addr == addr && t[i].size >= size && t[i].pad >= pad_to) return t[i].off;
    }
    void *p;
    VkDeviceSize off = r ? ring_alloc_in(r, pad_to, 256, &p) : ring_alloc(pad_to, 256, &p);
    if (off == UINT64_MAX) return off;
    if (addr && addr + size <= 0x100000000ull) memcpy(p, rt_mem + addr, size);
    else size = 0;
    if (pad_to > size) memset((uint8_t *)p + size, 0, pad_to - size);
    g_copy_bytes += pad_to;
    for (int k = 0; k < 8; k++) {
        uint32_t i = (h + k) & (DD_N - 1);
        if (t[i].gen != gen || k == 7) {
            t[i].addr = addr; t[i].size = size; t[i].pad = pad_to; t[i].off = off; t[i].gen = gen;
            break;
        }
    }
    return off;
}
static VkDeviceSize guest_copy(uint64_t addr, uint64_t size, uint64_t pad_to) {
    static int nodd = -1;                                      // KOPPILE_VK_NO_DEDUPE=1: every copy fresh (debugging)
    if (nodd < 0) nodd = getenv("KOPPILE_VK_NO_DEDUPE") != NULL;
    if (nodd) g_dd_gen++;
    return table_copy(g_dd, g_dd_gen, NULL, addr, size, pad_to);
}
// bytes already on the host (gmem_snap's) into the command buffer's ring
static VkDeviceSize snap_copy(const void *src, uint64_t size, uint64_t pad_to) {
    void *p;
    if (pad_to < size) pad_to = size;
    VkDeviceSize off = ring_alloc(pad_to, 256, &p);
    if (off == UINT64_MAX) return off;
    memcpy(p, src, size);
    if (pad_to > size) memset((uint8_t *)p + size, 0, pad_to - size);
    g_copy_bytes += pad_to;
    return off;
}
static const void *gmem_snap(uint64_t addr, uint64_t size);
// vertex data: into the frame's geometry ring (*buf), or the command buffer's ring when that can't be used or is full
static VkDeviceSize geo_copy(uint64_t addr, uint64_t size, uint64_t pad_to, VkBuffer *buf) {
    if (g_geo_ok) {
        VkDeviceSize off = table_copy(g_gd, g_geo_gen, &g_geo[g_geo_cur], addr, size, pad_to);
        if (off != UINT64_MAX) { *buf = g_geo[g_geo_cur].buf; return off; }
    }
    *buf = FRC->ring.buf;
    return guest_copy(addr, size, pad_to);
}
// (render thread) waits until the GPU has done submission k; 0 when it isn't submitted yet
static int submission_done(uint64_t k) {
    if (!k) return 1;
    if (k > g_submits) return 0;
    for (int i = 0; i < FRAMES; i++)
        if (fr[i].subno == k && !fr[i].open) {                 // (open again: cmd() waited for it before)
            double t0 = now_ms();
            VKC(vkWaitForFences(V->dev, 1, &fr[i].fence, VK_TRUE, UINT64_MAX));
            g_wait_total_ms += now_ms() - t0;
        }
    return 1;                                                  // (its slot was reused since: done)
}
// (exec.c, after a game frame's present and its in-betweens) the next game frame's geometry ring
void render_geo_next(void) {
    g_serial++;
    if (g_state != 1) return;
    g_geo_last[g_geo_cur] = g_submits + (fr[cur].open ? 1 : 0);
    g_geo_cur = (g_geo_cur + 1) % GEO_N;
    g_geo[g_geo_cur].used = 0;
    g_geo_gen++;
    g_geo_ok = submission_done(g_geo_last[g_geo_cur]);
    static int told;
    if (!g_geo_ok && told++ < 4) LOG("[vk] geometry ring %d still in an unsubmitted command buffer: this frame copies as before\n", g_geo_cur);
}

// Indices (u16 / u32) into the ring with their lowest and highest vertex (restarts left out), once a frame per
// (address, count, type, restart): the guest's indices are read once, in the same pass as the copy. Reading them was
// the cost (cold memory), not writing the ring.
#define IX_N 4096
static struct { uint64_t addr, gen, off; uint32_t count, type, mn, mx; VkBuffer buf; } g_ix[IX_N];
static VkDeviceSize index_copy(uint64_t addr, uint32_t count, int itype, int restart, uint32_t *mn, uint32_t *mx, VkBuffer *buf) {
    uint32_t type = (uint32_t)itype | (uint32_t)restart << 4 | (uint32_t)g_geo_ok << 5;
    uint64_t gen = g_geo_ok ? g_geo_gen : g_dd_gen;           // (type tells the two generations apart)
    uint32_t h = (uint32_t)(((addr ^ (uint64_t)count << 32) * 0x9E3779B97F4A7C15ull) >> 52) & (IX_N - 1);
    for (int k = 0; k < 4; k++) {
        uint32_t i = (h + k) & (IX_N - 1);
        if (g_ix[i].gen == gen && g_ix[i].addr == addr && g_ix[i].count == count && g_ix[i].type == type) {
            *mn = g_ix[i].mn, *mx = g_ix[i].mx, *buf = g_ix[i].buf;
            return g_ix[i].off;
        }
    }
    uint64_t sz = (uint64_t)count << itype;
    void *p;
    VkDeviceSize off = g_geo_ok ? ring_alloc_in(&g_geo[g_geo_cur], (sz + 3) & ~3ull, 256, &p) : UINT64_MAX;
    *buf = g_geo[g_geo_cur].buf;
    if (off == UINT64_MAX) {                                   // (the geometry ring is full or can't be used)
        type &= ~(1u << 5), gen = g_dd_gen;
        off = ring_alloc((sz + 3) & ~3ull, 256, &p);
        *buf = FRC->ring.buf;
    }
    if (off == UINT64_MAX) return off;
    g_copy_bytes += (sz + 3) & ~3ull;
    uint32_t lo = UINT32_MAX, hi = 0;
    if (itype == 1) {
        const uint16_t *restrict s16 = (const uint16_t *)(rt_mem + (uint32_t)addr);
        uint16_t *restrict d16 = p;                            // (write-combined: written once in order)
        for (uint32_t j = 0; j < count; j++) {
            uint32_t v = s16[j], r = restart && v == 0xFFFF;   // (plain min / max of masked values: vectorized)
            d16[j] = (uint16_t)v;
            uint32_t vh = r ? 0 : v, vl = r ? UINT32_MAX : v;
            hi = vh > hi ? vh : hi;
            lo = vl < lo ? vl : lo;
        }
    } else {
        const uint32_t *restrict s32 = (const uint32_t *)(rt_mem + (uint32_t)addr);
        uint32_t *restrict d32 = p;
        for (uint32_t j = 0; j < count; j++) {
            uint32_t v = s32[j], r = restart && v == 0xFFFFFFFF;
            d32[j] = v;
            uint32_t vh = r ? 0 : v, vl = r ? UINT32_MAX : v;
            hi = vh > hi ? vh : hi;
            lo = vl < lo ? vl : lo;
        }
    }
    uint32_t i = h;                                            // (the first free of the 4, else the first)
    for (int k = 0; k < 4; k++) if (g_ix[(h + k) & (IX_N - 1)].gen != gen) { i = (h + k) & (IX_N - 1); break; }
    g_ix[i].addr = addr, g_ix[i].gen = gen, g_ix[i].off = off, g_ix[i].count = count, g_ix[i].type = type, g_ix[i].buf = *buf;
    g_ix[i].mn = *mn = lo, g_ix[i].mx = *mx = hi;
    return off;
}

// A uniform buffer of a draw (stage 0 vertex, 1 fragment; slot: the NVN binding; used: the bytes the shader reads):
// frame interpolation logs it with the frame, and a replay gets the logged or blended copy instead of guest memory.
static VkDeviceSize ubo_copy(int stage, int slot, uint64_t addr, uint64_t size, uint64_t pad_to, uint64_t used) {
    if (!addr || !size || addr + size > 0x100000000ull) return guest_copy(addr, size, pad_to);
    const uint8_t *src = rt_mem + addr, *p = interp_cbuf(stage, 0, slot, src, size, used);
    if (p == src) return guest_copy(addr, size, pad_to);
    if (pad_to < size) pad_to = size;
    void *d;
    VkDeviceSize off = ring_alloc(pad_to, 256, &d);
    if (off == UINT64_MAX) return off;
    memcpy(d, p, size);
    if (pad_to > size) memset((uint8_t *)d + size, 0, pad_to - size);
    int32_t i = g_cas_rec ? interp_last_cb() : -1;
    if (i >= 0 && interp_tape_cb(i)) {                         // (blended: each in-between its own bytes)
        if (g_npatch == g_patch_cap) {
            uint32_t c = g_patch_cap ? g_patch_cap * 2 : 4096;
            Patch *n = realloc(g_patch, c * sizeof *n);
            if (!n) { g_cas_bad = 1; return off; }
            g_patch = n, g_patch_cap = c;
        }
        g_patch[g_npatch++] = (Patch){off, i, (uint32_t)size};
    }
    return off;
}

// ================================================================== shaders and programs
typedef struct ShMod {
    struct ShMod *next;
    uint64_t hash;
    ShaderInfo *si;
    VkShaderModule mod;
    VkDescriptorSetLayout dsl;
    int ok;
    char name[16];              // fs_/vs_ and the code address it was first made from
} ShMod;
#define SH_N 4096
static ShMod *g_sh[SH_N];
static VkDescriptorSetLayout g_empty_dsl;
static uint64_t g_nshaders, g_shader_fail;

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001B3ull; }
    return h;
}

static VkDescriptorSetLayout make_dsl(const ShaderInfo *si, VkShaderStageFlags stages) {
    VkDescriptorSetLayoutBinding b[96];
    uint32_t n = 0;
    for (int k = 0; k < 18; k++)
        if (si->cbuf_mask & (1u << k))
            b[n++] = (VkDescriptorSetLayoutBinding){(uint32_t)k, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stages, NULL};
    if (si->uses_gmem) b[n++] = (VkDescriptorSetLayoutBinding){GMEM_BUFFER_INDEX, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, NULL};
    if (si->uses_rscale) b[n++] = (VkDescriptorSetLayoutBinding){18, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stages, NULL};
    for (int i = 0; i < si->ntex && n < 96; i++)
        b[n++] = (VkDescriptorSetLayoutBinding){32u + (uint32_t)i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stages, NULL};
    VkDescriptorSetLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = n, .pBindings = b};
    VkDescriptorSetLayout l;
    VKC(vkCreateDescriptorSetLayout(V->dev, &ci, NULL, &l));
    return l;
}

static ShMod *shader(const NvnShaderStage *ss, int stage, const ShaderKey *key) {
    uint32_t cmax = ss->const_offset ? ss->const_offset : 0x10000;
    const uint8_t *code = rt_mem + ss->code_addr;
    uint64_t h = fnv(0xcbf29ce484222325ull ^ (uint64_t)stage, code, cmax);
    h = fnv(h, key, sizeof *key);
    for (ShMod *m = g_sh[h & (SH_N - 1)]; m; m = m->next)
        if (m->hash == h) return m;
    ShMod *m = calloc(1, sizeof *m);
    m->hash = h;
    m->next = g_sh[h & (SH_N - 1)];
    g_sh[h & (SH_N - 1)] = m;
    maxwell_const_data = code + cmax;
    maxwell_const_size = ss->const_offset ? ss->const_size : 0;
    m->si = maxwell_translate(code, cmax, stage, key);
    char *name = m->name;
    snprintf(m->name, sizeof m->name, "%s_%08x", stage ? "fs" : "vs", ss->code_addr);
    if (!m->si || !m->si->msl) {
        if (g_shader_fail++ < 16) LOG("[vk] %s: translation failed: %s\n", name, m->si ? m->si->error : "?");
        return m;
    }
    for (int i = 0; i < m->si->ntex; i++)
        if (m->si->tex[i].is_image || m->si->tex[i].type == TEXTYPE_BUFFER) {
            if (g_shader_fail++ < 16) LOG("[vk] %s: image / buffer textures not done yet\n", name);
            return m;
        }
    if (m->si->npush) { if (g_shader_fail++ < 16) LOG("[vk] %s: push constants not done yet\n", name); return m; }
    const char *dumpname = getenv("KOPPILE_VK_DUMP_SHADER");   // name[,name...] or "all": build/tmp/<name>.glsl (local)
    if (dumpname && (!strcmp(dumpname, "all") || strstr(dumpname, name))) {
        char path[96];
        snprintf(path, sizeof path, "build/tmp/%s.glsl", name);
        FILE *o = fopen(path, "w");
        if (o) { fputs(m->si->msl, o); fclose(o); }
    }
    const char *src = m->si->msl;
    uint32_t hash = 2166136261u;                               // FNV-1a of the translation: stays put when the code moves
    for (const char *c = src; *c; c++) hash = (hash ^ (uint8_t)*c) * 16777619u;
    char *over = NULL;                    // build/tmp/override/<name>.glsl or <hash>.glsl replaces it (debugging)
    for (int k = 0; k < 2 && !over; k++) {
        char path[96];
        if (k) snprintf(path, sizeof path, "build/tmp/override/%08x.glsl", hash);
        else snprintf(path, sizeof path, "build/tmp/override/%s.glsl", name);
        FILE *o = fopen(path, "rb");
        if (o) {
            fseek(o, 0, SEEK_END);
            long n = ftell(o);
            fseek(o, 0, SEEK_SET);
            over = calloc(1, (size_t)n + 1);
            if (over && fread(over, 1, (size_t)n, o) == (size_t)n) { src = over; LOG("[vk] %s: using %s\n", name, path); }
            else { free(over); over = NULL; }
            fclose(o);
        }
    }
    size_t nw = 0;
    uint32_t *spv = vkshader_compile(src, stage, name, &nw);
    free(over);
    if (!spv) { g_shader_fail++; return m; }
    VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = nw * 4, .pCode = spv};
    VkResult r = vkCreateShaderModule(V->dev, &ci, NULL, &m->mod);
    free(spv);
    if (r != VK_SUCCESS) { LOG("[vk] %s: vkCreateShaderModule %d\n", name, (int)r); return m; }
    m->dsl = make_dsl(m->si, stage ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT);
    m->ok = 1;
    g_nshaders++;
    if (getenv("KOPPILE_VK_LOG_SHADERS"))
        LOG("[vk] %s (%08x): %u instructions, cbufs %#x, %d textures%s\n", name, hash, m->si->num_insts, m->si->cbuf_mask, m->si->ntex,
            m->si->uses_gmem ? ", global memory" : "");
    return m;
}

typedef struct Prog {
    struct Prog *next;
    ShaderKey vkey, fkey;
    ShMod *vs, *fs;
    VkPipelineLayout layout;
    int ok;
} Prog;
typedef struct ProgRef { struct ProgRef *next; ShaderKey vkey, fkey; Prog *p; } ProgRef;
static Prog *g_progs[1024];

static Prog *program(NvnProgram *p) {
    if (!p || !(p->stage_mask & 1)) return NULL;
    ShaderKey vk = {0}, fk = {0};
    vk.glsl = fk.glsl = 1;
    vk.flip_y = fk.flip_y = nvn_window_origin() == 0;
    vk.depth_minus_one = nvn_depth_mode() == 0;
    for (int i = 0; i < st.nattrib && i < 32; i++) vk.attr_kind[i] = (uint8_t)attr_kind(st.attrib[i] & 0xFF);
    for (int i = 0; i < st.ncolor; i++) if (st.color_t[i]) fk.rt_kind[i] = (uint8_t)rt_kind(st.color_t[i]->format);
    // this NVN program's variants (keys as looked up), each naming a shared Prog (one per pair of shader modules)
    for (ProgRef *r = p->backend; r; r = r->next)
        if (!memcmp(&r->vkey, &vk, sizeof vk) && !memcmp(&r->fkey, &fk, sizeof fk)) return r->p;
    ProgRef *ref = calloc(1, sizeof *ref);
    ref->vkey = vk;
    ref->fkey = fk;
    ref->next = p->backend;
    p->backend = ref;
    ShMod *vs = shader(&p->stages[0], STAGE_VERTEX, &vk), *fs = NULL;
    if (!vs->ok) return NULL;
    if (p->stage_mask & 2) {
        fk.vs_out_mask = vs->si->out_mask;
        fs = shader(&p->stages[1], STAGE_FRAGMENT, &fk);
        if (!fs->ok) return NULL;
    }
    uint32_t h = (uint32_t)(((uintptr_t)vs * 31 + (uintptr_t)fs) >> 4) & 1023;
    for (Prog *q = g_progs[h]; q; q = q->next)
        if (q->vs == vs && q->fs == fs) return ref->p = q;
    Prog *q = calloc(1, sizeof *q);
    q->vkey = vk;
    q->fkey = fk;
    q->vs = vs;
    q->fs = fs;
    VkDescriptorSetLayout sets[2] = {vs->dsl, fs ? fs->dsl : g_empty_dsl};
    VkPipelineLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = sets};
    VKC(vkCreatePipelineLayout(V->dev, &ci, NULL, &q->layout));
    q->ok = 1;
    q->next = g_progs[h];
    g_progs[h] = q;
    return ref->p = q;
}

// ================================================================== pipelines
typedef struct {
    Prog *prog;
    VkFormat color[8], depth, stencil;
    uint32_t ncolor, samples;
    uint32_t attr[32];
    uint32_t stride[32], divisor[32];
    uint8_t blend[8][8];
    uint32_t chmask;
    uint8_t blend_on, topo, poly_mode, a2c;
} PipeKey;
typedef struct Pipe { struct Pipe *next; PipeKey k; uint64_t hash; VkPipeline p; } Pipe;
#define PIPE_N 4096
static Pipe *g_pipes[PIPE_N];
static uint64_t g_npipes;
#define ZERO_BINDING 31

_Static_assert(sizeof(PipeKey) % 8 == 0, "PipeKey hashes as 64-bit words");
static VkPipeline pipeline(const PipeKey *k) {
    uint64_t h = 0xcbf29ce484222325ull, w;                     // (a word at a time: byte-wise FNV was ~0.5 us a draw)
    for (size_t i = 0; i < sizeof *k; i += 8) { memcpy(&w, (const uint8_t *)k + i, 8); h = (h ^ w) * 0x100000001B3ull; h ^= h >> 29; }
    for (Pipe *p = g_pipes[h & (PIPE_N - 1)]; p; p = p->next)
        if (p->hash == h && !memcmp(&p->k, k, sizeof *k)) return p->p;
    Pipe *pp = calloc(1, sizeof *pp);
    pp->k = *k;
    pp->hash = h;
    pp->next = g_pipes[h & (PIPE_N - 1)];
    g_pipes[h & (PIPE_N - 1)] = pp;
    Prog *pr = k->prog;
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = pr->vs->mod, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = pr->fs ? pr->fs->mod : VK_NULL_HANDLE, .pName = "main"}};
    // vertex input: the attributes the shader reads
    VkVertexInputAttributeDescription ad[32];
    VkVertexInputBindingDescription bd[33];
    uint32_t na = 0, nb = 0, bound = 0;
    int zero = 0;
    for (int i = 0; i < 32; i++) {
        if (!(pr->vs->si->attr_mask & (1u << i))) continue;
        uint32_t a = k->attr[i], fmt = a & 0xFF, s = (a >> 8) & 0x1F;
        if (!fmt) { ad[na++] = (VkVertexInputAttributeDescription){(uint32_t)i, ZERO_BINDING, VK_FORMAT_R32G32B32A32_SFLOAT, 0}; zero = 1; continue; }
        ad[na++] = (VkVertexInputAttributeDescription){(uint32_t)i, s, vertex_format_ok(vertex_format(fmt)), a >> 13};
        if (!(bound & (1u << s))) {
            bound |= 1u << s;
            bd[nb++] = (VkVertexInputBindingDescription){s, k->stride[s], k->divisor[s] ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
        }
    }
    if (zero) bd[nb++] = (VkVertexInputBindingDescription){ZERO_BINDING, 0, VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                                               .vertexBindingDescriptionCount = nb, .pVertexBindingDescriptions = bd,
                                               .vertexAttributeDescriptionCount = na, .pVertexAttributeDescriptions = ad};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = k->topo == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : k->topo == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = k->poly_mode == 0 ? VK_POLYGON_MODE_POINT : k->poly_mode == 1 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL,
                                                 .lineWidth = 1, .depthClampEnable = getenv("KOPPILE_VK_DEPTH_CLAMP") != NULL};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = (VkSampleCountFlagBits)k->samples, .alphaToCoverageEnable = k->a2c};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState cb[8];
    for (uint32_t i = 0; i < k->ncolor; i++) {
        const uint8_t *b = k->blend[i];
        uint32_t m = (k->chmask >> (i * 4)) & 0xF;
        cb[i] = (VkPipelineColorBlendAttachmentState){
            .blendEnable = (k->blend_on >> i) & 1, .srcColorBlendFactor = blend_factor(b[1]), .dstColorBlendFactor = blend_factor(b[2]),
            .colorBlendOp = blend_op(b[5]), .srcAlphaBlendFactor = blend_factor(b[3]), .dstAlphaBlendFactor = blend_factor(b[4]),
            .alphaBlendOp = blend_op(b[6]), .colorWriteMask = m};
        if (k->color[i] == VK_FORMAT_UNDEFINED) cb[i].colorWriteMask = 0, cb[i].blendEnable = 0;
    }
    VkPipelineColorBlendStateCreateInfo cbs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                               .attachmentCount = k->ncolor, .pAttachments = cb};
    static const VkDynamicState dyn[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH, VK_DYNAMIC_STATE_DEPTH_BIAS,
        VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_DEPTH_BOUNDS, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_CULL_MODE,
        VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE,
        VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,
        VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = sizeof dyn / sizeof dyn[0], .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo rci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = k->ncolor,
                                         .pColorAttachmentFormats = k->color, .depthAttachmentFormat = k->depth,
                                         .stencilAttachmentFormat = k->stencil};
    VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rci,
                                       .stageCount = pr->fs ? 2 : 1, .pStages = stages, .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cbs,
                                       .pDynamicState = &dy, .layout = pr->layout};
    VkResult r = vkCreateGraphicsPipelines(V->dev, VK_NULL_HANDLE, 1, &ci, NULL, &pp->p);
    if (r != VK_SUCCESS) { LOG("[vk] vkCreateGraphicsPipelines: %d\n", (int)r); pp->p = VK_NULL_HANDLE; }
    else g_npipes++;
    return pp->p;
}

// ================================================================== draws
static Ring g_zero;           // zeros: missing vertex attributes, unbound constant buffers, global memory
static Ring g_rscale;         // the resolution-scale table the translated shaders read (all ones: no scaling)
static uint64_t g_draws, g_draws_skipped;
static uint64_t g_skip_why[8];
enum { SKIP_PROG, SKIP_PASS, SKIP_MEM, SKIP_PIPE, SKIP_TOPO };

static int g_prof = -1;   // KOPPILE_VK_PROFILE=1: time per part of draw(), logged with slow presents
static double g_prof_ms[10];
static double now_ms(void);
static VkDescriptorSet stage_set(Prog *pr, int stage, ShMod *m) {
    double pt_ = g_prof > 0 ? now_ms() : 0;   // (KOPPILE_VK_PROFILE: slot 8 the set's allocation, 9 its writes)
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = FRC->dpool,
                                      .descriptorSetCount = 1, .pSetLayouts = &m->dsl};
    VkDescriptorSet set;
    if (vkAllocateDescriptorSets(V->dev, &ai, &set) != VK_SUCCESS) { g_cas_bad |= g_cas_rec; return VK_NULL_HANDLE; }
    if (g_prof > 0) g_prof_ms[8] += now_ms() - pt_;
    const ShaderInfo *si = m->si;
    VkWriteDescriptorSet w[96];
    VkDescriptorBufferInfo bi[24];
    VkDescriptorImageInfo ii[64];
    uint32_t nw = 0, nb = 0, ni = 0;
    for (int k = 0; k < 18; k++) {
        if (!(si->cbuf_mask & (1u << k))) continue;
        uint64_t decl = si->cbuf_size[k] ? si->cbuf_size[k] : 16;
        // A dynamically indexed buffer is declared 64 KB, but only what the game bound is copied (no zero padding):
        // copying and clearing 64 KB per buffer per draw cost over a second a frame. The range stays 64 KB (inside
        // the ring), so the shader's array size matches; reads past the game's data see other ring data.
        int dyn = (si->cbuf_dynamic & (1u << k)) != 0;
        if (dyn) decl = decl > 65536 ? decl : 65536;
        uint64_t fill = dyn ? 0 : decl;                        // bytes to zero-pad up to
        VkDeviceSize off;
        if (k == 0) {                                          // driver constants: the storage buffer table
            void *p;
            uint64_t n = decl < 0x800 ? decl : 0x800;          // (the table ends at 0x610)
            off = ring_alloc(n, 256, &p);
            if (off == UINT64_MAX) return VK_NULL_HANDLE;
            memset(p, 0, n);
            uint32_t base = 0x110 + 0x100 * (stage == 1 ? 4 : 0);
            for (int i = 0; i < 16; i++) {
                uint32_t e = base + 16 * i;
                if (e + 12 > n) break;
                uint64_t ga = st.ssbo[stage][i].addr, gs = st.ssbo[stage][i].size;
                // Global memory is the frame ring (maxwell_gmem_base 0): a shader that reads it gets a copy of each storage
                // buffer, and the table holds the copy's ring offset as its address. shortcut: stores land in the copy
                // and are lost; import the guest heap (LAS Recomp's way) once a shader needs them.
                if (si->uses_gmem && ga && gs) {
                    const void *snap = gmem_snap(ga, gs);
                    VkDeviceSize o = snap ? snap_copy(snap, gs, (gs + 3) & ~3ull) : guest_copy(ga, gs, (gs + 3) & ~3ull);
                    ga = o == UINT64_MAX ? 0 : o;
                }
                uint32_t v[3] = {(uint32_t)ga, (uint32_t)(ga >> 32), (uint32_t)gs};
                memcpy((uint8_t *)p + e, v, 12);
            }
        } else if (k == 1) {                                   // compiler constants after the code
            NvnShaderStage *s = &st.prog->stages[stage];
            uint64_t size = s->const_size ? s->const_size : 16;
            if (size > decl) size = decl;
            off = guest_copy(s->code_addr + s->const_offset, size, fill ? fill : (size + 15) & ~15ull);
            if (g_trace) {
                const uint32_t *cw = (const uint32_t *)(rt_mem + s->code_addr + s->const_offset);
                LOG("[trace]   cb1 stage %d: code %08x + %#x, %#x bytes: %08x %08x %08x %08x\n", stage, s->code_addr,
                    s->const_offset, s->const_size, cw[0], cw[1], cw[2], cw[3]);
            }
        } else {
            Range r = k >= 3 ? st.ubo[stage][k - 3] : (Range){0, 0};
            uint64_t size = r.size < decl ? r.size : decl;
            if (!r.addr) size = 0;
            off = ubo_copy(stage, k - 3, r.addr, size, fill ? fill : (size ? (size + 15) & ~15ull : 16),
                           dyn ? size : si->cbuf_size[k]);
        }
        if (off == UINT64_MAX) return VK_NULL_HANDLE;
        uint64_t range = decl;
        if (off + range > FRC->ring.size) range = FRC->ring.size - off;
        bi[nb] = (VkDescriptorBufferInfo){FRC->ring.buf, off, range};
        w[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = (uint32_t)k,
                                         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi[nb++]};
    }
    if (si->uses_gmem) {
        static int told;
        if (!told++) LOG("[vk] %s reads global memory (copies of its storage buffers)\n", m->name);
        bi[nb] = (VkDescriptorBufferInfo){FRC->ring.buf, 0, VK_WHOLE_SIZE};
        w[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = GMEM_BUFFER_INDEX,
                                         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[nb++]};
    }
    float tscale[64];   // each texture's render scale (the rscale table, after the textures)
    for (int i = 0; i < 64; i++) tscale[i] = 1;
    for (int i = 0; i < si->ntex && ni < 64; i++) {
        const ShaderTexture *t = &si->tex[i];
        int slot = ((int)t->handle_offset - 0x20) / 8;
        uint64_t h = (!t->bindless && slot >= 0 && slot < 32) ? st.tex[stage][slot] : 0;
        uint32_t tic = (uint32_t)(h & 0xFFFFF), tsc = (uint32_t)((h >> 20) & 0xFFF);
        VkImageView view = VK_NULL_HANDLE;
        VkSampler smp = g_default_sampler;
        if (h && st.tpool && tic < (uint32_t)st.tpool->count) {
            NvnTexEntry *e = &((NvnTexEntry *)st.tpool->entries)[tic];
            if (e->tex) view = sample_view(e->tex, e->has_view ? &e->view : NULL, t->type);
            if (view && e->tex->backend) tscale[i] = ((TexBk *)e->tex->backend)->sc;
            static int log3d = -1;                             // KOPPILE_VK_LOG_3D=1: every 3D lookup's texture, once a present
            if (log3d < 0) log3d = getenv("KOPPILE_VK_LOG_3D") != NULL;
            static uint64_t said_frame, said_addr;
            if (log3d && t->type == TEXTYPE_3D && e->tex && (said_frame != g_frame_no || said_addr != e->tex->addr)) {
                TexBk *b3 = tex_bk(e->tex);
                said_frame = g_frame_no, said_addr = e->tex->addr;
                LOG("[3d] present %llu: tic %#x tex id %llu at %08llx %ux%ux%u fmt %#x target %u flags %#x view mask %#x | "
                    "image 3d %d gpu %d uploaded %d %ux%ux%u\n", (unsigned long long)g_frame_no + 1, tic,
                    (unsigned long long)e->tex->debug_id, (unsigned long long)e->tex->addr, e->tex->width, e->tex->height,
                    e->tex->layout.depth, e->tex->format, e->tex->target, e->tex->flags, e->has_view ? e->view.setmask : 0,
                    b3 ? b3->is3d : -1, b3 ? b3->gpu : -1, b3 ? b3->uploaded : -1, b3 ? b3->w : 0, b3 ? b3->h : 0, b3 ? b3->d : 0);
            }
        }
        if (h && st.spool && tsc < (uint32_t)st.spool->count) {
            // Maxwell compares only in depth-compare lookups; Vulkan leaves a plain lookup with a compare sampler undefined
            NvnSamplerDesc d = ((NvnSamplerDesc *)st.spool->entries)[tsc];
            if (!t->shadow) d.compare_mode = 0;
            NvnTexEntry *e = h && st.tpool && tic < (uint32_t)st.tpool->count ? &((NvnTexEntry *)st.tpool->entries)[tic] : NULL;
            TexBk *tb = view && e && e->tex ? (TexBk *)e->tex->backend : NULL;
            smp = make_sampler(&d, tb && tb->levels > 1 && !tb->gpu && (t->type == TEXTYPE_2D || t->type == TEXTYPE_2D_ARRAY));
        }
        if (t->shadow && view) {                               // a compare lookup needs a depth view
            NvnTexEntry *e = &((NvnTexEntry *)st.tpool->entries)[tic];
            if (!is_depth_fmt(e->tex->format)) view = VK_NULL_HANDLE;
        }
        if (!view) {
            TexBk *d = t->type == TEXTYPE_CUBE || t->type == TEXTYPE_CUBE_ARRAY ? g_dummycube : t->type == TEXTYPE_3D ? g_dummy3d : g_dummy2d;
            if (t->shadow) d = NULL;
            view = d ? get_view(d, view_type(d, t->type), d->fmt, 0, 1, 0, d->layers, IDENTITY, VK_IMAGE_ASPECT_COLOR_BIT) : VK_NULL_HANDLE;
            if (!view) return VK_NULL_HANDLE;
        }
        if (g_trace) {
            NvnTexEntry *e = h && st.tpool && tic < (uint32_t)st.tpool->count ? &((NvnTexEntry *)st.tpool->entries)[tic] : NULL;
            const NvnSamplerDesc *sd = h && st.spool && tsc < (uint32_t)st.spool->count ? &((NvnSamplerDesc *)st.spool->entries)[tsc] : NULL;
            LOG("[trace]   tex %d (stage %d slot %d type %d): tic %#x tsc %#x%s, swizzle %u%u%u%u view mask %#x swizzle %u%u%u%u, wrap %u %u, border %g %g %g %g, levels %u, filter %u/%u lod %g..%g\n",
                i, stage, slot, t->type, tic, tsc, e && e->tex ? "" : " (dummy)", e && e->tex ? e->tex->swizzle[0] : 9,
                e && e->tex ? e->tex->swizzle[1] : 9, e && e->tex ? e->tex->swizzle[2] : 9, e && e->tex ? e->tex->swizzle[3] : 9,
                e && e->has_view ? e->view.setmask : 0, e ? e->view.swizzle[0] : 9, e ? e->view.swizzle[1] : 9,
                e ? e->view.swizzle[2] : 9, e ? e->view.swizzle[3] : 9, sd ? sd->wrap[0] : 9, sd ? sd->wrap[1] : 9, sd ? sd->border[0] : 0,
                sd ? sd->border[1] : 0, sd ? sd->border[2] : 0, sd ? sd->border[3] : 0, e && e->tex ? e->tex->levels : 0,
                sd ? sd->min_filter : 9, sd ? sd->mag_filter : 9, sd ? sd->lod_min : 0, sd ? sd->lod_max : 0);
        }
        ii[ni] = (VkDescriptorImageInfo){smp, view, VK_IMAGE_LAYOUT_GENERAL};
        w[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 32u + (uint32_t)i,
                                         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[ni++]};
    }
    if (si->uses_rscale) {
        // all ones unless a target or a sampled texture is drawn larger (render scale): then this draw's own table,
        // rscale[0] the target (fragment positions), rscale[1 + i] texture i (texel fetches, size queries)
        int any = pass.sc != 1 && pass.sc > 0;
        for (int i = 0; i < si->ntex && i < 64 && !any; i++) any = tscale[i] != 1;
        bi[nb] = (VkDescriptorBufferInfo){g_rscale.buf, 0, VK_WHOLE_SIZE};
        float *tb;
        VkDeviceSize o = any ? ring_alloc(66 * 16, 256, (void **)&tb) : UINT64_MAX;
        if (o != UINT64_MAX) {
            float k = pass.sc > 0 ? pass.sc : 1;
            for (int i = 0; i < 66; i++) tb[i * 4] = tb[i * 4 + 1] = 1, tb[i * 4 + 2] = tb[i * 4 + 3] = i ? 1 : 0;
            tb[0] = tb[1] = k;
            for (int i = 0; i < si->ntex && i < 64; i++) tb[(1 + i) * 4] = tb[(1 + i) * 4 + 1] = tscale[i];
            tb[65 * 4] = tb[65 * 4 + 1] = tb[65 * 4 + 2] = tb[65 * 4 + 3] = 0;
            bi[nb] = (VkDescriptorBufferInfo){FRC->ring.buf, o, 66 * 16};
        }
        w[nw++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 18,
                                         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi[nb++]};
    }
    if (g_prof > 0) pt_ = now_ms();
    vkUpdateDescriptorSets(V->dev, nw, w, 0, NULL);
    if (g_prof > 0) g_prof_ms[9] += now_ms() - pt_;
    return set;
}

static void skip(int why) { g_draws_skipped++; g_skip_why[why]++; }

// the dynamic state last set in the open command buffer (cmd() clears g_dyn_ok with each new one)
typedef struct {
    VkViewport vp;
    VkRect2D sc;
    float bias[3], blendc[4];
    uint32_t bias_on, cull, front, topo, restart, dtest, dwrite, dcmp, stest, sop[2][4], smask[2][3];
} Dyn;
static Dyn g_dyn;

// KOPPILE_VK_PROFILE=1: time per part of draw(), logged with slow presents
#define PROF_MARK(i) do { if (g_prof) { double t_ = now_ms(); g_prof_ms[i] += t_ - prof_t; prof_t = t_; } } while (0)

static int g_rt_on;
static void rt_capture(NvnTexture *t);

// mode: NVN draw primitive; indexed: type 0 u8, 1 u16, 2 u32 (-1: arrays)
// ---- Big head mode ([Silly] big_heads, live): the captains' heads drawn twice the size. A captain's head is drawn as
// a few meshes (face, hair) that sample the captain's face texture: float3 positions in model space, y up, skinned to
// two bones. Their positions in guest memory are scaled about the neck (the lowest point of the model's head meshes,
// x / z centre of the biggest); the skinning then moves them as before, so the big head turns and bobs with the
// captain. The helmet's antenna and light are other meshes and stay where they are. Put back when the option goes off.
// Face textures by hash (draw traces in the day-35 area): Alph, Brittany, Charlie.
static int g_bighead;
#define BH_K 2.0f
static const struct { uint64_t hash; uint32_t w, h, fmt; } BH_TEX[3] = {
    {0xda74dfedc243059full, 256, 256, 0x46}, {0x53ec738a2536eea5ull, 256, 256, 0x46}, {0xa2351f3e5dd18464ull, 128, 256, 0x46}};
// 1..3 a captain's face, -1 not one (cached in the image: hashed once)
static int bh_kind(const NvnTexture *t, TexBk *b) {
    if (b->bh) return b->bh;
    b->bh = -1;
    for (int i = 0; i < 3; i++)
        if (t->width == BH_TEX[i].w && t->height == BH_TEX[i].h && t->format == BH_TEX[i].fmt && t->addr && t->layout.fmt &&
            texpack_hash(t) == BH_TEX[i].hash) { b->bh = i + 1; break; }
    return b->bh;
}
// a model's head: its meshes lie together in memory (the cutscenes' captains are other models, elsewhere)
typedef struct { uint32_t ref, big; int cap; float piv[3]; } BhHead;
typedef struct { uint32_t addr, n; int head, on; float lo[3], hi[3], first[3]; float *orig; } BhMesh;
static BhHead g_bhh[16];
static BhMesh g_bh[64];
static int g_nbhh, g_nbh;
static int bh_ours(const BhMesh *m) {   // the mesh's memory is still mapped and still holds what we wrote
    MemRegion r;
    kmem_query(m->addr, &r);
    return r.state != MS_FREE && r.state != MS_IO && r.state != MS_INACCESSIBLE && (uint64_t)m->addr + m->n * 12ull <= (uint64_t)r.addr + r.size &&
           !memcmp(rt_mem + m->addr, m->first, 12);
}
static void bh_put(BhMesh *m) {   // the mesh scaled (from its own positions), or put back
    float *g = (float *)(rt_mem + m->addr);
    if (!m->on) { memcpy(g, m->orig, (size_t)m->n * 12); return; }
    const float *p = g_bhh[m->head].piv;
    for (uint32_t v = 0; v < m->n * 3; v++) g[v] = p[v % 3] + (m->orig[v] - p[v % 3]) * BH_K;
    memcpy(m->first, g, 12);
}
static void bh_restore(void) {
    for (int i = 0; i < g_nbh; i++) {
        BhMesh *m = &g_bh[i];
        // (when the memory holds something else now, the game reloaded the model: nothing to put back)
        if (m->on && bh_ours(m)) m->on = 0, bh_put(m);
        m->on = 0;
    }
}
// a head mesh at addr (n float3 positions) in a draw: noted once, scaled while the option is on
static void bh_mesh(uint32_t addr, uint32_t n, int cap) {
    BhMesh *m = NULL;
    for (int i = 0; i < g_nbh && !m; i++) if (g_bh[i].addr == addr) m = &g_bh[i];
    if (m && m->on && memcmp(rt_mem + addr, m->first, 12)) m->on = 0, m->n = 0;   // the game put new data there
    if ((!m || !m->n) && (g_nbh == 64 || g_nbhh == 16)) {   // (full after many area loads: start again; the drawn ones come back)
        bh_restore();
        for (int i = 0; i < g_nbh; i++) free(g_bh[i].orig);
        g_nbh = g_nbhh = 0, m = NULL;
    }
    if (!m || !m->n) {
        if (!m) m = &g_bh[g_nbh++];
        free(m->orig);
        *m = (BhMesh){addr, n, -1, 0, {1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}, {0}, malloc((size_t)n * 12)};
        if (!m->orig) { m->n = 0; return; }
        memcpy(m->orig, rt_mem + addr, (size_t)n * 12);
        for (uint32_t v = 0; v < n * 3; v++) {
            float f = m->orig[v];
            if (f < m->lo[v % 3]) m->lo[v % 3] = f;
            if (f > m->hi[v % 3]) m->hi[v % 3] = f;
        }
        for (int i = 0; i < g_nbhh && m->head < 0; i++)
            if (g_bhh[i].cap == cap && (addr > g_bhh[i].ref ? addr - g_bhh[i].ref : g_bhh[i].ref - addr) < 0x40000) m->head = i;
        if (m->head < 0) {
            m->head = g_nbhh++;
            g_bhh[m->head] = (BhHead){addr, 0, cap, {0, 1e30f, 0}};
        }
        BhHead *h = &g_bhh[m->head];
        float y = m->lo[1] < h->piv[1] ? m->lo[1] : h->piv[1];
        float x = n > h->big ? (m->lo[0] + m->hi[0]) / 2 : h->piv[0], z = n > h->big ? (m->lo[2] + m->hi[2]) / 2 : h->piv[2];
        if (n > h->big) h->big = n;
        if (x != h->piv[0] || y != h->piv[1] || z != h->piv[2]) {   // a new neck: the model's meshes scaled again
            h->piv[0] = x, h->piv[1] = y, h->piv[2] = z;
            for (int i = 0; i < g_nbh; i++) if (g_bh[i].head == m->head && g_bh[i].on && &g_bh[i] != m && bh_ours(&g_bh[i])) bh_put(&g_bh[i]);
        }
        LOG("[bighead] captain %d head %d mesh %08x: %u vertices, y %.2f..%.2f; neck (%.2f %.2f %.2f)\n", cap + 1, m->head, addr, n, m->lo[1],
            m->hi[1], x, y, z);
    }
    if (g_bighead && !m->on) m->on = 1, bh_put(m);
}

static void draw(uint32_t mode, int itype, uint32_t first, uint32_t count, uint64_t ibuf, int32_t base_vertex,
                 uint32_t base_instance, uint32_t instances) {
    if (!count || !instances) return;
    if (g_prof < 0) g_prof = getenv("KOPPILE_VK_PROFILE") != NULL;
    double prof_t = g_prof ? now_ms() : 0;
    Prog *pr = program(st.prog);
    PROF_MARK(0);
    if (g_trace) LOG("[trace]   shaders %s %s\n", pr ? pr->vs->name : "(failed)", pr && pr->fs ? pr->fs->name : "-");
    if (pr && pr->fs) g_last_fs = pr->fs->name;   // (KOPPILE_VK_LOG_LAST)
    if (g_trace)
        for (int s = 0; s < 2; s++)
            for (int u = 0; u < 18; u++) {
                Range r = st.ubo[s][u];
                if (!r.addr) continue;
                const uint32_t *w = (const uint32_t *)(rt_mem + (uint32_t)r.addr);
                LOG("[trace]   ubo stage %d slot %d: %08llx +%llu: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n", s, u,
                    (unsigned long long)r.addr, (unsigned long long)r.size, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
                static int more = -1;                          // KOPPILE_VK_TRACE_UBO=<words>: also the rest, up to that many, as floats
                if (more < 0) more = getenv("KOPPILE_VK_TRACE_UBO") ? atoi(getenv("KOPPILE_VK_TRACE_UBO")) : 0;
                for (uint32_t i = 12; i < (uint32_t)more && i < r.size / 4; i += 4)
                    LOG("[trace]     +%03x: %g %g %g %g\n", i * 4, *(const float *)&w[i], *(const float *)&w[i + 1], *(const float *)&w[i + 2], *(const float *)&w[i + 3]);
            }
    static int uproj = -1;                                     // KOPPILE_UBO_PROJ=1 (research, off): logs each bound uniform buffer holding a 16:9 perspective (Ultrawide)
    if (uproj < 0) uproj = getenv("KOPPILE_UBO_PROJ") != NULL;
    if (uproj)
        for (int s = 0; s < 2; s++)
            for (int u = 0; u < 18; u++) {
                Range r = st.ubo[s][u];
                static uint32_t seen[64]; static int ns;
                if (!r.addr || r.addr + r.size > 0x100000000ull || ns >= 64) continue;
                const float *f = (const float *)(rt_mem + (uint32_t)r.addr);
                for (uint32_t o = 0; o + 16 <= r.size / 4; o++) {
                    const float *m = f + o;
                    if (!(m[0] > 0.2f && m[0] < 8 && fabsf(m[5] / m[0] - 16.f / 9) < 2e-3f && (m[11] == -1.f || m[14] == -1.f))) continue;
                    uint32_t ga = (uint32_t)r.addr + o * 4;
                    int i = 0;
                    while (i < ns && seen[i] != ga) i++;
                    if (i < ns) continue;
                    seen[ns++] = ga;
                    LOG("[uboproj] draw %llu stage %d slot %d: matrix at %08x (ubo %08llx +%#x): m00 %g m11 %g [10] %g [11] %g [14] %g [15] %g\n",
                        (unsigned long long)g_draws, s, u, ga, (unsigned long long)r.addr, o * 4, m[0], m[5], m[10], m[11], m[14], m[15]);
                }
            }
    if (!pr) { skip(SKIP_PROG); return; }
    // textures may need uploading: before the pass begins (copies can't run inside it)
    int bh_cap = 0;   // (Big head mode: a draw of a captain's head: 1..3)
    for (int s = 0; s < 2; s++) {
        ShMod *m = s ? pr->fs : pr->vs;
        if (!m || !st.tpool) continue;
        for (int i = 0; i < m->si->ntex; i++) {
            int slot = ((int)m->si->tex[i].handle_offset - 0x20) / 8;
            uint64_t h = slot >= 0 && slot < 32 ? st.tex[s][slot] : 0;
            uint32_t tic = (uint32_t)(h & 0xFFFFF);
            if (!h || tic >= (uint32_t)st.tpool->count) continue;
            NvnTexture *t = ((NvnTexEntry *)st.tpool->entries)[tic].tex;
            if (!t) continue;
            TexBk *b = sampled_bk(t);
            if (b && !b->uploaded && !b->gpu) upload(t, b);
            if (g_bighead && b && s == 1) {
                if (bh_kind(t, b) > 0) bh_cap = b->bh;
            }
            if (g_trace) LOG("[trace]   tex stage %d unit %d: %08llx %ux%u fmt %#x hash %016llx\n", s, i, (unsigned long long)t->addr, t->width,
                             t->height, t->format, t->layout.fmt ? (unsigned long long)texpack_hash(t) : 0ull);
            static const char *probe_tex = (const char *)-1;  // KOPPILE_VK_PROBE_TEX=<hex address>[,...]: dump them when sampled
            if (probe_tex == (const char *)-1) probe_tex = getenv("KOPPILE_VK_PROBE_TEX");
            int probed = 0;
            for (const char *p = g_rt_on ? probe_tex : NULL; p && *p && !probed; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
                probed = t->addr == (uint64_t)strtoull(p, NULL, 16);
            if (probed) {
                pass_end();
                if (g_trace) LOG("[trace]   (texture %08llx as sampled here is the next rt)\n", (unsigned long long)t->addr);
                rt_capture(t);
            }
        }
    }
    PROF_MARK(1);
    if (!pass_begin()) { skip(SKIP_PASS); return; }
    PROF_MARK(2);
    // topology
    int topo;
    VkPrimitiveTopology vt;
    int quads = 0;
    switch (mode) {
    case 0: topo = 0; vt = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case 1: topo = 1; vt = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case 2: case 3: topo = 1; vt = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case 4: topo = 2; vt = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case 5: topo = 2; vt = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    case 6: case 9: topo = 2; vt = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; break;
    case 7: topo = 2; vt = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; quads = 1; break;
    case 8: topo = 2; vt = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; quads = 2; break;
    default: skip(SKIP_TOPO); return;
    }
    // indices (into the ring as u16 / u32; quads become triangle lists)
    VkIndexType ivt = VK_INDEX_TYPE_UINT32;
    VkDeviceSize ioff = 0;
    VkBuffer ibufv = FRC->ring.buf;
    uint32_t icount = count, maxv = first + count;
    uint64_t cbi = g_copy_bytes;
    if (itype >= 1 && !quads) {
        // u16 / u32 go as they are (Vulkan's restart index is all ones, as ours), shared by the draws of the frame that
        // use the same indices; widening u16 into u32 one by one cost ~2 ms a frame (11 MB) in the Story area
        uint64_t sz = (uint64_t)count << itype;
        if (ibuf + sz > 0x100000000ull) { skip(SKIP_MEM); return; }
        uint32_t mn, mx;
        ioff = index_copy(ibuf, count, itype, st.prim_restart != 0, &mn, &mx, &ibufv);
        if (ioff == UINT64_MAX) { skip(SKIP_MEM); return; }
        ivt = itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        if (mn > mx) mn = mx = 0;                              // (only restarts)
        maxv = (uint32_t)((int64_t)mx + base_vertex + 1);
    } else if (itype >= 0 || quads) {
        uint32_t nq = quads == 1 ? count / 4 : quads == 2 ? (count >= 4 ? (count - 2) / 2 : 0) : 0;
        uint32_t n = quads ? nq * 6 : count;
        uint32_t *out;
        ioff = ring_alloc((VkDeviceSize)n * 4 + 4, 4, (void **)&out);
        if (ioff == UINT64_MAX) { skip(SKIP_MEM); return; }
        const uint8_t *src = itype >= 0 ? rt_mem + (uint32_t)ibuf : NULL;
        // `out` is in write-combined memory: written once in order, never read back (reading it costs ~1 ms a draw)
        uint32_t mx = 0;
        uint32_t restart = itype == 0 ? 0xFF : itype == 1 ? 0xFFFF : 0xFFFFFFFF;
        int widen = itype >= 0 && itype < 2 && st.prim_restart;   // (u8 / u16 restart -> the u32 one)
#define IDX(j) (itype < 0 ? first + (j) : itype == 0 ? (uint32_t)src[j] : itype == 1 ? (uint32_t)((const uint16_t *)src)[j] : ((const uint32_t *)src)[j])
#define PUT(dst, v) do { uint32_t v_ = (v); if (v_ == restart) { if (widen) v_ = 0xFFFFFFFF; } else if (v_ > mx) mx = v_; (dst) = v_; } while (0)
        if (!quads) {
            if (itype == 1 && !widen) {                        // the common case
                const uint16_t *s16 = (const uint16_t *)src;
                for (uint32_t j = 0; j < n; j++) { uint32_t v = s16[j]; if (v != 0xFFFF && v > mx) mx = v; out[j] = v; }
            } else
                for (uint32_t j = 0; j < n; j++) PUT(out[j], IDX(j));
        } else
            for (uint32_t q = 0; q < nq; q++) {
                uint32_t a = quads == 1 ? q * 4 : q * 2;
                uint32_t v0 = IDX(a), v1 = IDX(a + 1), v2 = quads == 1 ? IDX(a + 2) : IDX(a + 3), v3 = quads == 1 ? IDX(a + 3) : IDX(a + 2);
                uint32_t *o = out + q * 6;
                PUT(o[0], v0); PUT(o[1], v1); PUT(o[2], v2); PUT(o[3], v0); PUT(o[4], v2); PUT(o[5], v3);
            }
#undef PUT
#undef IDX
        icount = n;
        g_copy_bytes += (uint64_t)n * 4 + 4;
        maxv = (uint32_t)((int64_t)mx + base_vertex + 1);
        if (itype < 0) base_vertex = 0;
    }
    g_idx_bytes += g_copy_bytes - cbi;
    PROF_MARK(3);
    // vertex buffers: the streams the shader's attributes read
    VkBuffer vbufs[33];
    VkDeviceSize voffs[33];
    PipeKey k;
    memset(&k, 0, sizeof k);
    k.prog = pr;
    for (int i = 0; i < 32; i++) {
        if (!(pr->vs->si->attr_mask & (1u << i))) continue;
        uint32_t a = i < st.nattrib ? st.attrib[i] : 0;
        k.attr[i] = a;
        uint32_t s = (a >> 8) & 0x1F;
        if (!(a & 0xFF)) continue;
        k.stride[s] = st.stream[s][0];
        k.divisor[s] = st.stream[s][1];
    }
    if (bh_cap && (pr->vs->si->attr_mask & 1)) {   // its float3 positions (attribute 0, a stream of their own)
        uint32_t a = k.attr[0], s = (a >> 8) & 0x1F;
        if ((a & 0xFF) == 0x22 && !(a >> 13) && k.stride[s] == 12 && st.vb[s].addr && st.vb[s].size >= 12)
            bh_mesh((uint32_t)st.vb[s].addr, (uint32_t)(st.vb[s].size / 12), bh_cap - 1);
    }
    uint32_t used = 0;
    uint64_t cb0 = g_copy_bytes;
    for (int i = 0; i < 32; i++) if ((pr->vs->si->attr_mask & (1u << i)) && (k.attr[i] & 0xFF)) used |= 1u << ((k.attr[i] >> 8) & 0x1F);
    for (int s = 0; s < 32; s++) {
        if (!(used & (1u << s))) continue;
        Range r = st.vb[s];
        uint64_t need = k.divisor[s] ? (uint64_t)(base_instance + instances) * k.stride[s] + 64 : (uint64_t)maxv * k.stride[s] + 64;
        if (!k.stride[s]) need = 256;
        if (r.size && need > r.size) need = r.size;
        VkDeviceSize off = geo_copy(r.addr, r.addr ? need : 0, need, &vbufs[s]);
        if (off == UINT64_MAX) { skip(SKIP_MEM); return; }
        voffs[s] = off;
    }
    g_vtx_bytes += g_copy_bytes - cb0;
    PROF_MARK(4);
    if (g_trace) {
        for (int i = 0; i < 32; i++)
            if (pr->vs->si->attr_mask & (1u << i)) {
                uint32_t a = k.attr[i], s = (a >> 8) & 0x1F;
                LOG("[trace]   attr %d: fmt %#x stream %u offset %u, stride %u, buffer %08llx +%llu\n", i, a & 0xFF, s, a >> 13,
                    k.stride[s], (unsigned long long)st.vb[s].addr, (unsigned long long)st.vb[s].size);
            }
        if (itype >= 0 && ibuf) {
            const uint8_t *src = rt_mem + (uint32_t)ibuf;
            LOG("[trace]   indices %u %u %u, max %u, vertices from %08llx: %08x %08x %08x %08x %08x %08x %08x %08x\n",
                itype == 1 ? ((const uint16_t *)src)[0] : src[0], itype == 1 ? ((const uint16_t *)src)[1] : src[1],
                itype == 1 ? ((const uint16_t *)src)[2] : src[2], maxv, (unsigned long long)st.vb[0].addr,
                ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[0], ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[1],
                ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[2], ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[3],
                ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[4], ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[5],
                ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[6], ((const uint32_t *)(rt_mem + (uint32_t)st.vb[0].addr))[7]);
        }
        if (k.stride[0] && st.vb[0].addr && maxv <= 4) {
            const float *vf = (const float *)(rt_mem + (uint32_t)st.vb[0].addr);
            uint32_t sw = k.stride[0] / 4;
            for (uint32_t v = 0; v < maxv; v++)
                LOG("[trace]   vertex %u: %g %g %g %g\n", v, vf[v * sw], vf[v * sw + 1], vf[v * sw + 2], vf[v * sw + 3]);
        }
        LOG("[trace]   cull %u front %u, color formats %d %d, blend_on %#x chmask %08x, depth test %u write %u\n", st.poly[0],
            st.poly[1], (int)pass.color[0], (int)pass.color[1], st.color[0], st.chmask, st.ds[0], st.ds[1]);
    }
    // the pipeline
    k.ncolor = pass.ncolor;
    memcpy(k.color, pass.color, sizeof k.color);
    k.depth = pass.depth;
    k.stencil = pass.stencil;
    k.samples = pass.samples;
    for (uint32_t i = 0; i < k.ncolor; i++) memcpy(k.blend[i], st.blend[i], 8);
    k.chmask = st.chmask & (k.ncolor >= 8 ? 0xFFFFFFFFu : ((1u << (4 * k.ncolor)) - 1));
    k.blend_on = st.color[0];
    k.topo = (uint8_t)topo;
    k.poly_mode = st.poly[2] <= 2 ? st.poly[2] : 2;
    k.a2c = st.ms[0xC];
    VkPipeline pl = pipeline(&k);
    PROF_MARK(5);
    if (!pl) { skip(SKIP_PIPE); return; }
    {   // frame interpolation: the draw across frames is its program, its arguments and its target's size (LAS's key)
        uint64_t key = 0xcbf29ce484222325ull;
        uint64_t parts[9] = {(uint64_t)(uintptr_t)st.prog, mode, (uint64_t)(int64_t)itype, count, itype < 0 ? first : 0,
                             instances, pass.ext.width, pass.ext.height, pass.ncolor};
        key = fnv(key, parts, sizeof parts);
        interp_draw(key | 1, pass.ncolor == 0);
    }
    VkDescriptorSet sets[2] = {stage_set(pr, 0, pr->vs), VK_NULL_HANDLE};
    if (pr->fs) sets[1] = stage_set(pr, 1, pr->fs);
    PROF_MARK(6);
    if (!sets[0] || (pr->fs && !sets[1])) { skip(SKIP_MEM); return; }
    VkCommandBuffer cb = cmd();
    static VkPipeline last_pl;
    if (!g_dyn_ok || pl != last_pl) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl);
    last_pl = pl;
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pr->layout, 0, pr->fs ? 2 : 1, sets, 0, NULL);
    for (int s = 0; s < 32; s++) if (used & (1u << s)) vkCmdBindVertexBuffers(cb, (uint32_t)s, 1, &vbufs[s], &voffs[s]);
    VkDeviceSize zoff = 0;
    if (!g_dyn_ok) vkCmdBindVertexBuffers(cb, ZERO_BINDING, 1, &g_zero.buf, &zoff);   // (the same for every draw)
    // dynamic state
    float ks = pass.sc > 0 ? pass.sc : 1;
    float vx = st.vp[0] * ks, vy = st.vp[1] * ks, vw = st.vp[2] * ks, vh = st.vp[3] * ks;
    if (vw <= 0) vw = (float)pass.ext.width;
    if (vh == 0) vh = (float)pass.ext.height;
    VkViewport vpt = {vx, vy + vh, vw, -vh, fminf(fmaxf(st.dr[0], 0), 1), fminf(fmaxf(st.dr[1], 0), 1)};
    // dynamic state, only what changed since the last draw in this command buffer (g_dyn; ~25 calls a draw were ~1 ms
    // a frame); every pipeline has all of it dynamic, so it carries across pipeline binds and passes
    VkRect2D sc = scissor_rect();
    uint8_t cull = st.poly[0];
    static int nocull = -1;                                    // KOPPILE_VK_NO_CULL=1: never cull (debugging)
    if (nocull < 0) nocull = getenv("KOPPILE_VK_NO_CULL") != NULL;
    if (nocull) cull = 0;
    int ccw = st.poly[1] == 1;
    int has_depth = pass.depth != VK_FORMAT_UNDEFINED, has_stencil = pass.stencil != VK_FORMAT_UNDEFINED;
    uint32_t ops = st.ds[5] | st.ds[6] << 8 | st.ds[7] << 16;
    Dyn d;
    memset(&d, 0, sizeof d);
    d.vp = vpt;
    d.sc = sc;
    memcpy(d.bias, st.poly_offset, sizeof d.bias);
    d.bias_on = (st.poly[3] & 4) != 0;
    memcpy(d.blendc, st.blendc, sizeof d.blendc);
    d.cull = cull == 1 ? VK_CULL_MODE_FRONT_BIT : cull == 2 ? VK_CULL_MODE_BACK_BIT : cull == 3 ? VK_CULL_MODE_FRONT_AND_BACK : VK_CULL_MODE_NONE;
    d.front = (ccw != pr->vkey.flip_y) ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    d.topo = quads ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : vt;
    d.restart = st.prim_restart && !quads && (vt == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || vt == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || vt == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) && itype >= 0;
    d.dtest = has_depth && st.ds[0];
    d.dwrite = has_depth && st.ds[1];
    d.dcmp = compare_fn(st.ds[2]);
    d.stest = has_stencil && st.ds[3];
    for (int f = 0; f < 2; f++) {
        uint32_t o = ops >> (12 * f);
        d.sop[f][0] = stencil_op(o & 0xF), d.sop[f][1] = stencil_op((o >> 8) & 0xF), d.sop[f][2] = stencil_op((o >> 4) & 0xF);
        d.sop[f][3] = compare_fn(f ? st.ds[4] >> 4 : st.ds[4] & 0xF);
        d.smask[f][0] = st.st_vmask[f], d.smask[f][1] = st.st_wmask[f], d.smask[f][2] = st.st_ref[f];
    }
    int all = !g_dyn_ok;
#define CHANGED(f) (all || memcmp(&d.f, &g_dyn.f, sizeof d.f))
    if (all) {                                                 // (constant)
        vkCmdSetLineWidth(cb, 1.0f);
        vkCmdSetDepthBounds(cb, 0.0f, 1.0f);
        vkCmdSetDepthBoundsTestEnable(cb, VK_FALSE);
    }
    if (CHANGED(vp)) vkCmdSetViewport(cb, 0, 1, &d.vp);
    if (CHANGED(sc)) vkCmdSetScissor(cb, 0, 1, &d.sc);
    if (CHANGED(bias)) vkCmdSetDepthBias(cb, d.bias[1], d.bias[2], d.bias[0]);
    if (CHANGED(bias_on)) vkCmdSetDepthBiasEnable(cb, d.bias_on);
    if (CHANGED(blendc)) vkCmdSetBlendConstants(cb, d.blendc);
    if (CHANGED(cull)) vkCmdSetCullMode(cb, d.cull);
    if (CHANGED(front)) vkCmdSetFrontFace(cb, d.front);
    if (CHANGED(topo)) vkCmdSetPrimitiveTopology(cb, d.topo);
    if (CHANGED(restart)) vkCmdSetPrimitiveRestartEnable(cb, d.restart);
    if (CHANGED(dtest)) vkCmdSetDepthTestEnable(cb, d.dtest);
    if (CHANGED(dwrite)) vkCmdSetDepthWriteEnable(cb, d.dwrite);
    if (CHANGED(dcmp)) vkCmdSetDepthCompareOp(cb, d.dcmp);
    if (CHANGED(stest)) vkCmdSetStencilTestEnable(cb, d.stest);
    for (int f = 0; f < 2; f++) {
        VkStencilFaceFlags face = f ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
        if (CHANGED(sop[f])) vkCmdSetStencilOp(cb, face, d.sop[f][0], d.sop[f][1], d.sop[f][2], d.sop[f][3]);
        if (all || d.smask[f][0] != g_dyn.smask[f][0]) vkCmdSetStencilCompareMask(cb, face, d.smask[f][0]);
        if (all || d.smask[f][1] != g_dyn.smask[f][1]) vkCmdSetStencilWriteMask(cb, face, d.smask[f][1]);
        if (all || d.smask[f][2] != g_dyn.smask[f][2]) vkCmdSetStencilReference(cb, face, d.smask[f][2]);
    }
#undef CHANGED
    g_dyn = d;
    g_dyn_ok = 1;
    if (itype >= 0 || quads) {
        vkCmdBindIndexBuffer(cb, ibufv, ioff, ivt);
        vkCmdDrawIndexed(cb, icount, instances, 0, base_vertex, base_instance);
    } else {
        vkCmdDraw(cb, count, instances, first, base_instance);
    }
    PROF_MARK(7);
    g_draws++;
}

// ================================================================== debug: every target of one frame
// KOPPILE_VK_DUMP_RT=n[,m...]: during presents n, m, color target 0 each time the game moves off a target it drew into, as
// build/tmp/rt_<n>_<seq>_<w>x<h>_f<nvn format>.ppm (blitted to RGBA8: HDR clamps to 1). Local only: game output.
#define RT_MAX 256
#define RT_BUF (256ull << 20)
static int g_rt_on;
static Ring g_rt_buf;
static TexBk *g_rt_scratch;
static struct { uint64_t off; uint32_t w, h, fmt; } g_rts[RT_MAX];
static int g_nrt;
static uint64_t g_rt_used, g_rt_draws0;

static void rt_capture(NvnTexture *t) {
    TexBk *b = t ? t->backend : NULL;
    if (!b || b->aspect != VK_IMAGE_ASPECT_COLOR_BIT || b->samples != 1 || g_nrt >= RT_MAX) return;
    if (!(fmt_features(b->fmt) & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) return;
    // float copy, at most 640 (KOPPILE_VK_DUMP_RT_MAX) wide (nearest), so NaN and Inf can be told apart from black
    static int cap;
    if (!cap) cap = getenv("KOPPILE_VK_DUMP_RT_MAX") ? atoi(getenv("KOPPILE_VK_DUMP_RT_MAX")) : 640;
    uint32_t w = b->w, h = b->h;
    while ((int)w > cap || (int)h > cap) { w = (w + 1) / 2; h = (h + 1) / 2; }
    uint64_t need = (uint64_t)w * h * 16;
    if (g_rt_used + need > RT_BUF) return;
    if (!g_rt_buf.buf) make_buffer(&g_rt_buf, RT_BUF, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (!g_rt_scratch) g_rt_scratch = make_image(0x2e, VK_FORMAT_R32G32B32A32_SFLOAT, 1, 640, 640, 1, 1, 1, 1);
    if (!g_rt_scratch) return;
    VkCommandBuffer cb = cmd();
    barrier_all();
    VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)b->w, (int32_t)b->h, 1}},
                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)w, (int32_t)h, 1}}};
    vkCmdBlitImage(cb, b->img, VK_IMAGE_LAYOUT_GENERAL, g_rt_scratch->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_NEAREST);
    barrier_all();
    VkBufferImageCopy c = {.bufferOffset = g_rt_used, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
    vkCmdCopyImageToBuffer(cb, g_rt_scratch->img, VK_IMAGE_LAYOUT_GENERAL, g_rt_buf.buf, 1, &c);
    barrier_all();
    g_rts[g_nrt].off = g_rt_used; g_rts[g_nrt].w = w; g_rts[g_nrt].h = h; g_rts[g_nrt].fmt = t->format;
    if (g_trace) LOG("[trace] (the pass above is rt %03d)\n", g_nrt);
    g_nrt++;
    g_rt_used += need;
}

static void rt_write(unsigned long long frame) {
    for (int i = 0; i < g_nrt; i++) {
        char path[96];
        snprintf(path, sizeof path, "build/tmp/rt_%llu_%03d_%ux%u_f%x.ppm", frame, i, g_rts[i].w, g_rts[i].h, g_rts[i].fmt);
        uint64_t n = (uint64_t)g_rts[i].w * g_rts[i].h;
        float *px = malloc(n * 16);
        uint8_t *rgb = malloc(n * 3);
        if (!px || !rgb) { free(px); free(rgb); break; }
        memcpy(px, g_rt_buf.ptr + g_rts[i].off, n * 16);
        float mn[4] = {1e30f, 1e30f, 1e30f, 1e30f}, mx[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
        uint64_t nans = 0, infs = 0;
        for (uint64_t j = 0; j < n; j++)
            for (int c = 0; c < 4; c++) {
                float v = px[j * 4 + c];
                if (isnan(v)) { nans++; v = 0; }
                else if (isinf(v)) { infs++; v = v > 0 ? 1e30f : -1e30f; }
                if (v < mn[c]) mn[c] = v;
                if (v > mx[c]) mx[c] = v;
                if (c < 3) rgb[j * 3 + c] = (uint8_t)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255.0f + 0.5f);
            }
        LOG("[vk]   rt %03d %ux%u fmt %#x: r %g..%g g %g..%g b %g..%g a %g..%g, %llu NaN, %llu Inf\n", i, g_rts[i].w, g_rts[i].h,
            g_rts[i].fmt, mn[0], mx[0], mn[1], mx[1], mn[2], mx[2], mn[3], mx[3], (unsigned long long)nans, (unsigned long long)infs);
        FILE *o = fopen(path, "wb");
        if (o) { fprintf(o, "P6 %u %u 255\n", g_rts[i].w, g_rts[i].h); fwrite(rgb, 1, n * 3, o); fclose(o); }
        free(px); free(rgb);
    }
    LOG("[vk] saved %d render targets of present %llu\n", g_nrt, frame);
    g_nrt = 0;
    g_rt_used = 0;
}

// ================================================================== the command walker
typedef struct {
    uint64_t tex[8];
    NvnTextureView views[8];
    uint8_t has_view[8];
    uint64_t depth;
    NvnTextureView dview;
    uint8_t has_dview;
} RtRec;                                                       // (cmdbuf.c)
static void set_render_targets(const CmdRec *r) {
    const RtRec *rt = (const RtRec *)r->extra;
    pass_end();
    if (g_rt_on && g_draws != g_rt_draws0 && st.ncolor > 0) rt_capture(st.color_t[0]);
    g_rt_draws0 = g_draws;
    st.ncolor = (int)r->x[0];
    for (int i = 0; i < 8; i++) {
        st.color_t[i] = i < st.ncolor ? (NvnTexture *)(uintptr_t)rt->tex[i] : NULL;
        st.has_cview[i] = rt->has_view[i];
        st.cview[i] = rt->views[i];
    }
    while (st.ncolor > 0 && !st.color_t[st.ncolor - 1]) st.ncolor--;
    st.depth_t = (NvnTexture *)(uintptr_t)rt->depth;
    st.has_dview = rt->has_dview;
    st.dview = rt->dview;
}

typedef struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; } TexRef;   // (cmdbuf.c)

static void clear_color(const CmdRec *r) {
    if (!pass_begin()) return;
    uint32_t i = (uint32_t)r->x[0];
    if (i >= pass.ncolor || pass.color[i] == VK_FORMAT_UNDEFINED) return;
    VkClearAttachment a = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = i};
    memcpy(&a.clearValue.color, r->extra, 16);                 // float / int / uint: the same 16 bytes
    VkClearRect rc = {scissor_rect(), 0, 1};
    if (rc.rect.extent.width && rc.rect.extent.height) vkCmdClearAttachments(cmd(), 1, &a, 1, &rc);
}

static void clear_depth_stencil(const CmdRec *r) {
    if (!pass_begin()) return;
    VkImageAspectFlags asp = 0;
    if (pass.depth && r->x[0]) asp |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (pass.stencil && r->x[2]) asp |= VK_IMAGE_ASPECT_STENCIL_BIT;
    if (!asp) return;
    VkClearAttachment a = {.aspectMask = asp};
    a.clearValue.depthStencil.depth = fminf(fmaxf(r->f[0], 0), 1);
    a.clearValue.depthStencil.stencil = (uint32_t)r->x[1];
    VkClearRect rc = {scissor_rect(), 0, 1};
    if (rc.rect.extent.width && rc.rect.extent.height) vkCmdClearAttachments(cmd(), 1, &a, 1, &rc);
}

static void clear_texture(const CmdRec *r) {
    typedef struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; float color[4]; } ClearTexRec;
    const ClearTexRec *c = (const ClearTexRec *)r->extra;
    NvnTexture *t = (NvnTexture *)(uintptr_t)c->tex;
    TexBk *b = tex_bk(t);
    if (!b) return;
    pass_end();
    b->gpu = b->uploaded = 1;
    uint32_t lv = c->has_view && (c->view.setmask & 1) ? c->view.base_level : 0;
    VkImageSubresourceRange rng = {b->aspect, lv, 1, 0, VK_REMAINING_ARRAY_LAYERS};
    if (b->aspect == VK_IMAGE_ASPECT_COLOR_BIT) {
        VkClearColorValue v;
        memcpy(&v, c->color, 16);
        vkCmdClearColorImage(cmd(), b->img, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &rng);
    } else {
        VkClearDepthStencilValue v = {fminf(fmaxf(c->color[0], 0), 1), 0};
        vkCmdClearDepthStencilImage(cmd(), b->img, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &rng);
    }
    barrier_all();
}

static void ref_sub(const TexRef *t, TexBk *b, uint32_t *lv, uint32_t *ly) {
    *lv = t->has_view && (t->view.setmask & 1) ? t->view.base_level : 0;
    *ly = t->has_view && (t->view.setmask & 2) ? t->view.min_layer : 0;
    if (*lv >= b->levels) *lv = b->levels - 1;
}

static void copy_tex_tex(const TexRef *s, const TexRef *d, uint32_t flags, int downsample) {
    NvnTexture *st_ = (NvnTexture *)(uintptr_t)s->tex, *dt = (NvnTexture *)(uintptr_t)d->tex;
    TexBk *sb = tex_bk(st_), *db = tex_bk(dt);
    if (!sb || !db) return;
    pass_end();
    if (!sb->uploaded && !sb->gpu) upload(st_, sb);
    db->gpu = db->uploaded = 1;
    uint32_t slv, sly, dlv, dly;
    ref_sub(s, sb, &slv, &sly);
    ref_sub(d, db, &dlv, &dly);
    int32_t sx = s->region[0], sy = s->region[1], sw = s->region[3], sh = s->region[4];
    int32_t dx = d->region[0], dy = d->region[1], dw = d->region[3], dh = d->region[4];
    if (sb->sc != 1) sx = (int32_t)(sx * sb->sc), sy = (int32_t)(sy * sb->sc), sw = (int32_t)ceilf(sw * sb->sc), sh = (int32_t)ceilf(sh * sb->sc);
    if (db->sc != 1) dx = (int32_t)(dx * db->sc), dy = (int32_t)(dy * db->sc), dw = (int32_t)ceilf(dw * db->sc), dh = (int32_t)ceilf(dh * db->sc);
    if (downsample || (!sw && !sh)) { sx = sy = 0; sw = (int32_t)(sb->w >> slv); sh = (int32_t)(sb->h >> slv); }
    if (downsample || (!dw && !dh)) { dx = dy = 0; dw = (int32_t)(db->w >> dlv); dh = (int32_t)(db->h >> dlv); }
    VkImageAspectFlags sa = sb->aspect, da = db->aspect;
    if (sb->samples > 1 && db->samples == 1 && sw == dw && sh == dh && sa == VK_IMAGE_ASPECT_COLOR_BIT) {
        VkImageResolve rv = {{sa, slv, sly, 1}, {sx, sy, 0}, {da, dlv, dly, 1}, {dx, dy, 0}, {(uint32_t)sw, (uint32_t)sh, 1}};
        vkCmdResolveImage(cmd(), sb->img, VK_IMAGE_LAYOUT_GENERAL, db->img, VK_IMAGE_LAYOUT_GENERAL, 1, &rv);
    } else if (sw == dw && sh == dh && sb->fmt == db->fmt && sb->samples == db->samples) {
        VkImageCopy cp = {{sa, slv, sly, 1}, {sx, sy, 0}, {da, dlv, dly, 1}, {dx, dy, 0}, {(uint32_t)sw, (uint32_t)sh, 1}};
        vkCmdCopyImage(cmd(), sb->img, VK_IMAGE_LAYOUT_GENERAL, db->img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    } else if (sb->samples == 1 && db->samples == 1) {
        VkImageBlit bl = {{sa, slv, sly, 1}, {{sx, sy, 0}, {sx + sw, sy + sh, 1}}, {da, dlv, dly, 1}, {{dx, dy, 0}, {dx + dw, dy + dh, 1}}};
        vkCmdBlitImage(cmd(), sb->img, VK_IMAGE_LAYOUT_GENERAL, db->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl,
                       (flags & 1) && sa == VK_IMAGE_ASPECT_COLOR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    } else {
        static int nlog;
        if (nlog++ < 4) LOG("[vk] texture copy %ux%u x%u -> %ux%u x%u not done\n", sb->w, sb->h, sb->samples, db->w, db->h, db->samples);
    }
    barrier_all();
}

static uint32_t g_copy_stride[2];

static void copy_buf_tex(const CmdRec *r) {
    const TexRef *d = (const TexRef *)r->extra;
    NvnTexture *t = (NvnTexture *)(uintptr_t)d->tex;
    TexBk *b = tex_bk(t);
    if (!b || !t->layout.fmt) return;
    pass_end();
    b->gpu = b->uploaded = 1;
    const FormatInfo *fi = t->layout.fmt;
    uint32_t lv, ly;
    ref_sub(d, b, &lv, &ly);
    uint32_t w = (uint32_t)d->region[3], h = (uint32_t)d->region[4], dd = d->region[5] > 0 ? (uint32_t)d->region[5] : 1;
    if (!w || !h) return;
    if (b->sc != 1) {   // shortcut: CPU texels into a render-scaled image are dropped; blit from a staging image if one shows up
        static int nlog;
        if (nlog++ < 4) LOG("[vk] a copy into a render-scaled %ux%u image skipped\n", t->width, t->height);
        return;
    }
    uint32_t wb = (w + fi->bw - 1) / fi->bw, hb = (h + fi->bh - 1) / fi->bh;
    uint32_t row = g_copy_stride[0] ? g_copy_stride[0] : wb * fi->bpb;
    uint32_t img = g_copy_stride[1] ? g_copy_stride[1] : row * hb;
    uint64_t size = (uint64_t)img * (dd - 1) + (uint64_t)row * (hb - 1) + (uint64_t)wb * fi->bpb;
    VkDeviceSize off = guest_copy(r->x[0], size, size);
    if (off == UINT64_MAX) return;
    VkBufferImageCopy c = {.bufferOffset = off, .bufferRowLength = row / fi->bpb * fi->bw, .bufferImageHeight = img / row * fi->bh,
                           .imageSubresource = {b->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : b->aspect, lv, b->is3d ? 0 : ly + (uint32_t)d->region[2], 1},
                           .imageOffset = {d->region[0], d->region[1], b->is3d ? d->region[2] : 0},
                           .imageExtent = {w, h, b->is3d ? dd : 1}};
    vkCmdCopyBufferToImage(cmd(), FRC->ring.buf, b->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    barrier_all();
}

static uint64_t g_unhandled[CMD_COUNT];


static void trace(const CmdRec *r) {
    switch (r->op) {
    case CMD_SET_RENDER_TARGETS: {
        const RtRec *rt = (const RtRec *)r->extra;
        NvnTexture *c0 = (NvnTexture *)(uintptr_t)rt->tex[0], *d = (NvnTexture *)(uintptr_t)rt->depth;
        LOG("[trace] render targets n=%llu c0=%ux%u fmt %#x at %08llx image %p (%s), depth %ux%u fmt %#x at %08llx image %p\n",
            (unsigned long long)r->x[0], c0 ? c0->width : 0, c0 ? c0->height : 0, c0 ? c0->format : 0,
            c0 ? (unsigned long long)c0->addr : 0ull, c0 ? c0->backend : NULL, c0 ? c0->label : "", d ? d->width : 0,
            d ? d->height : 0, d ? d->format : 0, d ? (unsigned long long)d->addr : 0ull, d ? d->backend : NULL);
        break;
    }
    case CMD_BIND_TEXTURES: {
        uint64_t h = *(const uint64_t *)r->extra;
        uint32_t tic = (uint32_t)(h & 0xFFFFF);
        NvnTexture *t = h && st.tpool && tic < (uint32_t)st.tpool->count ? ((NvnTexEntry *)st.tpool->entries)[tic].tex : NULL;
        LOG("[trace] textures stage %llu first %llu count %llu: %llx = %ux%u fmt %#x at %08llx image %p flags %#x stride %llu\n", (unsigned long long)r->x[0],
            (unsigned long long)r->x[1], (unsigned long long)r->x[2], (unsigned long long)h, t ? t->width : 0, t ? t->height : 0,
            t ? t->format : 0, t ? (unsigned long long)t->addr : 0ull, t ? t->backend : NULL, t ? t->flags : 0,
            t ? (unsigned long long)t->stride : 0ull);
        break;
    }
    case CMD_COPY_BUFFER_TO_TEXTURE: {
        const TexRef *d = (const TexRef *)r->extra;
        NvnTexture *t = (NvnTexture *)(uintptr_t)d->tex;
        LOG("[trace] copy buffer %08llx -> %ux%u fmt %#x at %08x region %d %d %d %dx%dx%d, strides %u %u\n", (unsigned long long)r->x[0],
            t ? t->width : 0, t ? t->height : 0, t ? t->format : 0, t ? t->addr : 0, d->region[0], d->region[1], d->region[2],
            d->region[3], d->region[4], d->region[5], g_copy_stride[0], g_copy_stride[1]);
        break;
    }
    case CMD_SET_COPY_STRIDES: LOG("[trace] copy strides %llu %llu\n", (unsigned long long)r->x[0], (unsigned long long)r->x[1]); break;
    case CMD_CLEAR_COLOR: { const float *f = (const float *)r->extra; LOG("[trace] clear color %llu: %g %g %g %g mask %llx\n", (unsigned long long)r->x[0], f[0], f[1], f[2], f[3], (unsigned long long)r->x[2]); break; }
    case CMD_CLEAR_TEXTURE: {
        typedef struct { uint64_t tex; NvnTextureView view; uint8_t has_view; int32_t region[6]; float color[4]; } ClearTexRec;
        const ClearTexRec *c = (const ClearTexRec *)r->extra;
        const NvnTexture *t = (const NvnTexture *)(uintptr_t)c->tex;
        LOG("[trace] clear texture %ux%u fmt %#x at %08llx: region %d %d %d %dx%dx%d, colour %g %g %g %g\n", t ? t->width : 0,
            t ? t->height : 0, t ? t->format : 0, t ? (unsigned long long)t->addr : 0ull, c->region[0], c->region[1], c->region[2],
            c->region[3], c->region[4], c->region[5], c->color[0], c->color[1], c->color[2], c->color[3]);
        break;
    }
    case CMD_DRAW_ARRAYS: LOG("[trace] draw arrays mode %llu first %llu count %llu (prog %p)\n", (unsigned long long)r->x[0], (unsigned long long)r->x[1], (unsigned long long)r->x[2], (void *)st.prog); break;
    case CMD_DRAW_ELEMENTS: LOG("[trace] draw elements mode %llu type %llu count %llu (prog %p)\n", (unsigned long long)r->x[0], (unsigned long long)r->x[1], (unsigned long long)r->x[2], (void *)st.prog); break;
    case CMD_SET_VIEWPORTS: { const float *f = (const float *)r->extra; LOG("[trace] viewport %g %g %g %g\n", f[0], f[1], f[2], f[3]); break; }
    case CMD_SET_SCISSORS: { const int32_t *v = (const int32_t *)r->extra; LOG("[trace] scissor %d %d %d %d\n", v[0], v[1], v[2], v[3]); break; }
    case CMD_BIND_PROGRAM: {
        NvnProgram *p = (NvnProgram *)(uintptr_t)r->x[0];
        LOG("[trace] program vs %08x fs %08x\n", p ? p->stages[0].code_addr : 0, p ? p->stages[1].code_addr : 0);
        break;
    }
    case CMD_BIND_BLEND: LOG("[trace] blend t%u %u %u %u %u eq %u %u\n", r->extra[0], r->extra[1], r->extra[2], r->extra[3], r->extra[4], r->extra[5], r->extra[6]); break;
    case CMD_BIND_COLOR: LOG("[trace] color state blend %#x\n", r->extra[0]); break;
    case CMD_BIND_CHANNEL_MASK: LOG("[trace] channel mask %08x\n", *(const uint32_t *)r->extra); break;
    default: LOG("[trace] op %u\n", r->op);
    }
}

static void exec_rec(const CmdRec *r) {
    if (g_trace) trace(r);
    switch (r->op) {
    case CMD_BIND_PROGRAM: st.prog = (NvnProgram *)(uintptr_t)r->x[0]; break;
    case CMD_BIND_BLEND: { uint8_t t = r->extra[0]; if (t < 8) memcpy(st.blend[t], r->extra, 8); break; }
    case CMD_BIND_CHANNEL_MASK: memcpy(&st.chmask, r->extra, 4); break;
    case CMD_BIND_COLOR: memcpy(st.color, r->extra, 4); break;
    case CMD_BIND_DEPTH_STENCIL: memcpy(st.ds, r->extra, 8); break;
    case CMD_BIND_MULTISAMPLE: memcpy(st.ms, r->extra, 0x18); break;
    case CMD_BIND_POLYGON: memcpy(st.poly, r->extra, 4); break;
    case CMD_BIND_VERTEX_ATTRIB: {
        int n = (int)r->x[0] < 32 ? (int)r->x[0] : 32;
        memcpy(st.attrib, r->extra, (size_t)n * 4);
        for (int i = n; i < 32; i++) st.attrib[i] = 0;
        st.nattrib = n;
        break;
    }
    case CMD_BIND_VERTEX_STREAM: {
        int n = (int)r->x[0] < 32 ? (int)r->x[0] : 32;
        memcpy(st.stream, r->extra, (size_t)n * 8);
        st.nstream = n;
        break;
    }
    case CMD_BIND_VERTEX_BUFFERS:
        for (uint64_t i = 0; i < r->x[1]; i++)
            if (r->x[0] + i < 32) memcpy(&st.vb[r->x[0] + i], r->extra + i * 16, 16);
        break;
    case CMD_BIND_UNIFORM_BUFFERS:
        if (r->x[0] < 6) for (uint64_t i = 0; i < r->x[2]; i++)
            if (r->x[1] + i < 18) memcpy(&st.ubo[r->x[0]][r->x[1] + i], r->extra + i * 16, 16);
        break;
    case CMD_BIND_STORAGE_BUFFERS:
        if (r->x[0] < 6) for (uint64_t i = 0; i < r->x[2]; i++)
            if (r->x[1] + i < 16) memcpy(&st.ssbo[r->x[0]][r->x[1] + i], r->extra + i * 16, 16);
        break;
    case CMD_BIND_TEXTURES:
        if (r->x[0] < 6) for (uint64_t i = 0; i < r->x[2]; i++)
            if (r->x[1] + i < 32) memcpy(&st.tex[r->x[0]][r->x[1] + i], r->extra + i * 8, 8);
        break;
    case CMD_SET_TEXTURE_POOL: st.tpool = (NvnDescPool *)(uintptr_t)r->x[0]; break;
    case CMD_SET_SAMPLER_POOL: st.spool = (NvnDescPool *)(uintptr_t)r->x[0]; break;
    case CMD_SET_RENDER_TARGETS: set_render_targets(r); break;
    case CMD_SET_VIEWPORTS: if (r->x[0] == 0 && r->x[1]) memcpy(st.vp, r->extra, 16); break;
    case CMD_SET_SCISSORS: if (r->x[0] == 0 && r->x[1]) memcpy(st.sc, r->extra, 16); break;
    case CMD_SET_DEPTH_RANGES: if (r->x[0] == 0 && r->x[1]) memcpy(st.dr, r->extra, 8); break;
    case CMD_SET_BLEND_COLOR: memcpy(st.blendc, r->extra, 16); break;
    case CMD_SET_STENCIL: {
        uint32_t faces = (uint32_t)r->x[0], v = (uint32_t)r->x[1];
        uint32_t *dst = r->x[6] == 0 ? st.st_ref : r->x[6] == 1 ? st.st_wmask : st.st_vmask;
        if (faces & 1) dst[0] = v;
        if (faces & 2) dst[1] = v;
        break;
    }
    case CMD_SET_PRIMITIVE_RESTART: st.prim_restart = (uint32_t)r->x[0]; st.restart_index = (uint32_t)r->x[1]; break;
    case CMD_SET_POLYGON_OFFSET: memcpy(st.poly_offset, r->f, 12); break;
    case CMD_SET_LINE_WIDTH: st.line_width = r->f[0]; break;
    case CMD_CLEAR_COLOR: clear_color(r); break;
    case CMD_CLEAR_DEPTH_STENCIL: clear_depth_stencil(r); break;
    case CMD_CLEAR_TEXTURE: clear_texture(r); break;
    case CMD_DRAW_ARRAYS: draw((uint32_t)r->x[0], -1, (uint32_t)r->x[1], (uint32_t)r->x[2], 0, 0, (uint32_t)r->x[3], (uint32_t)r->x[4]); break;
    case CMD_DRAW_ELEMENTS:
        draw((uint32_t)r->x[0], (int)r->x[1], 0, (uint32_t)r->x[2], r->x[3], (int32_t)r->x[4], (uint32_t)r->x[5], (uint32_t)r->x[6]);
        break;
    case CMD_COPY_BUFFER_TO_TEXTURE: copy_buf_tex(r); break;
    case CMD_COPY_TEXTURE_TO_TEXTURE: { const TexRef *t = (const TexRef *)r->extra; copy_tex_tex(&t[0], &t[1], (uint32_t)r->x[6], 0); break; }
    case CMD_DOWNSAMPLE: { const TexRef *t = (const TexRef *)r->extra; copy_tex_tex(&t[0], &t[1], 1, 1); break; }
    case CMD_COPY_BUFFER_TO_BUFFER:
        if (g_interp_replaying) break;                         // (a replay writes no guest memory: the game owns it now)
        if (r->x[0] && r->x[1] && r->x[2] && r->x[0] + r->x[2] <= 0x100000000ull && r->x[1] + r->x[2] <= 0x100000000ull)
            memmove(rt_mem + r->x[1], rt_mem + r->x[0], (size_t)r->x[2]);
        dedupe_reset();
        break;
    case CMD_UPDATE_UNIFORM_BUFFER:                            // the GPU writes the buffer in order: write guest memory now
        if (g_interp_replaying) break;                         // (the replay's draws read the logged copies)
        if (r->x[0] && r->x[0] + r->x[2] + r->x[3] <= 0x100000000ull) memcpy(rt_mem + r->x[0] + r->x[2], r->extra, (size_t)r->x[3]);
        dedupe_reset();
        break;
    case CMD_SET_COPY_STRIDES: g_copy_stride[0] = (uint32_t)r->x[0]; g_copy_stride[1] = (uint32_t)r->x[1]; break;
    case CMD_BARRIER: case CMD_FENCE_SYNC: case CMD_WAIT_SYNC: case CMD_REPORT_COUNTER: case CMD_SET_RENDER_ENABLE:
    case CMD_SET_SAMPLE_MASK: case CMD_SET_ALPHA_REF: case CMD_SET_DEPTH_BOUNDS: case CMD_SET_POINT_SIZE:
    case CMD_DISCARD_COLOR: case CMD_DISCARD_DEPTH_STENCIL: case CMD_BIND_IMAGES:
        break;
    default:
        if (!g_unhandled[r->op]++) LOG("[vk] command %u not drawn yet\n", r->op);
    }
}

int pace_due(void);   // exec.c
void pace_poll(void);
void pace_pend(int slot, uint64_t at);
// The frame's tape (frame interpolation): every command its lists ran, copied in order as the frame's own walk runs
// them, so its replays read neither the game's command memory nor its records, which the game rewrites as soon as
// the frame counts as drawn (exec.c lets it go on before the in-betweens are made: its fence waited for them, ~25 ms
// at 180 Hz, and the game ran at 27 a second). Over TAPE_MAX: replays walk the lists as before, and the game waits.
#define TAPE_MAX (96u << 20)
static uint8_t *g_tape;
static size_t g_tape_n, g_tape_cap;
static int g_tape_rec, g_tape_ok;   // recording now (the frame's own walk); the tape holds the whole frame
static uint32_t *g_tape_lists, g_ntape_lists, g_tape_lists_cap;   // where each list starts
static void tape_add(const CmdRec *r) {
    size_t n = (r->size + 7) & ~(size_t)7;
    if (!g_tape_ok || g_tape_n + n > TAPE_MAX) { g_tape_ok = 0; return; }
    if (g_tape_n + n > g_tape_cap) {
        size_t c = g_tape_cap ? g_tape_cap * 2 : (8u << 20);
        while (c < g_tape_n + n) c *= 2;
        uint8_t *t = realloc(g_tape, c);
        if (!t) { g_tape_ok = 0; return; }
        g_tape = t, g_tape_cap = c;
    }
    memcpy(g_tape + g_tape_n, r, r->size);
    ((CmdRec *)(g_tape + g_tape_n))->size = (uint32_t)n;
    g_tape_n += n;
}
static void tape_list(void) {
    if (!g_tape_ok) return;
    if (g_ntape_lists == g_tape_lists_cap) {
        uint32_t c = g_tape_lists_cap ? g_tape_lists_cap * 2 : 1024, *l = realloc(g_tape_lists, c * sizeof *l);
        if (!l) { g_tape_ok = 0; return; }
        g_tape_lists = l, g_tape_lists_cap = c;
    }
    g_tape_lists[g_ntape_lists++] = (uint32_t)g_tape_n;
}
// (exec.c) the in-betweens can be made from the tape: the frame may count as drawn before them
int render_tape_ok(void) {
    static int on = -1;   // KOPPILE_INTERP_TAPE=0: replays walk the game's lists, and the frame counts as drawn after them
    if (on < 0) { const char *e = getenv("KOPPILE_INTERP_TAPE"); on = !e || atoi(e); }
    return on && g_tape_ok && g_ntape_lists;
}
// Storage that global-memory shaders read (vs_4b773000 in Mission stage 1), as the frame's own draw read it: a replay
// copies these bytes, not guest memory the game may be writing for the next frame by then
typedef struct { uint64_t addr, size, off; } GmemSnap;
static GmemSnap *g_gsnap;
static uint8_t *g_gsnap_bytes;
static uint32_t g_ngsnap, g_gsnap_cap;
static size_t g_gsnap_n, g_gsnap_bcap;
static const void *gmem_snap(uint64_t addr, uint64_t size) {
    for (uint32_t i = 0; i < g_ngsnap; i++)
        if (g_gsnap[i].addr == addr && g_gsnap[i].size >= size) return g_gsnap_bytes + g_gsnap[i].off;
    if (g_interp_replaying || !g_tape_rec || addr + size > 0x100000000ull) return NULL;
    if (g_ngsnap == g_gsnap_cap) {
        uint32_t c = g_gsnap_cap ? g_gsnap_cap * 2 : 64;
        GmemSnap *s = realloc(g_gsnap, c * sizeof *s);
        if (!s) return NULL;
        g_gsnap = s, g_gsnap_cap = c;
    }
    if (g_gsnap_n + size > g_gsnap_bcap) {
        size_t c = g_gsnap_bcap ? g_gsnap_bcap * 2 : (1u << 20);
        while (c < g_gsnap_n + size) c *= 2;
        uint8_t *b = realloc(g_gsnap_bytes, c);
        if (!b) return NULL;
        g_gsnap_bytes = b, g_gsnap_bcap = c;
    }
    memcpy(g_gsnap_bytes + g_gsnap_n, rt_mem + addr, size);
    g_gsnap[g_ngsnap++] = (GmemSnap){addr, size, g_gsnap_n};
    g_gsnap_n += (size + 15) & ~(size_t)15;
    return g_gsnap_bytes + g_gsnap[g_ngsnap - 1].off;
}
static void walk(uint32_t at, int depth) {
    for (int n = 0; n < 1 << 22 && at; n++) {
        const CmdRec *r = nvn_rec_at(at);
        if (!r || r->op >= CMD_COUNT) return;
        switch (r->op) {
        case CMD_END: return;
        case CMD_JUMP: at = (uint32_t)r->x[0]; continue;
        case CMD_CALL:
            if (depth < 8)
                for (uint64_t i = 0; i < r->x[0]; i++) {
                    uint64_t h;
                    memcpy(&h, r->extra + i * 8, 8);
                    walk((uint32_t)h, depth + 1);
                }
            break;
        default:
            if (g_tape_rec) tape_add(r);
            exec_rec(r);
            // a held image (frame interpolation) due now goes out between draws: a list can take several ms, and
            // checking only between lists left ~1 image in 4 at 120 Hz up to 10 ms late
            if ((r->op == CMD_DRAW_ARRAYS || r->op == CMD_DRAW_ELEMENTS) && pace_due()) {
                __typeof__(st) keep = st;
                pace_poll();
                st = keep;
            }
        }
        at += 8;
    }
}

// ================================================================== start, execute, present
static int start(void) {
    if (g_state) return g_state > 0;
    g_state = -1;
    V = gfx_vk();
    if (V) marks_start();
    if (!V) return 0;
    if (!vkshader_init()) return 0;
    texpack_init();
    maxwell_gmem_base = 0;                                     // global memory: the frame ring (see stage_set)
    maxwell_gmem_size = RING_SIZE;
    if (V->props.limits.timestampComputeAndGraphics) {
        VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                    .queryCount = FRAMES * 2};
        if (vkCreateQueryPool(V->dev, &qi, NULL, &g_tsq) != VK_SUCCESS) g_tsq = VK_NULL_HANDLE;
    }
    for (int i = 0; i < FRAMES; i++) {
        Frame *f = &fr[i];
        VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = V->qfam};
        VKC(vkCreateCommandPool(V->dev, &pci, NULL, &f->pool));
        VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = f->pool,
                                           .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VKC(vkAllocateCommandBuffers(V->dev, &cai, &f->cmd));
        VKC(vkAllocateCommandBuffers(V->dev, &cai, &f->init));
        VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        VKC(vkCreateFence(V->dev, &fci, NULL, &f->fence));
        VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VKC(vkCreateSemaphore(V->dev, &sci, NULL, &f->acquired));
        VkDescriptorPoolSize ps[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 160000}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 160000},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16000}};
        VkDescriptorPoolCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 40000,
                                          .poolSizeCount = 3, .pPoolSizes = ps};
        VKC(vkCreateDescriptorPool(V->dev, &dci, NULL, &f->dpool));
        make_buffer(&f->ring, RING_SIZE, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    {   // the cassette (frame interpolation): a secondary command buffer, its own descriptor pool and ring
        VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = V->qfam};
        VKC(vkCreateCommandPool(V->dev, &pci, NULL, &g_cas.pool));
        VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cas.pool,
                                           .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY, .commandBufferCount = 1};
        VKC(vkAllocateCommandBuffers(V->dev, &cai, &g_cas.cmd));
        VkDescriptorPoolSize ps[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 160000}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 160000},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16000}};
        VkDescriptorPoolCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 40000,
                                          .poolSizeCount = 3, .pPoolSizes = ps};
        VKC(vkCreateDescriptorPool(V->dev, &dci, NULL, &g_cas.dpool));
        make_buffer(&g_cas.ring, RING_SIZE, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    for (int i = 0; i < GEO_N; i++) make_buffer(&g_geo[i], GEO_SIZE, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    g_geo_ok = 1;
    VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (int i = 0; i < 8; i++) VKC(vkCreateSemaphore(V->dev, &sci, NULL, &g_rendered[i]));
    make_buffer(&g_zero, 1 << 16, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    memset(g_zero.ptr, 0, 1 << 16);
    make_buffer(&g_rscale, 66 * 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    for (int i = 0; i < 66 * 4; i++) ((float *)g_rscale.ptr)[i] = i < 65 * 4 ? 1.0f : 0.0f;
    VkDescriptorSetLayoutCreateInfo eci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    VKC(vkCreateDescriptorSetLayout(V->dev, &eci, NULL, &g_empty_dsl));
    VkSamplerCreateInfo smi = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                               .maxLod = VK_LOD_CLAMP_NONE};
    VKC(vkCreateSampler(V->dev, &smi, NULL, &g_default_sampler));
    state_defaults();
    g_state = 1;
    // dummy textures (unbound slots read black)
    g_dummy2d = make_image(0x25, VK_FORMAT_R8G8B8A8_UNORM, 4, 1, 1, 1, 1, 1, 1);
    g_dummycube = make_image(0x25, VK_FORMAT_R8G8B8A8_UNORM, 9, 1, 1, 1, 6, 1, 1);
    g_dummy3d = make_image(0x25, VK_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, 1, 1, 1, 1);
    VkClearColorValue black = {{0, 0, 0, 1}};
    VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
    TexBk *d[3] = {g_dummy2d, g_dummycube, g_dummy3d};
    for (int i = 0; i < 3; i++) if (d[i]) { vkCmdClearColorImage(cmd(), d[i]->img, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all); d[i]->uploaded = d[i]->gpu = 1; }
    barrier_all();
    LOG("[vk] renderer up: %s\n", V->props.deviceName);
    return 1;
}

static double g_walk_ms;   // time spent recording this frame's lists
static double g_present_ms, g_acquire_ms;   // time inside render_present, and in it waiting for a swapchain image

static double now_ms(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static __typeof__(st) st_frame_begin;   // the bound state at the frame's first list (frame interpolation's replays)

void render_execute(uint32_t handle) {
    if (!start()) return;
    double t0 = now_ms();
    if (interp_list_submitted(handle)) st_frame_begin = st, g_tape_n = 0, g_ntape_lists = 0, g_tape_ok = 1, g_ngsnap = 0, g_gsnap_n = 0;
    g_tape_rec = g_interp_log && !g_interp_replaying;
    if (g_tape_rec) tape_list();
    walk(handle, 0);
    g_tape_rec = 0;
    g_walk_ms += now_ms() - t0;
}

// ================================================================== frame interpolation (interp.c)
// The recorded work so far to the GPU in a submission of its own (no present), so its GPU time is the game's.
static void submit(int kind) {
    Frame *f = &fr[cur];
    if (!f->open) return;
    pass_end();
    if (g_tsq) vkCmdWriteTimestamp(f->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_tsq, (uint32_t)cur * 2 + 1), f->timed = 1;
    VKC(vkEndCommandBuffer(f->cmd));
    f->open = 0;
    f->kind = kind;
    f->subno = ++g_submits;
    VkCommandBuffer cbs[2];
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pCommandBuffers = cbs};
    si.commandBufferCount = frame_cbs(f, cbs);
    VKC(vkQueueSubmit(V->queue, 1, &si, f->fence));
    cur = (cur + 1) % FRAMES;
}
// (render thread, exec.c) the work recorded so far to the GPU now: a held image is due in a moment, and its present
// would otherwise carry it all (the next frame's lists recorded meanwhile: the GPU did them first, and the game's own
// image at 90 a second on 180 Hz reached the screen ~5 ms later than its in-betweens, a refresh late 1 in 7)
void render_flush(void) {
    if (fr[cur].open) submit(3);
}
static void copy_color(TexBk *from, TexBk *to) {
    VkImageCopy c = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
                     {from->w, from->h, 1}};
    vkCmdCopyImage(cmd(), from->img, VK_IMAGE_LAYOUT_GENERAL, to->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    barrier_all();
}
void pace_poll(void);   // exec.c
int pace_due(void);
// a held image due now goes out (pace_poll presents with the frame's own command buffer: a cassette being recorded
// is left for it, its pass ended, and taken up again after)
static void replay_poll(void) {
    __typeof__(st) keep = st;
    int rec = g_cas_rec;
    if (rec) pass_end(), g_cas_rec = 0, g_dyn_ok = 0, dedupe_reset();
    pace_poll();
    if (rec) pass_end(), g_cas_rec = 1, g_dyn_ok = 0, dedupe_reset();
    st = keep;
}
// The frame's lists again, from the state at its first list, with the logged (blended) uniforms; the game's state after.
extern SRWLOCK g_pool_lock;   // objects.c: held shared by a replay (the game's texture registrations wait for it)
static void replay(void) {
    const uint64_t *h;
    uint32_t n = interp_handles(&h);
    pass_end();
    __typeof__(st) st_end = st;
    st = st_frame_begin;
    interp_replay_begin();
    AcquireSRWLockShared(&g_pool_lock);
    if (render_tape_ok()) n = g_ntape_lists;   // (the tape: the same commands, in the same order)
    for (uint32_t i = 0; i < n; i++) {
        if (!render_tape_ok()) walk((uint32_t)h[i], 0);
        else
            for (size_t o = g_tape_lists[i], e = i + 1 < g_ntape_lists ? g_tape_lists[i + 1] : g_tape_n; o < e;) {
                const CmdRec *r = (const CmdRec *)(g_tape + o);
                o += r->size;
                exec_rec(r);
                if ((r->op == CMD_DRAW_ARRAYS || r->op == CMD_DRAW_ELEMENTS) && pace_due()) replay_poll();   // (as walk does)
            }
        if (pace_due()) replay_poll();                         // (an earlier image's time came: out between lists)
    }
    pass_end();
    ReleaseSRWLockShared(&g_pool_lock);
    interp_replay_end();
    st = st_end;
}
// Frame interpolation's images wait in a ring of held copies until their time (exec.c shows them between queue
// items, so the render thread draws the next frame's lists meanwhile). 20: a frame's own image and up to 5 in-betweens,
// with up to 13 waiting (exec.c shows the oldest at once rather than reuse one waiting).
#define HOLDS 20
static TexBk *g_hold[HOLDS], *g_shown;   // g_shown: the held image render_present shows (render_show)
static uint64_t g_hold_content[HOLDS], g_shown_content;
static int g_hold_next;
static TexBk *window_bk(NvnTexture *tex) {
    TexBk *b = tex ? tex_bk(tex) : NULL;
    return b && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && b->samples == 1 && !b->is3d ? b : NULL;
}
// tex's image now, into a held copy for render_show later (-1: none); its GPU work goes as the game's frame
int render_hold(NvnTexture *tex) {
    if (!start()) return -1;
    TexBk *b = window_bk(tex);
    if (!b) return -1;
    int i = g_hold_next;
    TexBk *h = g_hold[i];
    if (!h || h->w != b->w || h->h != b->h || h->fmt != b->fmt) {
        // shortcut: an outgrown held image is leaked (the window texture's size changes only with the render size)
        h = g_hold[i] = make_image(tex->format, b->fmt, 1, b->w, b->h, 1, 1, 1, 1);
        if (!h) return -1;
    }
    g_hold_next = (i + 1) % HOLDS;
    g_hold_content[i] = g_serial << 3;
    pass_end();
    copy_color(b, h);
    submit(0);
    return i;
}
// a held image to the window (render_present's path: scaled, the F1 menu and F7 overlay on top)
void render_show(int slot) {
    if (slot < 0 || slot >= HOLDS || !g_hold[slot]) return;
    g_shown = g_hold[slot];
    g_shown_content = g_hold_content[slot];
    g_frame_kind = 2;
    render_present(NULL);
    g_shown = NULL;
}
static int cassette_on(void) {
    static int on = -1;
    // off unless KOPPILE_INTERP_CASSETTE=1: a play hangs the GPU ~1 in 8 windowed title runs (ERRORS.md); 0 in 24 off
    if (on < 0) { const char *e = getenv("KOPPILE_INTERP_CASSETTE"); on = e && atoi(e); }
    return on && g_cas.cmd && render_tape_ok();
}
// the replay for the frame's first in-between, recorded into the cassette (0: it failed; nothing of it is used)
static int cassette_record(void) {
    // its last play done (its ring and sets free). Not submitted yet (in the open frame's commands): resetting it would
    // leave that play pointing at re-recorded commands, so this frame's in-betweens replay the plain way instead. (Not
    // the windowed device lost: that hangs inside a play too, but this never fired in those runs; see ERRORS.md.)
    if (!submission_done(g_cas.subno)) {
        static long n;
        if (!(n++ & 63)) LOG("[vk] the cassette's last play isn't submitted yet: this frame replays without it (%ld times)\n", n);
        return 0;
    }
    VKC(vkResetCommandBuffer(g_cas.cmd, 0));
    VKC(vkResetDescriptorPool(V->dev, g_cas.dpool, 0));
    g_cas.ring.used = 0, g_npatch = 0, g_cas_bad = 0;
    VkCommandBufferInheritanceInfo ih = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT, .pInheritanceInfo = &ih};
    pass_end();
    VKC(vkBeginCommandBuffer(g_cas.cmd, &bi));
    g_cas_rec = 1, g_dyn_ok = 0, g_cas_graves = g_grave_adds;
    dedupe_reset();
    replay();                                                  // (ends its last pass inside the cassette)
    VKC(vkEndCommandBuffer(g_cas.cmd));
    g_cas_rec = 0, g_dyn_ok = 0;
    dedupe_reset();
    // shortcut: a texture first uploaded inside a failed record counts as uploaded but its copy is dropped (seen
    // never: needs the cassette's ring or pool full); mark such uploads undone if a failed record ever shows
    return !g_cas_bad;
}
// the cassette into the frame's command buffer; patch: the blended copies for this in-between (interp_prepare's) first
static void cassette_play(int patch) {
    if (patch) interp_replay_begin();                          // (its render-thread time is an in-between's, for the budget)
    pass_end();
    VkCommandBuffer cb = cmd();
    if (patch && g_npatch) {
        uint64_t total = 0;
        for (uint32_t i = 0; i < g_npatch; i++) total += g_patch[i].size;
        uint8_t *p;
        VkDeviceSize base = ring_alloc(total, 16, (void **)&p);
        static VkBufferCopy *rg;
        static uint32_t rg_cap;
        if (g_npatch > rg_cap) { rg_cap = g_npatch * 2; rg = realloc(rg, rg_cap * sizeof *rg); }
        if (base == UINT64_MAX || !rg) {
            static int told;
            if (!told++) LOG("[vk] the cassette's patches didn't fit the frame's ring: an in-between shows the first one's blend\n");
        } else {
            uint32_t n = 0;
            for (uint32_t i = 0; i < g_npatch; i++) {
                const void *src = interp_tape_cb(g_patch[i].cb);
                if (!src) continue;                            // (not blended at this t: the recorded copy stands)
                memcpy(p, src, g_patch[i].size);
                rg[n++] = (VkBufferCopy){base, g_patch[i].off, g_patch[i].size};
                base += g_patch[i].size, p += g_patch[i].size;
            }
            barrier_all();                                     // (the last play's reads of the cassette's ring first)
            if (n) vkCmdCopyBuffer(cb, fr[cur].ring.buf, g_cas.ring.buf, n, rg);
            barrier_all();
        }
    }
    mark(cb, "cassette play", g_frame_no);
    vkCmdExecuteCommands(cb, 1, &g_cas.cmd);
    mark(cb, "cassette played", g_frame_no);
    g_dyn_ok = 0;
    g_cas.subno = g_submits + 1;                               // (render_interp submits this command buffer next)
    if (patch) interp_replay_end();
}
// n in-betweens of the frame just drawn into tex (shots: each one's t), each into a held copy (slots[m]); own: the
// frame's own image, held before (render_hold), put back into tex after. The replays draw into the game's own targets,
// as LAS's do. Returns how many were made.
double g_first_rep_ms;   // the first in-between's render-thread time (it records the cassette: ~4 ms against ~0.5 for a play)
int render_interp(NvnTexture *tex, int own, const InterpShot *shots, int n, int *slots) {
    if (!start() || n < 1 || own < 0) return 0;
    TexBk *b = window_bk(tex);
    if (!b) return 0;
    int made = 0;
    if (interp_replay_lock()) {
        g_cas_ok = 0;
        for (int m = 0; m < n; m++) {
            if (!interp_prepare(shots[m].t)) break;
            double t0 = m == 0 ? now_ms() : 0;
            if (m == 0 && cassette_on()) {
                g_cas_ok = cassette_record();
                if (g_cas_ok) cassette_play(0);
                else replay();
            } else if (g_cas_ok && g_cas_graves == g_grave_adds) cassette_play(1);
            else replay();
            if (m == 0) g_first_rep_ms = now_ms() - t0;
            int i = g_hold_next;
            TexBk *h = g_hold[i];
            if (!h || h->w != b->w || h->h != b->h || h->fmt != b->fmt)
                h = g_hold[i] = make_image(tex->format, b->fmt, 1, b->w, b->h, 1, 1, 1, 1);
            if (!h) break;
            g_hold_next = (i + 1) % HOLDS;
            // (nothing blended, e.g. the title's movie: the same picture as the frame's own, not a true frame)
            g_hold_content[i] = g_serial << 3 | (interp_frame_blends() ? (uint64_t)(m + 1) : 0);
            copy_color(b, h);
            submit(1);                                         // (its GPU time: an in-between's, for the budget)
            slots[made++] = i;
            pace_pend(i, shots[m].at);
        }
        interp_replay_unlock();
    }
    copy_color(g_hold[own], b);
    return made;
}
// Time the render thread spent waiting (GPU fences, swapchain images) since it started: not its own work (interp.c)
double render_wait_ms(void) { return g_wait_total_ms; }
void renderer_interp_geo_stats(uint64_t *binds, uint64_t *differed, uint64_t *missed) { *binds = *differed = *missed = 0; }

// A present that took long: where the time went (the game, or recording, and what was new)
static void slow_frame_log(void) {
    static double last;
    static uint64_t d0, s0, p0, u0;
    double t = now_ms();
    if (last && t - last > 250.0)
        LOG("[vk] slow present %llu: %.0f ms since the last (%.0f ms recording), %llu draws, %llu new shaders, "
            "%llu new pipelines, %llu uploads\n", (unsigned long long)g_frame_no, t - last, g_walk_ms,
            (unsigned long long)(g_draws - d0), (unsigned long long)(g_nshaders - s0), (unsigned long long)(g_npipes - p0),
            (unsigned long long)(g_uploads - u0));
    if (g_prof > 0 && last && t - last > 250.0)
        LOG("[vk]   draw parts (ms): program %.0f, uploads %.0f, pass %.0f, indices %.0f, vertices %.0f, pipeline %.0f, "
            "descriptors %.0f, commands %.0f\n", g_prof_ms[0], g_prof_ms[1], g_prof_ms[2], g_prof_ms[3], g_prof_ms[4],
            g_prof_ms[5], g_prof_ms[6], g_prof_ms[7]);
    static double prof100[10];
    for (int i = 0; i < 10; i++) prof100[i] += g_prof_ms[i];
    memset(g_prof_ms, 0, sizeof g_prof_ms);
    static double t100, rec100, gpu100, pre100, acq100;        // every 100 presents: the rate, and where the time went
    static uint64_t d100;
    rec100 += g_walk_ms;
    gpu100 += g_fence_ms;
    pre100 += g_present_ms;
    acq100 += g_acquire_ms;
    g_present_ms = g_acquire_ms = 0;
    if (g_frame_no % 100 == 0) {
        if (t100)
            LOG("[vk] presents %llu: %.1f a second, %.1f ms recording and %.1f ms waiting for the GPU a present, %.1f ms "
                "presenting (%.1f acquiring), %llu draws a present\n", (unsigned long long)g_frame_no, 100000.0 / (t - t100),
                rec100 / 100, gpu100 / 100, pre100 / 100, acq100 / 100,
                (unsigned long long)((g_draws - d100) / 100));
        if (g_prof > 0)
            LOG("[vk]   draw parts a present (ms): program %.2f, uploads %.2f, pass %.2f, indices %.2f, vertices %.2f, "
                "pipeline %.2f, descriptors %.2f (set allocation %.2f, writes %.2f), commands %.2f; copied a present: %.1f MB (vertices %.1f, indices %.1f)\n",
                prof100[0] / 100, prof100[1] / 100, prof100[2] / 100, prof100[3] / 100, prof100[4] / 100, prof100[5] / 100,
                prof100[6] / 100, prof100[8] / 100, prof100[9] / 100, prof100[7] / 100, g_copy_bytes / 100e6, g_vtx_bytes / 100e6, g_idx_bytes / 100e6);
        g_copy_bytes = g_vtx_bytes = g_idx_bytes = 0;
        memset(prof100, 0, sizeof prof100);
        t100 = t; rec100 = gpu100 = pre100 = acq100 = 0; d100 = g_draws;
    }
    g_fence_ms = 0;
    last = t;
    d0 = g_draws; s0 = g_nshaders; p0 = g_npipes; u0 = g_uploads;
    g_walk_ms = 0;
}

// a window-texture dump read back into `r` (KOPPILE_VK_DUMP): written as build/tmp/frame_<no>.ppm
static void dump_write(const Ring *r, uint64_t no, uint32_t w, uint32_t h, int bgr) {
    char path[64];
    snprintf(path, sizeof path, "build/tmp/frame_%llu.ppm", (unsigned long long)no);
    FILE *o = fopen(path, "wb");
    uint64_t np = (uint64_t)w * h;
    uint8_t *px = malloc(np * 4);                             // (one read of the mapped memory: per-pixel reads took 2.7 s)
    const char *ss = getenv("KOPPILE_VK_DUMP_STEP");         // every n-th pixel each way: small dumps for long runs
    uint32_t step = ss && atoi(ss) > 1 ? (uint32_t)atoi(ss) : 1, ow = w / step, oh = h / step;
    if (o && px) {
        memcpy(px, r->ptr, np * 4);
        uint64_t k = 0;
        for (uint32_t y = 0; y < oh; y++)
            for (uint32_t x = 0; x < ow; x++, k++) {
                uint64_t i = (uint64_t)y * step * w + (uint64_t)x * step;
                uint8_t cr = px[i * 4 + (bgr ? 2 : 0)], cg = px[i * 4 + 1], cb = px[i * 4 + (bgr ? 0 : 2)];
                px[k * 3] = cr; px[k * 3 + 1] = cg; px[k * 3 + 2] = cb;
            }
        fprintf(o, "P6 %u %u 255\n", ow, oh);
        fwrite(px, 3, (size_t)ow * oh, o);
        LOG("[vk] saved %s (%ux%u)\n", path, w, h);
    }
    if (o) fclose(o);
    free(px);
}

// Koppile.ini aspect (16:9: the game's shape with black bars; stretch: fills the window), brightness (0..100, 50 =
// as the game made it; the old build's keys) and [Graphics] aa (off / fxaa), read again when the F1 menu changes one
int ini_get(const char *key, char *out, size_t n);
static volatile LONG g_disp_dirty = 1;
static int g_stretch, g_uw, g_bright = 50, g_fxaa, g_up;   // g_up: [Graphics] upscale, 0 bilinear, 1 bicubic, 2 FSR 1
void render_display_changed(void) { g_disp_dirty = 1; }
// Ultrawide: the window's width / height when it is on and the window is wider than 16:9 (gameopts.c widens the game's
// perspective projections to it), else 0. shortcut: the image keeps the game's 16:9 size and is stretched, so it is
// that much softer across; upgrade with non-uniform render scale (TexBk.sc / pass.sc as x / y) if it shows.
float render_wide_aspect(void) {
    float a = g_win_h ? (float)g_win_w / g_win_h : 0;
    return g_uw && a > 16.f / 9 + .01f ? a : 0;
}
static void display_settings(void) {
    if (!InterlockedExchange(&g_disp_dirty, 0)) return;
    char v[32];
    g_stretch = ini_get("aspect", v, sizeof v) && !_stricmp(v, "stretch");
    g_uw = ini_get("aspect", v, sizeof v) && !_stricmp(v, "ultrawide");
    g_bright = ini_get("brightness", v, sizeof v) ? atoi(v) : 50;
    g_bright = g_bright < 0 ? 0 : g_bright > 100 ? 100 : g_bright;
    int was = g_fxaa;
    g_fxaa = ini_get("aa", v, sizeof v) && !_stricmp(v, "fxaa");
    if (!ini_get("render_scale", v, sizeof v)) v[0] = 0;
    float rs = v[0] ? (float)atof(v) : 1;
    g_rs_window = !_stricmp(v, "window");
    g_rs = rs < 1 ? 1 : rs > 4 ? 4 : rs;
    int bh = ini_get("big_heads", v, sizeof v) && atoi(v);
    if (g_bighead && !bh) bh_restore();
    g_bighead = bh;
    g_shadow_sc = ini_get("shadows", v, sizeof v) && (atoi(v) >= 2 || !_stricmp(v, "high")) ? 2 : 1;   // ("high": older inis)
    if (was != g_fxaa) LOG("[vk] anti-aliasing: %s\n", g_fxaa ? "FXAA" : "off");
    int up_was = g_up;
    int off_was = g_up_off;
    g_up_off = !ini_get("upscale", v, sizeof v) || !_stricmp(v, "off");
    g_up = g_up_off ? 0 : !_stricmp(v, "bicubic") ? 1 : !_stricmp(v, "fsr1") ? 2 : 0;
    if (up_was != g_up || off_was != g_up_off)
        LOG("[vk] upscaling: %s\n", g_up_off ? "off (drawn at the window's size or larger)" : g_up == 2 ? "FSR 1" : g_up ? "bicubic" : "bilinear");
}

// Upscaling (g_up, [Graphics] upscale) when the game's image is smaller than where it goes: 1 bicubic (Catmull-Rom,
// 16 texels, kept within the nearest 4 so edges don't ring), 2 FSR 1 (AMD FidelityFX Super Resolution 1, MIT: EASU, the
// edge-adaptive upscale, into an image the output's size, then RCAS, its sharpening, in the pass below; written here
// from AMD's published algorithm, see THIRD_PARTY.md). FXAA with FSR 1 smooths the upscaled image.
static const char *k_post_vs = "#version 450\nlayout(location=0) out vec2 uv;\n"
                               "void main(){ uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); }\n";
static const char *k_easu_fs =
    "#version 450\nlayout(location=0) in vec2 uv; layout(location=0) out vec4 o;\n"
    "layout(set=0, binding=0) uniform sampler2D img; layout(push_constant) uniform P { float e, aa; vec2 px; float mode, sharp; vec2 osz; } p;\n"
    "ivec2 isz; vec3 F(ivec2 q){ return texelFetch(img, clamp(q, ivec2(0), isz - 1), 0).rgb; }\n"
    "float Lu(vec3 c){ return c.b * 0.5 + (c.r * 0.5 + c.g); }\n"
    "void setF(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE){\n"
    "  float dc = lD - lC, cb = lC - lB, lenX = max(abs(dc), abs(cb)); lenX = lenX > 0.0 ? 1.0 / lenX : 0.0;\n"
    "  float dirX = lD - lB; dir.x += dirX * w; lenX = clamp(abs(dirX) * lenX, 0.0, 1.0); lenX *= lenX; len += lenX * w;\n"
    "  float ec = lE - lC, ca = lC - lA, lenY = max(abs(ec), abs(ca)); lenY = lenY > 0.0 ? 1.0 / lenY : 0.0;\n"
    "  float dirY = lE - lA; dir.y += dirY * w; lenY = clamp(abs(dirY) * lenY, 0.0, 1.0); lenY *= lenY; len += lenY * w;\n"
    "}\n"
    "void tap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 c){\n"
    "  vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len2;\n"
    "  float d2 = min(v.x * v.x + v.y * v.y, clp), wB = 2.0 / 5.0 * d2 - 1.0, wA = lob * d2 - 1.0;\n"
    "  wB *= wB; wA *= wA; wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0); float w = wB * wA; aC += c * w; aW += w;\n"
    "}\n"
    "void main(){\n"
    "  isz = textureSize(img, 0); vec2 pp = gl_FragCoord.xy * (vec2(isz) / p.osz) - 0.5, fp = floor(pp); pp -= fp; ivec2 q = ivec2(fp);\n"
    "  vec3 b = F(q + ivec2(0,-1)), c = F(q + ivec2(1,-1)), e = F(q + ivec2(-1,0)), f = F(q), g = F(q + ivec2(1,0)), h = F(q + ivec2(2,0));\n"
    "  vec3 i = F(q + ivec2(-1,1)), j = F(q + ivec2(0,1)), k = F(q + ivec2(1,1)), l = F(q + ivec2(2,1)), n = F(q + ivec2(0,2)), oo = F(q + ivec2(1,2));\n"
    "  float bL = Lu(b), cL = Lu(c), eL = Lu(e), fL = Lu(f), gL = Lu(g), hL = Lu(h), iL = Lu(i), jL = Lu(j), kL = Lu(k), lL = Lu(l), nL = Lu(n), oL = Lu(oo);\n"
    "  vec2 dir = vec2(0); float len = 0.0;\n"
    "  setF(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);\n"
    "  setF(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);\n"
    "  setF(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);\n"
    "  setF(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);\n"
    "  float dirR = dot(dir, dir); bool zro = dirR < 1.0 / 32768.0; dirR = zro ? 1.0 : inversesqrt(dirR); dir.x = zro ? 1.0 : dir.x; dir *= dirR;\n"
    "  len = len * 0.5; len *= len;\n"
    "  float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y)); vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);\n"
    "  float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len, clp = 1.0 / lob;\n"
    "  vec3 mn = min(min(f, g), min(j, k)), mx = max(max(f, g), max(j, k)), aC = vec3(0); float aW = 0.0;\n"
    "  tap(aC, aW, vec2( 0,-1) - pp, dir, len2, lob, clp, b); tap(aC, aW, vec2( 1,-1) - pp, dir, len2, lob, clp, c);\n"
    "  tap(aC, aW, vec2(-1, 1) - pp, dir, len2, lob, clp, i); tap(aC, aW, vec2( 0, 1) - pp, dir, len2, lob, clp, j);\n"
    "  tap(aC, aW, vec2( 0, 0) - pp, dir, len2, lob, clp, f); tap(aC, aW, vec2(-1, 0) - pp, dir, len2, lob, clp, e);\n"
    "  tap(aC, aW, vec2( 1, 1) - pp, dir, len2, lob, clp, k); tap(aC, aW, vec2( 2, 1) - pp, dir, len2, lob, clp, l);\n"
    "  tap(aC, aW, vec2( 2, 0) - pp, dir, len2, lob, clp, h); tap(aC, aW, vec2( 1, 0) - pp, dir, len2, lob, clp, g);\n"
    "  tap(aC, aW, vec2( 1, 2) - pp, dir, len2, lob, clp, oo); tap(aC, aW, vec2( 0, 2) - pp, dir, len2, lob, clp, n);\n"
    "  o = vec4(min(mx, max(mn, aC / aW)), 1.0);\n"
    "}\n";
// Brightness other than 50, FXAA, or upscaling: the game's image drawn into the window by a small pass instead of the
// blit, through the old build's curve (hdr_out.frag: c^(2^(-0.8 b)), b = -1 darker .. 1 brighter; black and white stay
// where they are). FXAA: edges found by luma contrast in the game's image, blended across them (Lottes' FXAA idea, a
// short edge search; written here). It sees the finished image, so the game's HUD is smoothed too (as every FXAA
// injector). 0 = it couldn't be made (no shader compiler): the plain blit, as before.
static const char *k_post_fs =
    "#version 450\nlayout(location=0) in vec2 uv; layout(location=0) out vec4 o;\n"
    "layout(set=0, binding=0) uniform sampler2D img; layout(push_constant) uniform P { float e, aa; vec2 px; float mode, sharp; vec2 osz; } p;\n"
    "float L(vec3 c){ return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "vec3 T(vec2 d){ return textureLod(img, uv + d * p.px, 0.0).rgb; }\n"
    "ivec2 isz; vec3 F(ivec2 q){ return texelFetch(img, clamp(q, ivec2(0), isz - 1), 0).rgb; }\n"
    "vec4 cr(float t){ float t2 = t * t, t3 = t2 * t;\n"
    "  return vec4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1.0, -1.5 * t3 + 2.0 * t2 + 0.5 * t, 0.5 * t3 - 0.5 * t2); }\n"
    "vec3 bicubic(){\n"
    "  vec2 pp = uv * vec2(isz) - 0.5, fr = fract(pp); ivec2 q = ivec2(floor(pp)); vec4 wx = cr(fr.x), wy = cr(fr.y); vec3 s = vec3(0);\n"
    "  for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) s += F(q + ivec2(x - 1, y - 1)) * (wx[x] * wy[y]);\n"
    "  vec3 a = F(q), b = F(q + ivec2(1,0)), c = F(q + ivec2(0,1)), d = F(q + ivec2(1,1));\n"
    "  return clamp(s, min(min(a, b), min(c, d)), max(max(a, b), max(c, d)));\n"
    "}\n"
    "vec3 rcas(){\n"   // FSR 1 RCAS: a 5-texel sharpen held back where it would clip (never rings)
    "  ivec2 q = ivec2(uv * vec2(isz)); vec3 b = F(q + ivec2(0,-1)), d = F(q + ivec2(-1,0)), e = F(q), f = F(q + ivec2(1,0)), h = F(q + ivec2(0,1));\n"
    "  vec3 mn = min(min(b, d), min(f, h)), mx = max(max(b, d), max(f, h));\n"
    "  vec3 hitMin = mn / max(4.0 * mx, vec3(1e-5)), hitMax = (1.0 - mx) / min(4.0 * mn - 4.0, vec3(-1e-5)), lo = max(-hitMin, hitMax);\n"
    "  float lobe = max(-(0.25 - 1.0 / 16.0), min(max(lo.r, max(lo.g, lo.b)), 0.0)) * p.sharp;\n"
    "  return (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);\n"
    "}\n"
    "vec3 B(){ return p.mode > 1.5 ? rcas() : p.mode > 0.5 ? bicubic() : texture(img, uv).rgb; }\n"
    "vec3 fxaa(){\n"
    "  vec3 cm = T(vec2(0)); float m = L(cm), n = L(T(vec2(0,-1))), s = L(T(vec2(0,1))), w = L(T(vec2(-1,0))), e = L(T(vec2(1,0)));\n"
    "  float lo = min(m, min(min(n, s), min(w, e))), hi = max(m, max(max(n, s), max(w, e))), r = hi - lo;\n"
    "  if (r < max(0.0312, hi * 0.125)) return B();\n"
    "  float nw = L(T(vec2(-1,-1))), ne = L(T(vec2(1,-1))), sw = L(T(vec2(-1,1))), se = L(T(vec2(1,1)));\n"
    "  float sub = clamp(abs((2.0*(n+s+w+e) + nw+ne+sw+se) / 12.0 - m) / r, 0.0, 1.0); sub = sub * sub * (3.0 - 2.0 * sub);\n"
    "  bool hor = abs(n + s - 2.0*m) * 2.0 + abs(ne + se - 2.0*e) + abs(nw + sw - 2.0*w) >=\n"
    "             abs(w + e - 2.0*m) * 2.0 + abs(ne + nw - 2.0*n) + abs(se + sw - 2.0*s);\n"
    "  float a = hor ? n : w, b = hor ? s : e; bool neg = abs(a - m) >= abs(b - m);\n"
    "  float side = neg ? a : b, grad = abs(side - m), le = (m + side) * 0.5;\n"
    "  vec2 stp = hor ? vec2(0, neg ? -1 : 1) : vec2(neg ? -1 : 1, 0), along = hor ? vec2(1, 0) : vec2(0, 1);\n"
    "  vec2 c0 = stp * 0.5; float d1 = 0.0, d2 = 0.0, e1 = 0.0, e2 = 0.0; bool f1 = false, f2 = false;\n"
    "  for (int i = 1; i <= 8; i++) {\n"
    "    float q = i < 6 ? float(i) : float(i) * 1.5 - 3.0;\n"
    "    if (!f1) { e1 = L(T(c0 - along * q)) - le; f1 = abs(e1) >= grad * 0.25; d1 = q; }\n"
    "    if (!f2) { e2 = L(T(c0 + along * q)) - le; f2 = abs(e2) >= grad * 0.25; d2 = q; }\n"
    "    if (f1 && f2) break;\n"
    "  }\n"
    "  float dn = min(d1, d2), en = d1 < d2 ? e1 : e2;\n"
    "  float off = ((m - le < 0.0) != (en < 0.0)) ? 0.5 - dn / (d1 + d2) : 0.0;\n"
    "  return T(stp * max(off, sub * sub * 0.75));\n"
    "}\n"
    "void main(){ isz = textureSize(img, 0); vec3 c = p.aa > 0.5 ? fxaa() : B(); o = vec4(pow(max(c, vec3(0.0)), vec3(p.e)), 1.0); }\n";
#define POST_EASU_FMT VK_FORMAT_R8G8B8A8_UNORM
static VkPipelineLayout g_post_lay;
static VkDescriptorSetLayout g_post_dsl;
static VkDescriptorSet g_post_sets[2][FRAMES];   // [0] the pass into the window, [1] EASU's
static VkSampler g_post_smp;
static int g_post_failed;
// the post pipeline for fragment shader fs drawing into fmt (VK_NULL_HANDLE: failed, said once)
static VkPipeline post_pipe(const char *fs, const char *name, VkFormat fmt) {
    if (!g_post_lay) {
        VkDescriptorSetLayoutBinding bd = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &bd};
        VKC(vkCreateDescriptorSetLayout(V->dev, &dci, NULL, &g_post_dsl));
        VkPushConstantRange pc = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
        VkPipelineLayoutCreateInfo lci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_post_dsl,
                                          .pushConstantRangeCount = 1, .pPushConstantRanges = &pc};
        VKC(vkCreatePipelineLayout(V->dev, &lci, NULL, &g_post_lay));
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * FRAMES};
        VkDescriptorPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2 * FRAMES, .poolSizeCount = 1, .pPoolSizes = &ps};
        VkDescriptorPool pool;
        VKC(vkCreateDescriptorPool(V->dev, &pci, NULL, &pool));
        VkDescriptorSetLayout ls[2 * FRAMES];
        for (int i = 0; i < 2 * FRAMES; i++) ls[i] = g_post_dsl;
        VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = 2 * FRAMES, .pSetLayouts = ls};
        VKC(vkAllocateDescriptorSets(V->dev, &ai, &g_post_sets[0][0]));
        VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                                  .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                  .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0.25f};
        VKC(vkCreateSampler(V->dev, &si, NULL, &g_post_smp));
    }
    size_t nv = 0, nf = 0;
    uint32_t *sv = vkshader_compile(k_post_vs, 0, "post.vert", &nv), *sf = vkshader_compile(fs, 1, name, &nf);
    if (!sv || !sf) { free(sv), free(sf); LOG("[vk] %s: no shader compiler, the plain image\n", name); return VK_NULL_HANDLE; }
    VkShaderModule mv, mf;
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = nv * 4, .pCode = sv};
    VKC(vkCreateShaderModule(V->dev, &mi, NULL, &mv));
    mi.codeSize = nf * 4, mi.pCode = sf;
    VKC(vkCreateShaderModule(V->dev, &mi, NULL, &mf));
    free(sv), free(sf);
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mv, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mf, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 0xF};
    VkPipelineColorBlendStateCreateInfo cbs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo rci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rci, .stageCount = 2, .pStages = st,
                                       .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &cbs, .pDynamicState = &ds, .layout = g_post_lay};
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(V->dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
    vkDestroyShaderModule(V->dev, mv, NULL), vkDestroyShaderModule(V->dev, mf, NULL);
    if (r != VK_SUCCESS) { LOG("[vk] %s: vkCreateGraphicsPipelines %d\n", name, (int)r); return VK_NULL_HANDLE; }
    return pipe;
}
// one full-viewport draw of pipe reading view (set k of this frame) into the target view (target image in
// TRANSFER_DST before and after, as the present leaves it; from_undefined: its old contents aren't needed)
static void post_draw(VkCommandBuffer cb, VkPipeline pipe, int k, VkImageView src, VkImage dst_img, VkImageView dst, uint32_t dw,
                      uint32_t dh, int32_t ox, int32_t oy, int32_t ow, int32_t oh, const float pc[8], int from_undefined) {
    VkDescriptorImageInfo ii = {g_post_smp, src, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_post_sets[k][cur], .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(V->dev, 1, &w, 0, NULL);
    image_barrier(dst_img, VK_IMAGE_ASPECT_COLOR_BIT, from_undefined ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dst,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = from_undefined ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {dw, dh}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_post_lay, 0, 1, &g_post_sets[k][cur], 0, NULL);
    VkViewport vw = {(float)ox, (float)oy, (float)ow, (float)oh, 0, 1};
    VkRect2D sc = {{ox, oy}, {(uint32_t)ow, (uint32_t)oh}};
    vkCmdSetViewport(cb, 0, 1, &vw);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdPushConstants(cb, g_post_lay, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    image_barrier(dst_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  from_undefined ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
}
// EASU's output image, the size of the area it fills (a new one when that changes; the old one buried as fit_scale's)
static TexBk *g_easu;
static VkImageView g_easu_view;
static int easu_target(uint32_t w, uint32_t h) {
    if (g_easu && g_easu->w == w && g_easu->h == h) return 1;
    if (g_easu) {
        TexView *tv = calloc(1, sizeof *tv);
        tv->v = g_easu_view;
        if (g_ngrave < (int)(sizeof g_grave / sizeof g_grave[0])) g_grave[g_ngrave++] = (Grave){g_easu->img, g_easu->mem, tv, g_opens};
        else vkDeviceWaitIdle(V->dev), vkDestroyImageView(V->dev, g_easu_view, NULL), vkDestroyImage(V->dev, g_easu->img, NULL),
             vkFreeMemory(V->dev, g_easu->mem, NULL), free(tv);
        free(g_easu), g_easu = NULL, g_easu_view = VK_NULL_HANDLE;
    }
    g_easu = make_image(0x25 /* RGBA8 */, POST_EASU_FMT, 1, w, h, 1, 1, 1, 1);
    if (!g_easu) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_easu->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = POST_EASU_FMT, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VKC(vkCreateImageView(V->dev, &vi, NULL, &g_easu_view));
    LOG("[vk] FSR 1: EASU into %ux%u\n", w, h);
    return 1;
}
static int bright_pass(VkCommandBuffer cb, const TexBk *b, const GfxTarget *tg, int32_t ox, int32_t oy, int32_t ow, int32_t oh, int up) {
    static VkPipeline pipe, easu;
    static VkFormat made_for;
    static int easu_failed;
    static struct { VkImage img; VkFormat f; VkImageView v; } views[16];
    if (g_post_failed) return 0;
    if (!pipe || made_for != tg->format) {
        pipe = post_pipe(k_post_fs, "post.frag", tg->format);   // (an old one for another format is leaked: format changes are rare)
        if (!pipe) { g_post_failed = 1; return 0; }
        made_for = tg->format;
    }
    if (up == 2 && !easu && !easu_failed && !(easu = post_pipe(k_easu_fs, "easu.frag", POST_EASU_FMT))) easu_failed = 1;
    if (up == 2 && (easu_failed || !easu_target((uint32_t)ow, (uint32_t)oh))) up = 1;   // (no EASU: bicubic instead)
    VkImageView view = VK_NULL_HANDLE;                         // (the game's few window images: views kept, never freed)
    for (int i = 0; i < 16 && !view; i++) if (views[i].img == b->img && views[i].f == b->fmt) view = views[i].v;
    if (!view) {
        static int next;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = b->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                    .format = b->fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VKC(vkCreateImageView(V->dev, &vi, NULL, &view));
        views[next].img = b->img, views[next].f = b->fmt, views[next].v = view, next = (next + 1) % 16;
    }
    // e, aa, px (the read image's texel), mode (0 plain, 1 bicubic, 2 RCAS), sharpness (RCAS: 2^-0.2 stops, AMD's default
    // 0.2), output size (EASU)
    float pc[8] = {exp2f(-0.8f * (g_bright - 50) / 50.0f), (float)g_fxaa, 1.0f / b->w, 1.0f / b->h, (float)up, exp2f(-0.2f), (float)ow, (float)oh};
    if (up == 2) {
        post_draw(cb, easu, 1, view, g_easu->img, g_easu_view, (uint32_t)ow, (uint32_t)oh, 0, 0, ow, oh, pc, 1);
        view = g_easu_view, pc[2] = 1.0f / ow, pc[3] = 1.0f / oh;
    }
    post_draw(cb, pipe, 0, view, tg->image, tg->view, tg->width, tg->height, ox, oy, ow, oh, pc, 0);
    return 1;
}

// ---- screenshots (F3, gfx.c): the window's image as shown, the F7 overlay in it when [Performance overlay]
// overlay_in_shots=1 (never the F1 menu: taken before it then), to captures/screenshot_<date>_<time>.png on a thread.
// KOPPILE_SHOT=n[,m...]: also at those presents (tests).
static volatile LONG g_shot_req;
static Ring g_shot;
void render_screenshot(void) { InterlockedExchange(&g_shot_req, 1); }
typedef struct { uint8_t *px; uint32_t w, h; int bgr, ui; } Shot;
static DWORD WINAPI shot_write(void *p) {
    Shot *s = p;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char path[96];
    CreateDirectoryA("captures", NULL);
    snprintf(path, sizeof path, "captures/screenshot_%04d%02d%02d_%02d%02d%02d.png", t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond);
    for (int i = 2; GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES && i < 100; i++)   // (two in one second)
        snprintf(path, sizeof path, "captures/screenshot_%04d%02d%02d_%02d%02d%02d_%d.png", t.wYear, t.wMonth, t.wDay,
                 t.wHour, t.wMinute, t.wSecond, i);
    int ok = gfx_save_png(path, s->px, (int)s->w, (int)s->h, (int)s->w * 4, s->bgr);
    LOG("[shot] %s %s (%ux%u, %s)\n", ok ? "saved" : "could not save", path, s->w, s->h, s->ui ? "with the overlay" : "the game only");
    free(s->px);
    free(s);
    return 0;
}
// (render_present, the swapchain image in `layout`) its copy into g_shot, the layout kept
static void shot_copy(VkCommandBuffer cb, const GfxTarget *tg, VkImageLayout layout) {
    VkDeviceSize need = (VkDeviceSize)tg->width * tg->height * 4;
    if (g_shot.size < need) {
        if (g_shot.buf) vkDestroyBuffer(V->dev, g_shot.buf, NULL), vkFreeMemory(V->dev, g_shot.mem, NULL);
        make_buffer(&g_shot, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    image_barrier(tg->image, VK_IMAGE_ASPECT_COLOR_BIT, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {tg->width, tg->height, 1}};
    vkCmdCopyImageToBuffer(cb, tg->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_shot.buf, 1, &c);
    image_barrier(tg->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
}

// KOPPILE_TRUEFRAMES=1 (tests): each image's picture, a 480x270 copy of the game's image (no menu / overlay), hashed
// when its frame slot comes round and handed to gfx.c's true-frame count: the proof that "distinct" images differ.
#define HASH_W 480
#define HASH_H 270
static int g_hashing = -1;
static VkImage g_hash_img;
static Ring g_hash_buf[FRAMES];
static uint64_t g_hash_id[FRAMES];
static void hash_copy(VkCommandBuffer cb, const TexBk *b) {
    if (!g_hash_img) {
        VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {HASH_W, HASH_H, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        VKC(vkCreateImage(V->dev, &ii, NULL, &g_hash_img));
        VkMemoryRequirements rq;
        vkGetImageMemoryRequirements(V->dev, g_hash_img, &rq);
        VKC(vkBindImageMemory(V->dev, g_hash_img, alloc_mem(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0), 0));
        for (int i = 0; i < FRAMES; i++) make_buffer(&g_hash_buf[i], HASH_W * HASH_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    image_barrier(g_hash_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)b->w, (int32_t)b->h, 1}},
                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {HASH_W, HASH_H, 1}}};
    vkCmdBlitImage(cb, b->img, VK_IMAGE_LAYOUT_GENERAL, g_hash_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    image_barrier(g_hash_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {HASH_W, HASH_H, 1}};
    vkCmdCopyImageToBuffer(cb, g_hash_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_hash_buf[cur].buf, 1, &c);
}
static void hash_done(void) {   // (this slot's fence waited: its copy is in memory)
    if (!g_hash_id[cur]) return;
    const uint32_t *p = (const uint32_t *)g_hash_buf[cur].ptr;
    uint32_t h = 2166136261u;                                  // FNV-1a over the words
    for (int i = 0; i < HASH_W * HASH_H; i++) h = (h ^ p[i]) * 16777619u;
    gfx_note_hash(g_hash_id[cur], h);
    g_hash_id[cur] = 0;
}

void render_present(NvnTexture *tex) {
    if (!start()) return;
    static int log_last = -1;                                  // KOPPILE_VK_LOG_LAST=1: each present's last fragment shader
    if (log_last < 0) log_last = getenv("KOPPILE_VK_LOG_LAST") != NULL;
    if (log_last && !g_shown) LOG("[last] present %llu: fs %s\n", (unsigned long long)g_frame_no + 1, g_last_fs ? g_last_fs : "-");
    double tp0 = now_ms();
    pass_end();
    Frame *f = &fr[cur];
    VkCommandBuffer cb = cmd();
    TexBk *b = g_shown ? g_shown : tex_bk(tex);
    GfxTarget tg;
    double ta0 = now_ms();
    int idx = gfx_acquire(f->acquired, &tg), shot = 0, shot_ui = 0;
    if (idx >= 0 && tg.height) g_win_h = tg.height, g_win_w = tg.width;
    GfxTarget shot_tg = {0};
    g_acquire_ms += now_ms() - ta0;
    g_wait_total_ms += now_ms() - ta0;
    if (idx >= 0) {
        mark(cb, "present", g_frame_no);
        if (g_mk_fn && g_frame_no == 3000)   // (once a run: the breadcrumbs work, the GPU a few marks behind)
            LOG("[vk] breadcrumbs at frame 3000: recorded %u, the GPU reached %u, finished %u\n", g_mk_seq,
                ((volatile uint32_t *)g_mk.ptr)[0], ((volatile uint32_t *)g_mk.ptr)[1]);
        image_barrier(tg.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue black = {{0, 0, 0, 1}};
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, tg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &rng);
        if (b && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT) {
            // the game's image, scaled to fit the window (letterboxed), or stretched over it
            display_settings();
            double s = fmin((double)tg.width / b->w, (double)tg.height / b->h);
            int st = g_stretch || render_wide_aspect() > 0;   // (Ultrawide: the game's projections are already that wide)
            int32_t ow = st ? (int32_t)tg.width : (int32_t)(b->w * s), oh = st ? (int32_t)tg.height : (int32_t)(b->h * s);
            int32_t ox = ((int32_t)tg.width - ow) / 2, oy = ((int32_t)tg.height - oh) / 2;
            image_barrier(tg.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)b->w, (int32_t)b->h, 1}},
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{ox, oy, 0}, {ox + ow, oy + oh, 1}}};
            int up = ow > (int32_t)b->w || oh > (int32_t)b->h ? g_up : 0;   // (upscaling only when the image is made larger)
            if ((g_bright == 50 && !g_fxaa && !up) || b->samples != 1 || !tg.view || !bright_pass(cb, b, &tg, ox, oy, ow, oh, up))
                vkCmdBlitImage(cb, b->img, VK_IMAGE_LAYOUT_GENERAL, tg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        }
        ui_frame_times(g_walk_ms, g_gpu_ms);
        for (const char *p = getenv("KOPPILE_SHOT"); p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
            if (strtoull(p, NULL, 10) == g_frame_no + 1) g_shot_req = 1;
        if (g_shot_req) {
            char v[8] = "0", m[8] = "0";
            ini_get("overlay_in_shots", v, sizeof v), ini_get("show_fps", m, sizeof m);
            shot_ui = atoi(v) && atoi(m) && !ui_open() ? 1 : 0;
            shot = 1, g_shot_req = 0;
            shot_tg = tg;
        }
        if (shot && !shot_ui) shot_copy(cb, &tg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageLayout ul = ui_draw(cb, &tg);                      // F1 menu, F7 overlay
        if (shot && shot_ui) shot_copy(cb, &tg, ul);
        image_barrier(tg.image, VK_IMAGE_ASPECT_COLOR_BIT, ul, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    // KOPPILE_VK_DUMP=n[,m-k...]: the window texture of presents n and m..k as build/tmp/frame_<n>.ppm (local only: game
    // output). Read back when this frame slot comes round again (its fence already waited), so dumping doesn't
    // serialise the CPU and GPU: a sync bug that a wait each present hides still shows in the dumps.
    static Ring dump[FRAMES];
    static struct { uint64_t no; uint32_t w, h; int bgr; } pend[FRAMES];
    if (pend[cur].no) dump_write(&dump[cur], pend[cur].no, pend[cur].w, pend[cur].h, pend[cur].bgr), pend[cur].no = 0;
    hash_done();
    if (g_hashing < 0) g_hashing = getenv("KOPPILE_TRUEFRAMES") != NULL;
    int hashed = g_hashing && idx >= 0 && b && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && b->samples == 1 && !b->is3d;
    if (hashed) hash_copy(cb, b);
    int dumping = 0;
    const char *dl = getenv("KOPPILE_VK_DUMP");
    if (dl && b && b->aspect == VK_IMAGE_ASPECT_COLOR_BIT && b->samples == 1 && b->w <= 4096 && b->h <= 4096) {
        for (const char *p = dl; *p; ) {                      // n, or a range n-m
            char *e;
            unsigned long long n0 = strtoull(p, &e, 10), n1 = *e == '-' ? strtoull(e + 1, NULL, 10) : n0;
            if (g_frame_no + 1 >= n0 && g_frame_no + 1 <= n1) dumping = 1;
            p = strchr(p, ',');
            if (!p) break;
            p++;
        }
    }
    if (dumping) {
        if (!dump[cur].buf) make_buffer(&dump[cur], 4096ull * 4096 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {b->w, b->h, 1}};
        vkCmdCopyImageToBuffer(cb, b->img, VK_IMAGE_LAYOUT_GENERAL, dump[cur].buf, 1, &c);
        pend[cur].no = g_frame_no + 1; pend[cur].w = b->w; pend[cur].h = b->h;
        pend[cur].bgr = b->fmt == VK_FORMAT_B8G8R8A8_UNORM || b->fmt == VK_FORMAT_B8G8R8A8_SRGB;
    }
    if (g_tsq) vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_tsq, (uint32_t)cur * 2 + 1), f->timed = 1;
    mark(cb, "frame end", g_frame_no);
    VKC(vkEndCommandBuffer(cb));
    f->open = 0;
    f->kind = g_frame_kind;
    g_frame_kind = 0;
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkCommandBuffer cbs[2];
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pCommandBuffers = cbs};
    si.commandBufferCount = frame_cbs(f, cbs);
    if (idx >= 0) {
        si.waitSemaphoreCount = 1; si.pWaitSemaphores = &f->acquired; si.pWaitDstStageMask = &ws;
        si.signalSemaphoreCount = 1; si.pSignalSemaphores = &g_rendered[idx & 7];
    }
    f->subno = ++g_submits;
    VkResult r = vkQueueSubmit(V->queue, 1, &si, f->fence);
    if (r == VK_ERROR_DEVICE_LOST) device_lost_log();
    if (r != VK_SUCCESS) FATAL("[vk] vkQueueSubmit: %d (frame %llu, %llu draws so far)\n", (int)r, (unsigned long long)g_frame_no, (unsigned long long)g_draws);
    if (idx >= 0) {
        static uint64_t menu;   // (the game paused under the F1 menu: the menu's picture is new each time)
        uint64_t id = gfx_queue_present(idx, g_rendered[idx & 7], g_shown ? g_shown_content : ui_open() ? 1ull << 63 | ++menu : g_serial << 3);
        if (hashed) g_hash_id[cur] = id;
    }
    if (shot) {   // (one wait for this frame: a screenshot is rare)
        VKC(vkWaitForFences(V->dev, 1, &f->fence, VK_TRUE, UINT64_MAX));
        Shot *s = malloc(sizeof *s);
        size_t n = (size_t)shot_tg.width * shot_tg.height * 4;
        if (s && (s->px = malloc(n))) {
            memcpy(s->px, g_shot.ptr, n);
            s->w = shot_tg.width, s->h = shot_tg.height, s->ui = shot_ui;
            s->bgr = shot_tg.format == VK_FORMAT_B8G8R8A8_UNORM || shot_tg.format == VK_FORMAT_B8G8R8A8_SRGB;
            CloseHandle(CreateThread(NULL, 0, shot_write, s, 0, NULL));
        } else free(s);
    }
    if (g_rt_on) {
        VKC(vkWaitForFences(V->dev, 1, &f->fence, VK_TRUE, UINT64_MAX));
        rt_write((unsigned long long)g_frame_no + 1);
        g_rt_on = 0;
    }
    cur = (cur + 1) % FRAMES;
    g_frame_no++;
    g_present_ms += now_ms() - tp0;
    slow_frame_log();
    g_trace = 0;                                               // KOPPILE_VK_TRACE=n[,m...]
    for (const char *p = getenv("KOPPILE_VK_TRACE"); p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
        if (strtoull(p, NULL, 10) == g_frame_no + 1) g_trace = 1;
    if (g_trace) LOG("[trace] ---- present %llu\n", (unsigned long long)g_frame_no + 1);
    g_rt_on = 0;                                               // KOPPILE_VK_DUMP_RT=n[,m...]
    for (const char *p = getenv("KOPPILE_VK_DUMP_RT"); p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
        if (strtoull(p, NULL, 10) == g_frame_no + 1) g_rt_on = 1;
    g_rt_draws0 = g_draws;
    if (g_frame_no <= 3 || g_frame_no % 600 == 0)
        LOG("[vk] frame %llu: %llu draws so far (%llu skipped: program %llu, pass %llu, memory %llu, pipeline %llu, topology %llu), "
            "%llu shaders (%llu failed), %llu pipelines, %llu passes, %llu uploads (%llu MB)\n",
            (unsigned long long)g_frame_no, (unsigned long long)g_draws, (unsigned long long)g_draws_skipped,
            (unsigned long long)g_skip_why[SKIP_PROG], (unsigned long long)g_skip_why[SKIP_PASS], (unsigned long long)g_skip_why[SKIP_MEM],
            (unsigned long long)g_skip_why[SKIP_PIPE], (unsigned long long)g_skip_why[SKIP_TOPO], (unsigned long long)g_nshaders,
            (unsigned long long)g_shader_fail, (unsigned long long)g_npipes, (unsigned long long)g_passes,
            (unsigned long long)g_uploads, (unsigned long long)(g_upload_bytes >> 20));
}
