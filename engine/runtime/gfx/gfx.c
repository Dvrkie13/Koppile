// Copyright (c) 2026 Koppile contributors (MIT).
// The engine's window and Vulkan device. The window lives on its own thread (SDL wants its events read on the thread
// that made the window). The device, queue and swapchain are used by the renderer (runtime/nvn/vk.c) on the game's
// thread that presents: it acquires a swapchain image here, draws the game's frame into it and presents it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include "../kernel.h"
#include "vkapi.h"
#include "gfx.h"
#include "../ui/menu.h"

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
    VkImageView sc_view[SC_MAX];   // for the menu (it draws with dynamic rendering)
    volatile LONG resized;
    int ok;
} g;
static volatile LONG64 g_shown;

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) FATAL("[gfx] %s failed: %d\n", #x, (int)r_); } while (0)

const GfxVk *gfx_vk(void) { return g.ok ? &g.vk : NULL; }

int ini_get(const char *key, char *out, size_t n);
static int ini_int(const char *k, int def) { char v[32]; return ini_get(k, v, sizeof v) ? atoi(v) : def; }
// Koppile.ini vsync (default 1): 1 = FIFO (images wait for the display's refresh, no tearing); 0 = mailbox (the newest
// image at the next refresh, the game never waits for it), else immediate (may tear), else FIFO all the same
int gfx_save_png(const char *path, const void *px, int w, int h, int pitch, int bgr) {
    SDL_Surface *s = SDL_CreateSurfaceFrom(w, h, bgr ? SDL_PIXELFORMAT_XRGB8888 : SDL_PIXELFORMAT_XBGR8888, (void *)px, pitch);
    int ok = s && SDL_SavePNG(s, path);
    SDL_DestroySurface(s);
    return ok;
}

// (texture dumps and packs: RGBA8 bytes in memory order, alpha kept)
int gfx_save_png_rgba(const char *path, const void *px, int w, int h) {
    SDL_Surface *s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, (void *)px, w * 4);
    int ok = s && SDL_SavePNG(s, path);
    SDL_DestroySurface(s);
    return ok;
}
void *gfx_load_png_rgba(const char *path, uint32_t *w, uint32_t *h) {
    SDL_Surface *s = SDL_LoadPNG(path), *c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32) : NULL;
    SDL_DestroySurface(s);
    if (!c) return NULL;
    uint8_t *px = c->w > 0 && c->h > 0 && c->w <= 16384 && c->h <= 16384 ? malloc((size_t)c->w * c->h * 4) : NULL;
    if (px) {
        for (int y = 0; y < c->h; y++) memcpy(px + (size_t)y * c->w * 4, (uint8_t *)c->pixels + (size_t)y * c->pitch, (size_t)c->w * 4);
        *w = (uint32_t)c->w, *h = (uint32_t)c->h;
    }
    SDL_DestroySurface(c);
    return px;
}

