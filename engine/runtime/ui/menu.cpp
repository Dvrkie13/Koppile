// Copyright (c) 2026 Koppile contributors (MIT).
// The F1 settings menu, drawn with Dear ImGui (Omar Cornut, MIT; engine/third_party/imgui, from LAS Recomp) over the
// game's frame. F1 (or Escape while open) opens and closes it. Settings are Koppile.ini keys, the names the old
// build writes; a change is applied at once (input_setting) and written to the file (ini_set).
// Threads: SDL events arrive on the window thread (ui_event), frames are built and recorded on the renderer's thread
// (ui_draw); one lock keeps ImGui's state to one thread at a time.
// Only settings the engine already uses are listed (the rest of the old menu comes as the features do).
// Gamepads: Start+Back opens and closes it (as in the old build); the d-pad or left stick moves (up to the tabs, then left /
// right to change tab), A changes, B closes.
// They reach ImGui as its keyboard-navigation keys (ImGui's own pad support would open the pads on the renderer's
// thread). The game is paused while it is open (render_wait_menu).
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <SDL3/SDL_vulkan.h>
#include "menu.h"
#include "overlay.h"
#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_vulkan.h"
// shortcut: the old build's font header (Fredoka 600 + Nunito 800, SIL OFL 1.1, made by tools/make_menu_fonts.py),
// used where it is; move it into engine/ when the old tree goes
#include "../../../recompiler/switchrecomp/runtime/menu_fonts_koppile.h"

extern "C" {
int las_imgui_dyn_vertex = 0;   // LAS Recomp's backend patches stay off: upstream ImGui behaviour
void rt_log(const char *fmt, ...);
int ini_get(const char *key, char *out, size_t n);
int ini_set(const char *section, const char *key, const char *value);
void input_setting(const char *key, const char *value);
int gfx_pad(int n, uint64_t *buttons, int16_t axes[4]);
int gfx_fullscreen(void);
const char *gfx_monitors(void);
void gfx_display_changed(int fullscreen);
}

static CRITICAL_SECTION g_cs;
static volatile LONG g_open;
static int g_ctx, g_vk_ok, g_vk_failed;
static ImFont *g_head, *g_big;
ImFont *ui_font_head(void) { return g_head; }
ImFont *ui_font_big(void) { return g_big; }

// ---- rows: a toggle (0/1), a choice between values, or a slider of whole steps stored as step / scale
enum { TOG, SEG, SLD, SEL };   // SEL: a drop-down list
struct Row {
    int type;
    const char *label, *section, *key, *def;
    const char *opts, *vals;   // SEG/SEL: labels and stored values, '|' separated (SEL with no vals: 0, 1, 2...)
    int lo, hi;                // SLD: steps
    double scale;              // SLD: stored = step / scale ("%.2f" unless scale is 1)
    const char *unit;          // SLD: after the number, in ImGui format text ("%%" shows %)
};
static const char DISPLAY[] = "Display";
static const Row DISPLAY_ROWS[] = {
    {SEG, "Window mode", DISPLAY, "fullscreen", "0", "Windowed|Borderless", "0|1"},
    {SEL, "Window size", DISPLAY, "window_size", "1280x720",
     "Native (match monitor)|1280 x 720|1600 x 900|1920 x 1080|2560 x 1440|3840 x 2160",
     "native|1280x720|1600x900|1920x1080|2560x1440|3840x2160"},
    {SEL, "Monitor", DISPLAY, "monitor", "0", NULL, NULL},   // (options from gfx_monitors)
    {SEG, "Performance overlay", "Performance overlay", "show_fps", "0", "Off|Compact|Detailed", "0|1|2"},
    {SEL, "Overlay corner", "Performance overlay", "overlay_corner", "1", "Top left|Top right|Bottom left|Bottom right", NULL},
    {SLD, "Overlay size", "Performance overlay", "overlay_size", "100", 0, 0, 75, 150, 1, "%%"},
    {SLD, "Overlay opacity", "Performance overlay", "overlay_opacity", "90", 0, 0, 40, 100, 1, "%%"},
};
static const Row CONTROL_ROWS[] = {
    {SEG, "Control scheme", "Gamepad", "control_scheme", "keyboard", "Controller|Keyboard + mouse", "controller|keyboard"},
    {SEG, "Player 1 device", "Gamepad", "player1_device", "gamepad", "Keyboard + mouse|Gamepad 1", "keyboard|gamepad"},
    {SEG, "Mouse aim", "Mouse aim", "mouse_aim", "gyro", "Gyro|Right stick|Off", "gyro|stick|off"},
    {SLD, "Mouse aim sensitivity", "Mouse aim", "mouse_aim_sensitivity", "1.00", 0, 0, 1, 20, 10},
    {TOG, "Invert mouse aim Y", "Mouse aim", "mouse_aim_invert_y", "0"},
    {SLD, "Camera sensitivity X", "Gamepad", "camera_sensitivity_x", "10", 0, 0, 1, 20, 1},
    {SLD, "Camera sensitivity Y", "Gamepad", "camera_sensitivity_y", "10", 0, 0, 1, 20, 1},
    {TOG, "Invert camera X", "Gamepad", "camera_invert_x", "0"},
    {TOG, "Invert camera Y", "Gamepad", "camera_invert_y", "0"},
    {SLD, "Left stick dead zone", "Gamepad", "gamepad_deadzone", "0.15", 0, 0, 0, 40, 100, "%%"},
    {SLD, "Right stick dead zone", "Gamepad", "deadzone_right", "0.15", 0, 0, 0, 40, 100, "%%"},
    {TOG, "Vibration", "Gamepad", "vibration", "1"},
    {SLD, "Vibration strength", "Gamepad", "vibration_strength", "70", 0, 0, 0, 100, 1, "%%"},
};

