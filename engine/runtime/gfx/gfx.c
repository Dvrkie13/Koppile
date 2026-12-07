// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device. The window lives on its own thread (SDL wants its events read on the thread
// that made the window), which also owns the Vulkan device, the swapchain and presenting. The game's present
// (nvnQueuePresentTexture) wakes it; each wake shows one frame.
//
// M3 step 1: the frame is a plain colour that changes with the frame count (nothing is drawn yet), to prove the
// window, device, swapchain and pacing. The NVN renderer hands its images here later.
#include <stdlib.h>
#include <windows.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "../kernel.h"
#include "gfx.h"

#define VKG(n) static PFN_##n n;
#define VKI(n) static PFN_##n n;
#define VKD(n) static PFN_##n n;
#include "vkfn.h"

#define SC_MAX 8
static struct {
    SDL_Window *win;
    VkInstance inst;
    VkSurfaceKHR surf;
    VkPhysicalDevice phys;
    VkDevice dev;
    VkQueue queue;
    uint32_t qfam;
    VkSwapchainKHR sc;
    VkFormat sc_fmt;
    VkExtent2D sc_ext;
    uint32_t sc_n;
    VkImage sc_img[SC_MAX];
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSemaphore acquired, rendered[SC_MAX];
    VkFence done;
    int resized;
} g;
static HANDLE g_wake;
static volatile LONG64 g_requests, g_shown;
static volatile uint32_t g_last_tex;

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) FATAL("[gfx] %s failed: %d\n", #x, (int)r_); } while (0)

static void make_swapchain(void) {
    VkSurfaceCapabilitiesKHR caps;
    VKC(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.phys, g.surf, &caps));
    if (caps.currentExtent.width == 0xFFFFFFFFu) {
        int w, h;
        SDL_GetWindowSizeInPixels(g.win, &w, &h);
        caps.currentExtent.width = (uint32_t)w;
        caps.currentExtent.height = (uint32_t)h;
    }
    if (!caps.currentExtent.width || !caps.currentExtent.height) return;   // minimised: keep the old one
    if (g.sc) { vkDeviceWaitIdle(g.dev); }
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surf, &nf, NULL);
    VkSurfaceFormatKHR fmts[64];
    if (nf > 64) nf = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surf, &nf, fmts);
    VkSurfaceFormatKHR f = fmts[0];
    for (uint32_t i = 0; i < nf; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) f = fmts[i];
    uint32_t n = caps.minImageCount + 1;
    if (caps.maxImageCount && n > caps.maxImageCount) n = caps.maxImageCount;
    if (n > SC_MAX) n = SC_MAX;
    VkSwapchainKHR old = g.sc;
    VkSwapchainCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g.surf, .minImageCount = n,
        .imageFormat = f.format, .imageColorSpace = f.colorSpace, .imageExtent = caps.currentExtent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE, .oldSwapchain = old,
    };
    VKC(vkCreateSwapchainKHR(g.dev, &ci, NULL, &g.sc));
    if (old) vkDestroySwapchainKHR(g.dev, old, NULL);
    g.sc_fmt = f.format;
    g.sc_ext = caps.currentExtent;
    g.sc_n = SC_MAX;
    VKC(vkGetSwapchainImagesKHR(g.dev, g.sc, &g.sc_n, g.sc_img));
    LOG("[gfx] swapchain %ux%u, %u images, format %d\n", g.sc_ext.width, g.sc_ext.height, g.sc_n, (int)g.sc_fmt);
}

static int vk_init(void) {
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!gipa) { LOG("[gfx] no Vulkan loader: %s\n", SDL_GetError()); return 0; }
#define VKG(n) n = (PFN_##n)gipa(NULL, #n);
#include "vkfn.h"
    Uint32 next = 0;
    const char *const *exts = SDL_Vulkan_GetInstanceExtensions(&next);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Koppile",
                             .pEngineName = "Koppile engine", .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                                .enabledExtensionCount = next, .ppEnabledExtensionNames = exts};
    VKC(vkCreateInstance(&ici, NULL, &g.inst));
#define VKI(n) n = (PFN_##n)gipa(g.inst, #n);
#include "vkfn.h"
    if (!SDL_Vulkan_CreateSurface(g.win, g.inst, NULL, &g.surf)) { LOG("[gfx] no surface: %s\n", SDL_GetError()); return 0; }
    // the first discrete GPU with a graphics queue that can present, else the first that can
    uint32_t np = 16;
    VkPhysicalDevice pds[16];
    VKC(vkEnumeratePhysicalDevices(g.inst, &np, pds));
    int best = -1, best_score = -1;
    uint32_t best_q = 0;
    for (uint32_t i = 0; i < np; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pds[i], &p);
        uint32_t nq = 16;
        VkQueueFamilyProperties qs[16];
        vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &nq, qs);
        for (uint32_t q = 0; q < nq; q++) {
            VkBool32 pres = 0;
            vkGetPhysicalDeviceSurfaceSupportKHR(pds[i], q, g.surf, &pres);
            if (!(qs[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !pres) continue;
            int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
            if (score > best_score) { best = (int)i; best_score = score; best_q = q; }
            break;
        }
    }
    if (best < 0) { LOG("[gfx] no GPU can present to the window\n"); return 0; }
    g.phys = pds[best];
    g.qfam = best_q;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g.phys, &props);
    LOG("[gfx] GPU: %s (Vulkan %u.%u.%u)\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
        VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g.qfam,
                                   .queueCount = 1, .pQueuePriorities = &prio};
    const char *dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext};
    VKC(vkCreateDevice(g.phys, &dci, NULL, &g.dev));
