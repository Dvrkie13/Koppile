// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device. The window lives on its own thread (SDL wants its events read on the thread
// that made the window). The device, queue and swapchain are used by the renderer (runtime/nvn/vk.c) on the game's
// thread that presents: it acquires a swapchain image here, draws the game's frame into it and presents it.
#include <stdlib.h>
#include <windows.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include "../kernel.h"
#include "vkapi.h"
#include "gfx.h"

#define VKG(n) PFN_##n n;
#define VKI(n) PFN_##n n;
#define VKD(n) PFN_##n n;
#include "vkfn.h"

#define SC_MAX 8
static struct {
    SDL_Window *win;
    GfxVk vk;
    VkSurfaceKHR surf;
    VkSwapchainKHR sc;
    VkFormat sc_fmt;
    VkExtent2D sc_ext;
    uint32_t sc_n;
    VkImage sc_img[SC_MAX];
    volatile LONG resized;
    int ok;
} g;
static volatile LONG64 g_shown;

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) FATAL("[gfx] %s failed: %d\n", #x, (int)r_); } while (0)

const GfxVk *gfx_vk(void) { return g.ok ? &g.vk : NULL; }

static void make_swapchain(void) {
    VkSurfaceCapabilitiesKHR caps;
    VKC(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.vk.phys, g.surf, &caps));
    if (caps.currentExtent.width == 0xFFFFFFFFu) {
        int w, h;
        SDL_GetWindowSizeInPixels(g.win, &w, &h);
        caps.currentExtent.width = (uint32_t)w;
        caps.currentExtent.height = (uint32_t)h;
    }
    if (!caps.currentExtent.width || !caps.currentExtent.height) return;   // minimised: keep the old one
    if (g.sc) vkDeviceWaitIdle(g.vk.dev);
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.vk.phys, g.surf, &nf, NULL);
    VkSurfaceFormatKHR fmts[64];
    if (nf > 64) nf = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.vk.phys, g.surf, &nf, fmts);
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
    VKC(vkCreateSwapchainKHR(g.vk.dev, &ci, NULL, &g.sc));
    if (old) vkDestroySwapchainKHR(g.vk.dev, old, NULL);
    g.sc_fmt = f.format;
    g.sc_ext = caps.currentExtent;
    g.sc_n = SC_MAX;
    VKC(vkGetSwapchainImagesKHR(g.vk.dev, g.sc, &g.sc_n, g.sc_img));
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
                             .pEngineName = "Koppile engine", .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                                .enabledExtensionCount = next, .ppEnabledExtensionNames = exts};
    VKC(vkCreateInstance(&ici, NULL, &g.vk.inst));
#define VKI(n) n = (PFN_##n)gipa(g.vk.inst, #n);
#include "vkfn.h"
    if (!SDL_Vulkan_CreateSurface(g.win, g.vk.inst, NULL, &g.surf)) { LOG("[gfx] no surface: %s\n", SDL_GetError()); return 0; }
    // the first discrete GPU (Vulkan 1.3) with a graphics queue that can present, else the first that can
    uint32_t np = 16;
    VkPhysicalDevice pds[16];
    VKC(vkEnumeratePhysicalDevices(g.vk.inst, &np, pds));
    int best = -1, best_score = -1;
    uint32_t best_q = 0;
    for (uint32_t i = 0; i < np; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pds[i], &p);
        if (p.apiVersion < VK_API_VERSION_1_3) continue;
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
    if (best < 0) { LOG("[gfx] no Vulkan 1.3 GPU can present to the window\n"); return 0; }
    g.vk.phys = pds[best];
    g.vk.qfam = best_q;
    vkGetPhysicalDeviceProperties(g.vk.phys, &g.vk.props);
    vkGetPhysicalDeviceMemoryProperties(g.vk.phys, &g.vk.mem);
    LOG("[gfx] GPU: %s (Vulkan %u.%u.%u)\n", g.vk.props.deviceName, VK_API_VERSION_MAJOR(g.vk.props.apiVersion),
        VK_API_VERSION_MINOR(g.vk.props.apiVersion), VK_API_VERSION_PATCH(g.vk.props.apiVersion));
    // every core feature the GPU has (the translated shaders use 64-bit integers, subgroups, stores, ...)
    VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &f13};
    VkPhysicalDeviceVulkan11Features f11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11};
    vkGetPhysicalDeviceFeatures2(g.vk.phys, &f2);
    if (!f13.dynamicRendering) { LOG("[gfx] the GPU has no dynamic rendering\n"); return 0; }
    f2.features.robustBufferAccess = VK_FALSE;                   // (speed; draws read inside what is bound)
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g.vk.qfam,
                                   .queueCount = 1, .pQueuePriorities = &prio};
    const char *dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f2, .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext};
    VKC(vkCreateDevice(g.vk.phys, &dci, NULL, &g.vk.dev));
#define VKD(n) n = (PFN_##n)vkGetDeviceProcAddr(g.vk.dev, #n);
#include "vkfn.h"
    vkGetDeviceQueue(g.vk.dev, g.vk.qfam, 0, &g.vk.queue);
    make_swapchain();
    return 1;
}

int gfx_acquire(VkSemaphore sem, GfxTarget *out) {
    if (!g.ok) return -1;
    if (InterlockedExchange(&g.resized, 0)) make_swapchain();
    if (!g.sc) return -1;
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(g.vk.dev, g.sc, UINT64_MAX, sem, VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { make_swapchain(); return -1; }
    if (r == VK_SUBOPTIMAL_KHR) g.resized = 1;
    else if (r != VK_SUCCESS) FATAL("[gfx] vkAcquireNextImageKHR: %d\n", (int)r);
    out->image = g.sc_img[idx];
    out->format = g.sc_fmt;
    out->width = g.sc_ext.width;
    out->height = g.sc_ext.height;
    return (int)idx;
}

void gfx_queue_present(int index, VkSemaphore wait) {
    uint32_t idx = (uint32_t)index;
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &wait,
                           .swapchainCount = 1, .pSwapchains = &g.sc, .pImageIndices = &idx};
    VkResult r = vkQueuePresentKHR(g.vk.queue, &pi);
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
    g.ok = 1;
    g_ready = 1;
    for (;;) {
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 100)) continue;
        do {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                LOG("[gfx] window closed: exiting\n");
                ExitProcess(0);
            }
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) g.resized = 1;
        } while (SDL_PollEvent(&e));
    }
}

int gfx_start(void) {
    const char *h = getenv("KOPPILE_HEADLESS");
    if (h && *h && *h != '0') { LOG("[gfx] headless: no window\n"); return 0; }
    HANDLE t = CreateThread(NULL, 0, gfx_thread, NULL, 0, NULL);
    if (!t) return 0;
    CloseHandle(t);
    while (!g_ready) Sleep(1);
    return g_ready > 0;
}

uint64_t gfx_presented(void) { return (uint64_t)g_shown; }