static VkPresentModeKHR present_mode(void) {
    if (ini_int("vsync", 1)) return VK_PRESENT_MODE_FIFO_KHR;
    VkPresentModeKHR ms[16], best = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t n = 16;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(g.vk.phys, g.surf, &n, ms) < 0) n = 0;
    for (uint32_t i = 0; i < n; i++)
        if (ms[i] == VK_PRESENT_MODE_MAILBOX_KHR || (ms[i] == VK_PRESENT_MODE_IMMEDIATE_KHR && best == VK_PRESENT_MODE_FIFO_KHR)) best = ms[i];
    return best;
}
void gfx_vsync_changed(void) { g.resized = 1; }   // any thread: a new swapchain at the next image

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
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT),   // (F3 screenshots read it)
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = present_mode(),
        .clipped = VK_TRUE, .oldSwapchain = old,
    };
    VKC(vkCreateSwapchainKHR(g.vk.dev, &ci, NULL, &g.sc));
    for (uint32_t i = 0; i < g.sc_n; i++) vkDestroyImageView(g.vk.dev, g.sc_view[i], NULL);
    if (old) vkDestroySwapchainKHR(g.vk.dev, old, NULL);
    g.sc_fmt = f.format;
    g.sc_ext = caps.currentExtent;
    g.sc_n = SC_MAX;
    VKC(vkGetSwapchainImagesKHR(g.vk.dev, g.sc, &g.sc_n, g.sc_img));
    for (uint32_t i = 0; i < g.sc_n; i++) {
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g.sc_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f.format,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VKC(vkCreateImageView(g.vk.dev, &vi, NULL, &g.sc_view[i]));
    }
    LOG("[gfx] swapchain %ux%u, %u images, format %d, %s\n", g.sc_ext.width, g.sc_ext.height, g.sc_n, (int)g.sc_fmt,
        ci.presentMode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : ci.presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox (no vsync)" : "immediate (no vsync)");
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
    out->view = g.sc_view[idx];
    out->count = g.sc_n;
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

// The display's refresh rate (frame interpolation: how many in-betweens a game frame gets), looked up every 2 s
double gfx_refresh_hz(void) {
    static double hz = 60;
    static ULONGLONG at;
    ULONGLONG t = GetTickCount64();
    if (g.win && (!at || t - at > 2000)) {
        at = t;
        SDL_DisplayID d = SDL_GetDisplayForWindow(g.win);
        const SDL_DisplayMode *m = d ? SDL_GetCurrentDisplayMode(d) : NULL;
        if (m && m->refresh_rate > 1) {
            if (m->refresh_rate != hz) LOG("[gfx] display refresh %.2f Hz\n", m->refresh_rate);
            hz = m->refresh_rate;
        }
    }
    return hz;
}

static volatile LONG g_ready;     // 1 = window and device up, -1 = failed

// Gamepads and focus for runtime/input.c: pads are opened and closed on this thread (SDL's events), read on the game's.
#define MAXPADS 8
static SDL_Gamepad *g_pads[MAXPADS];          // in the order they were plugged in
static SRWLOCK g_pad_lock = SRWLOCK_INIT;
static volatile LONG g_focus, g_wheel_up, g_wheel_down;

static void pad_added(SDL_JoystickID id) {
    SDL_Gamepad *p = SDL_OpenGamepad(id);
    if (!p) return;
    AcquireSRWLockExclusive(&g_pad_lock);
    int k = 0;
    while (k < MAXPADS && g_pads[k]) k++;
    if (k < MAXPADS) g_pads[k] = p;
    ReleaseSRWLockExclusive(&g_pad_lock);
    if (k < MAXPADS) LOG("[input] gamepad %d connected: %s\n", k + 1, SDL_GetGamepadName(p));
    else SDL_CloseGamepad(p);
}
static void pad_removed(SDL_JoystickID id) {
    AcquireSRWLockExclusive(&g_pad_lock);
    for (int k = 0; k < MAXPADS; k++)
        if (g_pads[k] && SDL_GetGamepadID(g_pads[k]) == id) {
            SDL_CloseGamepad(g_pads[k]);
            memmove(&g_pads[k], &g_pads[k + 1], (size_t)(MAXPADS - 1 - k) * sizeof g_pads[0]);   // later pads move up
            g_pads[MAXPADS - 1] = NULL;
            LOG("[input] gamepad %d disconnected\n", k + 1);
            break;
        }
    ReleaseSRWLockExclusive(&g_pad_lock);
}

// The n-th connected pad (0 = first): buttons by position in hid's bit order (0 East, 1 South, 2 North, 3 West,
// 4 LStick, 5 RStick, 6 LB, 7 RB, 8 LT, 9 RT, 10 Start, 11 Back, 12 Left, 13 Up, 14 Right, 15 Down), axes as SDL
// gives them (lx, ly, rx, ry; y grows down). Returns 0 if there is no such pad.
int gfx_pad(int n, uint64_t *buttons, int16_t axes[4]) {
    static const SDL_GamepadButton bt[16] = {
        SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST,
        SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_UP,
        SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_DOWN};
    AcquireSRWLockShared(&g_pad_lock);
    SDL_Gamepad *p = n >= 0 && n < MAXPADS ? g_pads[n] : NULL;
    if (p) {
        uint64_t b = 0;
        for (int i = 0; i < 16; i++)
            if (bt[i] != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(p, bt[i])) b |= 1ull << i;
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000) b |= 1ull << 8;
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000) b |= 1ull << 9;
        *buttons = b;
        axes[0] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX);
        axes[1] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
        axes[2] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX);
        axes[3] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY);
    }
    ReleaseSRWLockShared(&g_pad_lock);
    return p != NULL;
}
int gfx_focused(void) { return g_focus && !ui_open(); }   // the game gets no keys or mouse while the menu is open
// Koppile.ini pause_unfocused (default 1, the old build's key): the game waits while its window isn't the active one
// (once it has been: a window started behind another runs). KOPPILE_NO_FOCUS_PAUSE=1 turns it off (test runs).
static volatile LONG g_had_focus;
int gfx_pause_unfocused(void) {
    static int off = -1;
    if (off < 0) off = getenv("KOPPILE_NO_FOCUS_PAUSE") && *getenv("KOPPILE_NO_FOCUS_PAUSE") == '1';
    return g_had_focus && !g_focus && !off && ini_int("pause_unfocused", 1);
}
// mouse aim: the window holds the mouse (relative mode: hidden, raw movement) while focused; movement since last call
static volatile LONG g_grab, g_mouse_dx, g_mouse_dy;
void gfx_mouse_grab(int on) { g_grab = on; }
void gfx_mouse(long *dx, long *dy) { *dx = InterlockedExchange(&g_mouse_dx, 0); *dy = InterlockedExchange(&g_mouse_dy, 0); }
// mouse wheel notches since the last call
void gfx_wheel(int *up, int *down) { *up = InterlockedExchange(&g_wheel_up, 0); *down = InterlockedExchange(&g_wheel_down, 0); }