#define VKD(n) n = (PFN_##n)vkGetDeviceProcAddr(g.dev, #n);
#include "vkfn.h"
    vkGetDeviceQueue(g.dev, g.qfam, 0, &g.queue);
    VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g.qfam};
    VKC(vkCreateCommandPool(g.dev, &pci, NULL, &g.pool));
    VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g.pool,
                                       .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VKC(vkAllocateCommandBuffers(g.dev, &cai, &g.cmd));
    VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VKC(vkCreateSemaphore(g.dev, &sci, NULL, &g.acquired));
    for (int i = 0; i < SC_MAX; i++) VKC(vkCreateSemaphore(g.dev, &sci, NULL, &g.rendered[i]));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VKC(vkCreateFence(g.dev, &fci, NULL, &g.done));
    make_swapchain();
    return 1;
}

static void barrier(VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                    VkPipelineStageFlags s0, VkPipelineStageFlags s1) {
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src,
                              .dstAccessMask = dst, .oldLayout = from, .newLayout = to,
                              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g.cmd, s0, s1, 0, 0, NULL, 0, NULL, 1, &b);
}

static void show_frame(void) {
    if (g.resized) { g.resized = 0; make_swapchain(); }
    if (!g.sc) return;
    VKC(vkWaitForFences(g.dev, 1, &g.done, VK_TRUE, UINT64_MAX));
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(g.dev, g.sc, UINT64_MAX, g.acquired, VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { make_swapchain(); return; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) FATAL("[gfx] vkAcquireNextImageKHR: %d\n", (int)r);
    VKC(vkResetFences(g.dev, 1, &g.done));
    VKC(vkResetCommandBuffer(g.cmd, 0));
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VKC(vkBeginCommandBuffer(g.cmd, &bi));
    VkImage img = g.sc_img[idx];
    barrier(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    // nothing is drawn yet: a dark green that breathes with the frame count (the window is alive and in step)
    float t = (float)(g_shown % 120) / 120.0f;
    float k = t < 0.5f ? t * 2 : 2 - t * 2;
    VkClearColorValue col = {.float32 = {0.02f, 0.10f + 0.12f * k, 0.05f, 1.0f}};
    VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(g.cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &col, 1, &rng);
    barrier(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    VKC(vkEndCommandBuffer(g.cmd));
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g.acquired,
                       .pWaitDstStageMask = &ws, .commandBufferCount = 1, .pCommandBuffers = &g.cmd,
                       .signalSemaphoreCount = 1, .pSignalSemaphores = &g.rendered[idx]};
    VKC(vkQueueSubmit(g.queue, 1, &si, g.done));
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &g.rendered[idx], .swapchainCount = 1, .pSwapchains = &g.sc,
                           .pImageIndices = &idx};
    r = vkQueuePresentKHR(g.queue, &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) g.resized = 1;
    else if (r != VK_SUCCESS) FATAL("[gfx] vkQueuePresentKHR: %d\n", (int)r);
    LONG64 n = InterlockedIncrement64(&g_shown);
    if (n == 1) LOG("[gfx] first frame shown\n");
    else if (n % 600 == 0) LOG("[gfx] %lld frames shown\n", (long long)n);
}

static volatile LONG g_ready;     // 1 = window and device up, -1 = failed

static DWORD WINAPI gfx_thread(void *arg) {
    (void)arg;
    if (!SDL_Init(SDL_INIT_VIDEO)) { LOG("[gfx] SDL_Init: %s\n", SDL_GetError()); g_ready = -1; return 0; }
    g.win = SDL_CreateWindow("Koppile (own engine)", 1280, 720, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!g.win) { LOG("[gfx] SDL_CreateWindow: %s\n", SDL_GetError()); g_ready = -1; return 0; }
    if (!vk_init()) { g_ready = -1; return 0; }
    g_ready = 1;
    LONG64 done = 0;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                LOG("[gfx] window closed: exiting\n");
                ExitProcess(0);
            }
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) g.resized = 1;
        }
        WaitForSingleObject(g_wake, 8);
        LONG64 want = g_requests;
        if (want != done) {         // presents that came while a frame was being shown collapse into one
            done = want;
            show_frame();
        }
    }
}

int gfx_start(void) {
    const char *h = getenv("KOPPILE_HEADLESS");
    if (h && *h && *h != '0') { LOG("[gfx] headless: no window\n"); return 0; }
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, gfx_thread, NULL, 0, NULL);
    if (!t) return 0;
    CloseHandle(t);
    while (!g_ready) Sleep(1);
    return g_ready > 0;
}

void gfx_present(uint32_t texture) {
    g_last_tex = texture;
    InterlockedIncrement64(&g_requests);
    if (g_wake) SetEvent(g_wake);
}

uint64_t gfx_presented(void) { return (uint64_t)g_shown; }