// Display rows: "fullscreen" shows the window's real mode (F11 changes it without saving), "window_size" stands for
// window_native + window_width + window_height ("native" or "WxH")
static void get(const Row &r, char *v, size_t n) {
    if (!strcmp(r.key, "fullscreen")) { snprintf(v, n, "%d", gfx_fullscreen()); return; }
    if (!strcmp(r.key, "window_size")) {
        char w[16] = "1280", h[16] = "720", nat[16] = "0";
        ini_get("window_width", w, sizeof w), ini_get("window_height", h, sizeof h), ini_get("window_native", nat, sizeof nat);
        if (atoi(nat)) snprintf(v, n, "native");
        else snprintf(v, n, "%dx%d", atoi(w), atoi(h));
        return;
    }
    if (!ini_get(r.key, v, n)) snprintf(v, n, "%s", r.def);
}
static void put(const Row &r, const char *v) {
    int w, h;
    if (!strcmp(r.key, "window_size")) {
        int sized = sscanf(v, "%dx%d", &w, &h) == 2;
        ini_set("Picture", "window_native", sized ? "0" : "1");
        char b[16];
        if (sized) {
            snprintf(b, sizeof b, "%d", w), ini_set(r.section, "window_width", b);
            snprintf(b, sizeof b, "%d", h), ini_set(r.section, "window_height", b);
        }
    } else ini_set(r.section, r.key, v);
    if (r.section == DISPLAY) gfx_display_changed(-1);
    else input_setting(r.key, v);
    rt_log("[menu] %s=%s\n", r.key, v);
}

// the '|'-separated field i of s, into out
static void field(const char *s, int i, char *out, size_t n) {
    for (; i > 0 && s; i--) s = strchr(s, '|') ? strchr(s, '|') + 1 : NULL;
    size_t len = s ? strcspn(s, "|") : 0;
    if (len >= n) len = n - 1;
    memcpy(out, s ? s : "", len);
    out[len] = 0;
}