// Rumble on the n-th connected pad (0 = first): motor strengths 0..65535 for ms milliseconds.
void gfx_rumble(int n, uint16_t lo, uint16_t hi, uint32_t ms) {
    AcquireSRWLockShared(&g_pad_lock);
    static int said[MAXPADS];
    if (n >= 0 && n < MAXPADS && g_pads[n]) {
        bool ok = SDL_RumbleGamepad(g_pads[n], lo, hi, ms);
        if (!said[n] && (lo || hi || !ok)) {
            said[n] = 1;
            LOG("[input] rumble to gamepad %d (%s): %u %u: %s\n", n + 1, SDL_GetGamepadName(g_pads[n]), lo, hi, ok ? "ok" : SDL_GetError());
        }
    }
    ReleaseSRWLockShared(&g_pad_lock);
}

// ---- window mode, size and monitor: Koppile.ini's fullscreen, window_width / window_height, window_native and
// monitor (the old build's keys and meanings). F11 or Alt+Enter switches fullscreen for this run without saving it.
static Uint32 g_ev_display;              // SDL event: the display keys changed
static volatile LONG g_fs;
static char g_monopts[256];              // "Monitor 1 (primary)|Monitor 2" for the menu
int gfx_fullscreen(void) { return g_fs; }
const char *gfx_monitors(void) { return g_monopts; }
void gfx_display_changed(int fullscreen) {  // any thread; fullscreen: the new mode, -1 = from Koppile.ini
    SDL_Event e = {.type = g_ev_display};
    e.user.code = fullscreen;
    SDL_PushEvent(&e);
}
// window thread: the window on its monitor (0 = primary, then the others; as the old build numbers them)
static void place_window(int fullscreen) {
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n), prim = SDL_GetPrimaryDisplay();
    if (!ids || !n) { SDL_free(ids); return; }
    for (int i = 1; i < n; i++)
        if (ids[i] == prim) { ids[i] = ids[0]; ids[0] = prim; }
    int len = 0;
    for (int i = 0; i < n && len < (int)sizeof g_monopts - 32; i++)
        len += snprintf(g_monopts + len, sizeof g_monopts - len, "%sMonitor %d%s", i ? "|" : "", i + 1, i ? "" : " (primary)");
    int m = ini_int("monitor", 0);
    SDL_DisplayID d = ids[m >= 0 && m < n ? m : 0];
    SDL_free(ids);
    SDL_Rect r, wk;
    if (!SDL_GetDisplayBounds(d, &r) || !SDL_GetDisplayUsableBounds(d, &wk)) return;
    g_fs = fullscreen >= 0 ? fullscreen : ini_int("fullscreen", 0);
    g_fs = g_fs < 0 || g_fs > 2 ? 1 : g_fs;
    const SDL_DisplayMode *dm = NULL;
    SDL_DisplayMode want;
    if (g_fs == 2) {                                        // exclusive: the display switched to the window size
        int w = ini_int("window_width", 1280), h = ini_int("window_height", 720);
        if (ini_int("window_native", 0) || !SDL_GetClosestFullscreenDisplayMode(d, w, h, 0, false, &want)) dm = SDL_GetDesktopDisplayMode(d);
        else dm = &want;
    }
    if (g_fs) {
        SDL_SetWindowPosition(g.win, r.x, r.y);             // (fullscreen fills the display the window is on)
        SDL_SetWindowFullscreenMode(g.win, dm);              // NULL: borderless, at the desktop's mode
        SDL_SetWindowFullscreen(g.win, true);
    } else {
        SDL_SetWindowFullscreen(g.win, false);
        SDL_SyncWindow(g.win);
        int w = ini_int("window_width", 1280), h = ini_int("window_height", 720);
        if (ini_int("window_native", 0)) w = r.w, h = r.h;
        w = w < 640 ? 640 : w, h = h < 360 ? 360 : h;
        SDL_SetWindowSize(g.win, w, h);
        int x = wk.x + (wk.w - w) / 2, y = wk.y + (wk.h - h) / 2;
        SDL_SetWindowPosition(g.win, x < wk.x ? wk.x : x, y < wk.y ? wk.y : y);
    }
    SDL_SyncWindow(g.win);
    int pw, ph;
    SDL_GetWindowSizeInPixels(g.win, &pw, &ph);
    LOG("[gfx] window: %s on monitor %d, %dx%d pixels\n", g_fs == 2 ? "exclusive fullscreen" : g_fs ? "borderless fullscreen" : "windowed", m, pw, ph);
}