static void row(const Row &r) {
    char v[64], o[64], lab[96];
    get(r, v, sizeof v);
    ImGui::PushID(r.key);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(r.label);
    ImGui::SameLine(ImGui::GetFontSize() * 14);
    if (r.type == TOG) {
        bool on = atoi(v) != 0;
        if (ImGui::Checkbox("##v", &on)) put(r, on ? "1" : "0");
    } else if (r.type == SEG) {
        for (int i = 0;; i++) {
            field(r.opts, i, lab, sizeof lab);
            if (!lab[0]) break;
            field(r.vals, i, o, sizeof o);
            if (i) ImGui::SameLine();
            if (ImGui::RadioButton(lab, !_stricmp(v, o))) put(r, o);
        }
    } else if (r.type == SEL) {
        const char *opts = r.opts ? r.opts : gfx_monitors();
        char shown[64];
        snprintf(shown, sizeof shown, "%s", v);              // (a value not in the list shows as it is)
        for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++) {
            if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
            if (!_stricmp(v, o)) snprintf(shown, sizeof shown, "%s", lab);
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::BeginCombo("##v", shown)) {
            for (int i = 0; field(opts, i, lab, sizeof lab), lab[0]; i++) {
                if (r.vals) field(r.vals, i, o, sizeof o); else snprintf(o, sizeof o, "%d", i);
                if (ImGui::Selectable(lab, !_stricmp(v, o))) put(r, o);
            }
            ImGui::EndCombo();
        }
    } else {
        int step = (int)lround(atof(v) * r.scale);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        snprintf(lab, sizeof lab, "%%d%s", r.unit ? r.unit : "");
        if (ImGui::SliderInt("##v", &step, r.lo, r.hi, lab, ImGuiSliderFlags_AlwaysClamp)) {
            if (r.scale == 1) snprintf(o, sizeof o, "%d", step);
            else snprintf(o, sizeof o, "%.2f", step / r.scale);
            put(r, o);
        }
    }
    ImGui::PopID();
}

static void draw_menu(void) {
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 ds = io.DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(ds.x * 0.5f, ds.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34, 0), ImGuiCond_Always);
    bool open = true;
    ImGui::Begin("Koppile settings (F1)", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
    if (ImGui::BeginTabBar("tabs")) {
        if (ImGui::BeginTabItem("Display")) {
            for (const Row &r : DISPLAY_ROWS) row(r);
            ImGui::TextDisabled("F11 or Alt+Enter switches the window mode for this run. F7 cycles the overlay.");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Controls")) {
            for (const Row &r : CONTROL_ROWS) row(r);
            ImGui::TextDisabled("Keys and buttons: [Keys] and [Gamepad buttons] in Koppile.ini.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    if (!open) InterlockedExchange(&g_open, 0);
}

// ---- threads and Vulkan
static volatile LONG g_closing;     // closed, but the key or click that closed it is still held
static void set_open(int on) {
    if (InterlockedExchange(&g_open, on) != on) rt_log("[menu] %s\n", on ? "opened" : "closed");
    if (!on) g_closing = 1;
}
// open, or just closed with a key, mouse or pad button still down (the game reads them itself, so it would see it)
extern "C" int ui_open(void) {
    if (g_open) return 1;
    if (!g_closing) return 0;
    for (int vk = 1; vk < 0xFF; vk++)
        if (GetAsyncKeyState(vk) & 0x8000) return 1;
    uint64_t b;
    int16_t ax[4];
    for (int n = 0; n < 8; n++)
        if (gfx_pad(n, &b, ax) && b) return 1;
    g_closing = 0;
    return 0;
}

extern "C" void ui_init(SDL_Window *win) {
    InitializeCriticalSection(&g_cs);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;                                     // no imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    // the fonts at twice their size at 1280x720 (13 px), drawn at FontGlobalScale = display scale / 2 (ui_draw)
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;                           // (static arrays)
    io.Fonts->AddFontFromMemoryTTF((void *)menu_font_body, sizeof menu_font_body, 26.0f, &fc);
    g_head = io.Fonts->AddFontFromMemoryTTF((void *)menu_font_head, sizeof menu_font_head, 26.0f, &fc);
    g_big = io.Fonts->AddFontFromMemoryTTF((void *)menu_font_head, sizeof menu_font_head, 88.0f, &fc);
    ImGui_ImplSDL3_InitForVulkan(win);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, NULL, 0);
    g_ctx = 1;
}

// a pad button or left-stick direction as ImGui's navigation key (0 = none)
static ImGuiKey pad_key(const SDL_Event *e, int *down) {
    static int stick[4];                                       // left, right, up, down held
    static const ImGuiKey dirs[4] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow};
    if (e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        if (e->gaxis.axis > SDL_GAMEPAD_AXIS_LEFTY) return ImGuiKey_None;
        int d = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ? 0 : 2, v = e->gaxis.value;
        for (int i = 0; i < 2; i++) {                          // (a direction is held past half way, let go under a quarter)
            int on = i ? v > 0 : v < 0, mag = v < 0 ? -v : v;
            int now = on && (mag > 16000 || (stick[d + i] && mag > 8000));
            if (now != stick[d + i]) { stick[d + i] = now; *down = now; return dirs[d + i]; }
        }
        return ImGuiKey_None;
    }
    *down = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    switch (e->gbutton.button) {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_LeftArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_RightArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_UpArrow;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_DownArrow;
    case SDL_GAMEPAD_BUTTON_SOUTH: return ImGuiKey_Space;
    case SDL_GAMEPAD_BUTTON_EAST: return ImGuiKey_Escape;
    default: return ImGuiKey_None;
    }
}

extern "C" int ui_event(const SDL_Event *e) {
    if (!g_ctx) return 0;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_UP ||
        e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        SDL_Gamepad *p = SDL_GetGamepadFromID(e->gbutton.which);
        static int combo;                                      // (both downs of one press see both held: once)
        int both = p && SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_START) && SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_BACK);
        if (both != combo && e->type != SDL_EVENT_GAMEPAD_AXIS_MOTION) {
            combo = both;
            if (both) { set_open(!g_open); return 1; }
        }
        int down = 0;
        ImGuiKey k = g_open ? pad_key(e, &down) : ImGuiKey_None;
        if (k == ImGuiKey_None) return 0;
        EnterCriticalSection(&g_cs);
        if (k == ImGuiKey_Escape && down && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) set_open(0);
        else ImGui::GetIO().AddKeyEvent(k, down);
        LeaveCriticalSection(&g_cs);
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && e->key.key == SDLK_F7) {
        overlay_cycle();
        return 1;
    }
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat &&
        (e->key.key == SDLK_F1 || (e->key.key == SDLK_ESCAPE && g_open))) {
        set_open(!g_open);
        return 1;
    }
    int input = (e->type >= SDL_EVENT_KEY_DOWN && e->type < SDL_EVENT_JOYSTICK_AXIS_MOTION) ||  // keys, text, mouse
                e->type == SDL_EVENT_WINDOW_FOCUS_GAINED || e->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
                e->type == SDL_EVENT_WINDOW_MOUSE_ENTER || e->type == SDL_EVENT_WINDOW_MOUSE_LEAVE;
    int keys_mouse = e->type >= SDL_EVENT_KEY_DOWN && e->type < SDL_EVENT_JOYSTICK_AXIS_MOTION;
    if (!input || (keys_mouse && !g_open)) return 0;           // (closed: no frames take them, so don't queue them)
    EnterCriticalSection(&g_cs);
    ImGui_ImplSDL3_ProcessEvent(e);                            // (focus and mouse-enter too, so its state stays right)
    LeaveCriticalSection(&g_cs);
    return keys_mouse;
}

static PFN_vkVoidFunction load(const char *name, void *inst) {
    return ((PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr())((VkInstance)inst, name);
}

static int vk_setup(const GfxTarget *t) {
    const GfxVk *v = gfx_vk();
    if (!v || !ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, load, v->inst)) return 0;
    static VkFormat fmt;
    fmt = t->format;
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = v->inst;
    ii.PhysicalDevice = v->phys;
    ii.Device = v->dev;
    ii.QueueFamily = v->qfam;
    ii.Queue = v->queue;
    ii.DescriptorPoolSize = 16;
    ii.MinImageCount = 2;
    ii.ImageCount = 8;                                         // vertex buffers per frame: more than frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &fmt;
    return ImGui_ImplVulkan_Init(&ii);
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL,
                         0, NULL, 1, &b);
}

extern "C" VkImageLayout ui_draw(VkCommandBuffer cb, const GfxTarget *t) {
    if ((!g_open && !overlay_mode()) || g_vk_failed || !t->view) return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    EnterCriticalSection(&g_cs);
    if (!g_vk_ok && !(g_vk_ok = vk_setup(t))) {
        g_vk_failed = 1;
        rt_log("[menu] ImGui's Vulkan backend did not start: no menu\n");
        LeaveCriticalSection(&g_cs);
        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    ImGui::GetIO().FontGlobalScale = (t->height >= 1000 ? 2.0f : t->height >= 700 ? 1.5f : 1.0f) / 2;
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    overlay_draw();
    if (g_open) draw_menu();
    ImGui::Render();
    barrier(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = t->view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea.extent = {t->width, t->height};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cb, &ri);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cb);
    vkCmdEndRendering(cb);
    LeaveCriticalSection(&g_cs);
    return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