// KOPPILE_TEST_PAD=1 plugs in a virtual gamepad; KOPPILE_TEST_PAD_PRESS="<s>:<SDL button>;..." presses its buttons
// (each held 0.15 s, a tap: ImGui repeats a held d-pad after 0.275 s), so the pad path can be checked without a real controller.
static SDL_Joystick *g_vpad;
static struct { double t; int button; } g_vpress[32];
static int g_nvpress;
static bool SDLCALL vpad_rumble(void *u, Uint16 lo, Uint16 hi) {    // so a run shows what a real pad would get
    static Uint32 last;
    (void)u;
    if (((Uint32)lo << 16 | hi) != last) LOG("[input] test pad rumble %u %u\n", lo, hi);
    last = (Uint32)lo << 16 | hi;
    return true;
}
static void vpad_start(void) {
    const char *e = getenv("KOPPILE_TEST_PAD");
    if (!e || *e != '1') return;
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = "Koppile test pad";
    d.Rumble = vpad_rumble;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    g_vpad = id ? SDL_OpenJoystick(id) : NULL;
    LOG("[input] test pad: %s\n", g_vpad ? "attached" : SDL_GetError());
    for (const char *s = getenv("KOPPILE_TEST_PAD_PRESS"); s && *s && g_nvpress < 32;) {
        char *end;
        g_vpress[g_nvpress].t = strtod(s, &end);
        if (end == s || *end != ':') break;
        g_vpress[g_nvpress++].button = (int)strtol(end + 1, &end, 10);
        s = *end ? end + 1 : end;
    }
}
static void vpad_tick(double t) {
    if (!g_vpad) return;
    bool on[SDL_GAMEPAD_BUTTON_COUNT] = {0};   // (per button: a later press of the same button must not release it)
    for (int i = 0; i < g_nvpress; i++)
        if (g_vpress[i].button >= 0 && g_vpress[i].button < SDL_GAMEPAD_BUTTON_COUNT)
            on[g_vpress[i].button] |= t >= g_vpress[i].t && t < g_vpress[i].t + 0.15;
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++) SDL_SetJoystickVirtualButton(g_vpad, b, on[b]);
}

static DWORD WINAPI gfx_thread(void *arg) {
    (void)arg;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // input.c checks focus itself
    if (!SDL_Init(SDL_INIT_VIDEO)) { LOG("[gfx] SDL_Init: %s\n", SDL_GetError()); g_ready = -1; return 0; }
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) LOG("[input] no gamepads: %s\n", SDL_GetError());
    g.win = SDL_CreateWindow("Koppile (own engine)", 1280, 720, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!g.win) { LOG("[gfx] SDL_CreateWindow: %s\n", SDL_GetError()); g_ready = -1; return 0; }
    if (!vk_init()) { g_ready = -1; return 0; }
    g.ok = 1;
    g_ev_display = SDL_RegisterEvents(1);
    place_window(-1);
    ui_init(g.win);
    g_ready = 1;
    vpad_start();
    uint64_t t0 = SDL_GetTicks();
    for (;;) {
        SDL_Event e;
        vpad_tick((double)(SDL_GetTicks() - t0) / 1000.0);
        static int held;
        if (held != (g_grab && g_focus && !ui_open())) {
            held = g_grab && g_focus && !ui_open();
            SDL_SetWindowRelativeMouseMode(g.win, held);
            g_mouse_dx = g_mouse_dy = 0;
        }
        if (!SDL_WaitEventTimeout(&e, g_vpad ? 10 : 100)) continue;
        do {
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_F3) {   // a screenshot (the old key; also with the menu open: the game without it)
                void render_screenshot(void);
                render_screenshot();
            }
            if (ui_event(&e)) continue;                               // F1, and what the open menu uses
            if (e.type == g_ev_display) place_window(e.user.code);
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))))
                place_window(!g_fs);
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) pad_added(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) pad_removed(e.gdevice.which);
            if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED || e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                g_focus = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
                if (g_focus) g_had_focus = 1;
                LOG("[input] window %s focus\n", g_focus ? "has" : "lost");
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && g_focus) {
                InterlockedExchangeAdd(&g_mouse_dx, (LONG)e.motion.xrel);
                InterlockedExchangeAdd(&g_mouse_dy, (LONG)e.motion.yrel);
            }
            if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y > 0) InterlockedIncrement(&g_wheel_up);
            if (e.type == SDL_EVENT_MOUSE_WHEEL && e.wheel.y < 0) InterlockedIncrement(&g_wheel_down);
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
