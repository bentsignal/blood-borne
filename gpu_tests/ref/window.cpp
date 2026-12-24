// The original's window and mouse camera beside Blood's, for gpu_tests/window.blood. No window is opened and no input
// is sent: SDL, the menu and the output are replaced by functions here that play a script and note every call, for the
// original by macros and for Blood in the import table of the test's program (the menu: at gpu.WINDOW_DOORS). Both sides get the same script, then
// their notes and their objects are compared.
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <SDL3/SDL.h>
#include "common/types.h"
#include "bbport_mouse.h"
#include "bbport_overlay.h"
#include "bbport_pad_use.h"
#include "bbport_prompts.h"
#define private public
#define WindowSDL RefWindowSDL
#include "bloodborne_cam.h"
#include "sdl_window.h"
#undef private
#define REF extern "C" __declspec(dllexport)

// ---- The script and the notes
struct World {
    // Same for both sides.
    std::vector<SDL_Event> events;
    u64 ticks = 1000;
    bool menu_open = false, area_there = false, size_there = true, usable_there = true, fullscreen_works = true, hdr = false, mode_there = true;
    u32 menu_takes = 0; // a bit for the last five of an event's kind: the menu takes it
    float area[7]{};
    int window[2] = {1280, 720}, pixels[2] = {1920, 1080}, usable[2] = {1920, 1040};
    SDL_DisplayMode mode{};
    // What a side did.
    size_t next = 0;
    bool text_entry = false, active = false, pad_in_use = false;
    u32 device = 0;
    std::vector<std::string> notes;
};
static World *world;
static std::atomic<bool> recording;
static std::atomic<float> rel_x, rel_y;
static std::atomic<u32> rel_calls;
static void Note(const char *format, ...) {
    char line[2048];
    va_list list;
    va_start(list, format);
    std::vsnprintf(line, sizeof(line), format, list);
    va_end(list);
    world->notes.emplace_back(line);
}
static SDL_Window *const Handle = reinterpret_cast<SDL_Window *>(0x1234567890);

extern "C" {
static bool F_SDL_SetHint(const char *a, const char *b) { Note("hint %s %s", a, b); return true; }
static bool F_SDL_InitSubSystem(SDL_InitFlags f) { Note("init %x", f); return true; }
static const char *F_SDL_GetError() { return "the error"; }
static SDL_DisplayID F_SDL_GetPrimaryDisplay() { return 7; }
static bool F_SDL_GetDisplayUsableBounds(SDL_DisplayID d, SDL_Rect *r) { Note("usable %u", d); *r = {3, 5, world->usable[0], world->usable[1]}; return world->usable_there; }
static SDL_PropertiesID F_SDL_CreateProperties() { return 11; }
static void F_SDL_DestroyProperties(SDL_PropertiesID p) { Note("end properties %u", p); }
static bool F_SDL_SetStringProperty(SDL_PropertiesID p, const char *n, const char *v) { Note("%u %s = %s", p, n, v); return true; }
static bool F_SDL_SetNumberProperty(SDL_PropertiesID p, const char *n, Sint64 v) { Note("%u %s = %lld", p, n, v); return true; }
static bool F_SDL_SetBooleanProperty(SDL_PropertiesID p, const char *n, bool v) { Note("%u %s = %d", p, n, v); return true; }
static void *F_SDL_GetPointerProperty(SDL_PropertiesID p, const char *n, void *v) { Note("get %u %s %p", p, n, v); return reinterpret_cast<void *>(0xabcdef); }
static bool F_SDL_GetBooleanProperty(SDL_PropertiesID p, const char *n, bool v) { Note("get %u %s %d", p, n, v); return world->hdr; }
static Sint64 F_SDL_GetNumberProperty(SDL_PropertiesID, const char *, Sint64) { return 0; }
static SDL_Window *F_SDL_CreateWindowWithProperties(SDL_PropertiesID p) { Note("create %u", p); return Handle; }
static void F_SDL_DestroyWindow(SDL_Window *w) { Note("destroy %p", w); }
static SDL_DisplayID F_SDL_GetDisplayForWindow(SDL_Window *w) { Note("display of %p", w); return 9; }
static const SDL_DisplayMode *F_SDL_GetDesktopDisplayMode(SDL_DisplayID d) { Note("desktop %u", d); return world->mode_there ? &world->mode : nullptr; }
static bool F_SDL_SetWindowFullscreenMode(SDL_Window *w, const SDL_DisplayMode *m) { Note("fullscreen %p %d", w, m == &world->mode); return world->fullscreen_works; }
static const char *F_SDL_GetCurrentVideoDriver() { return "windows"; }
static SDL_PropertiesID F_SDL_GetWindowProperties(SDL_Window *w) { Note("properties of %p", w); return 13; }
static bool F_SDL_GetWindowSizeInPixels(SDL_Window *w, int *x, int *y) { Note("pixels of %p", w); *x = world->pixels[0]; *y = world->pixels[1]; return true; }
static bool F_SDL_GetWindowSize(SDL_Window *w, int *x, int *y) { Note("size of %p", w); *x = world->window[0]; *y = world->window[1]; return world->size_there; }
static bool F_SDL_SetWindowTitle(SDL_Window *w, const char *t) { Note("title %p %s", w, t); return true; }
static bool F_SDL_SetTextInputArea(SDL_Window *w, const SDL_Rect *r, int c) { Note("area %p %d %d %d %d %d", w, r->x, r->y, r->w, r->h, c); return true; }
static bool F_SDL_StartTextInput(SDL_Window *w) { Note("start text %p", w); return true; }
static bool F_SDL_StopTextInput(SDL_Window *w) { Note("stop text %p", w); return true; }
static bool F_SDL_PollEvent(SDL_Event *e) {
    if (world->next == world->events.size()) return false;
    *e = world->events[world->next++];
    Note("event %x", e->type);
    return true;
}
static Uint64 F_SDL_GetTicks() { return world->ticks; }
static bool F_SDL_SetWindowRelativeMouseMode(SDL_Window *w, bool on) { Note("relative %p %d", w, on); return true; }
static bool F_SDL_ShowCursor() { Note("show cursor"); return true; }
static bool F_SDL_HideCursor() { Note("hide cursor"); return true; }
static SDL_GamepadType F_SDL_GetGamepadTypeForID(SDL_JoystickID id) { return SDL_GamepadType(id % 12); }
static const char *F_SDL_GetGamepadNameForID(SDL_JoystickID id) { return id % 5 ? "A Controller" : nullptr; }
static const char *F_SDL_GetGamepadStringForType(SDL_GamepadType t) { return t ? "some type" : nullptr; }
static SDL_MouseButtonFlags F_SDL_GetRelativeMouseState(float *x, float *y) { // the mouse's thread, not noted
    ++rel_calls;
    const float a = rel_x.exchange(0), b = rel_y.exchange(0);
    if (x) *x = a;
    if (y) *y = b;
    return 0;
}
static void F_text_entry(int active, const char *p, u64 pn, const char *t, u64 tn) {
    Note("entry %d %s | %s", active, std::string(p, pn).c_str(), std::string(t, tn).c_str());
    world->text_entry = active;
}
static int F_text_area(float *out) { std::memcpy(out, world->area, 28); return world->text_entry && world->area_there; }
static void F_menu_text(SDL_Window *w) { Note("menu text %p", w); }
static int F_menu_event(const SDL_Event *e) { Note("menu event %x", e->type); return world->menu_takes >> (e->type & 31) & 1; }
static int F_menu_captures() { return world->menu_open || world->text_entry; }
static BOOL WINAPI F_WriteFile(HANDLE file, const void *data, DWORD n, DWORD *done, OVERLAPPED *o) {
    if (!recording) return WriteFile(file, data, n, done, o);
    Note("print %s", std::string(static_cast<const char *>(data), n).c_str());
    *done = n;
    return TRUE;
}
}
#define FAKES(X)                                                                                                       \
    X(SDL_SetHint) X(SDL_InitSubSystem) X(SDL_GetError) X(SDL_GetPrimaryDisplay) X(SDL_GetDisplayUsableBounds)         \
    X(SDL_CreateProperties) X(SDL_DestroyProperties) X(SDL_SetStringProperty) X(SDL_SetNumberProperty)                 \
    X(SDL_SetBooleanProperty) X(SDL_GetPointerProperty) X(SDL_GetBooleanProperty) X(SDL_CreateWindowWithProperties)    \
    X(SDL_DestroyWindow) X(SDL_GetDisplayForWindow) X(SDL_GetDesktopDisplayMode) X(SDL_SetWindowFullscreenMode)        \
    X(SDL_GetCurrentVideoDriver) X(SDL_GetWindowProperties) X(SDL_GetWindowSizeInPixels) X(SDL_GetWindowSize)          \
    X(SDL_SetWindowTitle) X(SDL_SetTextInputArea) X(SDL_StartTextInput) X(SDL_StopTextInput) X(SDL_PollEvent)          \
    X(SDL_GetTicks) X(SDL_SetWindowRelativeMouseMode) X(SDL_ShowCursor) X(SDL_HideCursor) X(SDL_GetGamepadTypeForID)   \
    X(SDL_GetGamepadNameForID) X(SDL_GetGamepadStringForType) X(SDL_GetRelativeMouseState) X(WriteFile)

/// Puts the functions above into the import table of the test's program; the number that were found.
static u32 Replace(bool on) {
    static std::vector<std::pair<void **, void *>> old;
    auto put = [](void **at, void *value) {
        DWORD was;
        VirtualProtect(at, 8, PAGE_READWRITE, &was);
        *at = value;
        VirtualProtect(at, 8, was, &was);
    };
    if (!on) {
        for (auto [at, value] : old) put(at, value);
        old.clear();
        return 0;
    }
    static const std::pair<const char *, void *> fakes[] = {
#define X(name) {#name, reinterpret_cast<void *>(F_##name)},
        FAKES(X)
#undef X
    };
    u32 found = 0;
    auto *base = reinterpret_cast<u8 *>(GetModuleHandleW(nullptr));
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    auto *lib = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; lib->Name; ++lib) {
        auto *names = reinterpret_cast<u64 *>(base + lib->OriginalFirstThunk);
        auto **slots = reinterpret_cast<void **>(base + lib->FirstThunk);
        for (u32 i = 0; names[i]; ++i) {
            if (names[i] >> 63) continue;
            const char *name = reinterpret_cast<const char *>(base + names[i] + 2);
            for (auto [n, f] : fakes) {
                if (std::strcmp(n, name)) continue;
                old.push_back({&slots[i], slots[i]});
                put(&slots[i], f);
                ++found;
            }
        }
    }
    return found;
}

// ---- The original over them
#define SDL_SetHint F_SDL_SetHint
#define SDL_InitSubSystem F_SDL_InitSubSystem
#define SDL_GetError F_SDL_GetError
#define SDL_GetPrimaryDisplay F_SDL_GetPrimaryDisplay
#define SDL_GetDisplayUsableBounds F_SDL_GetDisplayUsableBounds
#define SDL_CreateProperties F_SDL_CreateProperties
#define SDL_DestroyProperties F_SDL_DestroyProperties
#define SDL_SetStringProperty F_SDL_SetStringProperty
#define SDL_SetNumberProperty F_SDL_SetNumberProperty
#define SDL_SetBooleanProperty F_SDL_SetBooleanProperty
#define SDL_GetPointerProperty F_SDL_GetPointerProperty
#define SDL_GetBooleanProperty F_SDL_GetBooleanProperty
#define SDL_GetNumberProperty F_SDL_GetNumberProperty
#define SDL_CreateWindowWithProperties F_SDL_CreateWindowWithProperties
#define SDL_DestroyWindow F_SDL_DestroyWindow
#define SDL_GetDisplayForWindow F_SDL_GetDisplayForWindow
#define SDL_GetDesktopDisplayMode F_SDL_GetDesktopDisplayMode
#define SDL_SetWindowFullscreenMode F_SDL_SetWindowFullscreenMode
#define SDL_GetCurrentVideoDriver F_SDL_GetCurrentVideoDriver
#define SDL_GetWindowProperties F_SDL_GetWindowProperties
#define SDL_GetWindowSizeInPixels F_SDL_GetWindowSizeInPixels
#define SDL_GetWindowSize F_SDL_GetWindowSize
#define SDL_SetWindowTitle F_SDL_SetWindowTitle
#define SDL_SetTextInputArea F_SDL_SetTextInputArea
#define SDL_StartTextInput F_SDL_StartTextInput
#define SDL_StopTextInput F_SDL_StopTextInput
#define SDL_PollEvent F_SDL_PollEvent
#define SDL_GetTicks F_SDL_GetTicks
#define SDL_SetWindowRelativeMouseMode F_SDL_SetWindowRelativeMouseMode
#define SDL_ShowCursor F_SDL_ShowCursor
#define SDL_HideCursor F_SDL_HideCursor
#define SDL_GetGamepadTypeForID F_SDL_GetGamepadTypeForID
#define SDL_GetGamepadNameForID F_SDL_GetGamepadNameForID
#define SDL_GetGamepadStringForType F_SDL_GetGamepadStringForType
namespace FakeOverlay {
using TextArea = BbOverlay::TextArea;
static bool HandleEvent(const SDL_Event &e) { return F_menu_event(&e); }
static void UpdateTextInput(SDL_Window *w) { F_menu_text(w); }
static bool CapturesInput() { return F_menu_captures(); }
static void SetTextEntry(bool on, const std::string &p, const std::string &t) { F_text_entry(on, p.data(), p.size(), t.data(), t.size()); }
static bool TextEntryArea(TextArea &a) { return F_text_area(&a.x); }
} // namespace FakeOverlay
namespace FakeMouse {
static void Start() {}
static void Stop() {}
static void SetActive(bool on) { world->active = on; }
static void SetPadInUse(bool on) { world->pad_in_use = on; }
} // namespace FakeMouse
namespace FakePrompts {
using namespace BbPrompts;
static u32 device;
static void OnInput(Device d) { device = d + 1; }
static void OnControllerConnected(Device d) { if (!device) device = d + 1; }
static void Apply() {}
} // namespace FakePrompts
namespace std {
static int fake_printf(const char *format, ...) {
    char line[1024];
    va_list list;
    va_start(list, format);
    vsnprintf(line, sizeof(line), format, list);
    va_end(list);
    Note("print %s", line);
    return 0;
}
static const char *fake_getenv(const char *name) {
    static char room[2][64];
    char *at = room[name[3] == 'F'];
    at[0] = 0;
    SetLastError(0);
    GetEnvironmentVariableA(name, at, 64);
    return GetLastError() == ERROR_ENVVAR_NOT_FOUND ? nullptr : at;
}
} // namespace std
#define BbOverlay FakeOverlay
#define BbMouse FakeMouse
#define BbPrompts FakePrompts
#define printf fake_printf
#define getenv fake_getenv
#include <window.cpp> // the one beside the headers above, not this file
#undef printf
#undef getenv
#undef BbPrompts
#undef BbMouse
#undef BbOverlay

#define BbMouse RefMouse
static std::atomic<u32> ref_calls;
static void CountRef(float *, float *) { ++ref_calls; }
#define SDL_GetRelativeMouseState CountRef
namespace RefMouse { void Start(); void Stop(); void SetActive(bool); void SetPadInUse(bool); }
#include <bbport_mouse.cpp>
#undef BbMouse

using Window = Frontend::RefWindowSDL;
using Frontend::MouseInput;
using Cam = Core::BloodborneCam;

// ---- Both sides
/// In gpu_tests/window.blood's order.
struct Blood {
    void (*open)(void *, s32, s32, const char *);
    void (*close)(void *);
    u32 (*poll)(void *);
    void (*text_begin)(void *, const char *, u64, const char *, u64);
    int (*text_poll)(void *, char *, u64);
    void (*text_cancel)(void *);
    void (*mouse_take)(void *, MouseInput *);
    void (*input)(void *, u32, s32, s32);
    int (*reload)(void *);
    void *(*aim_at)();
    void (*aim_configure)(u32, float, float, float, u32);
    u32 (*aim_locked_on)();
    void (*aim_apply)(uintptr_t);
    u32 (*aim_enable)(u32);
    void (*aim_motion)(float, float);
    void (*aim_turn)(uintptr_t, float, float);
    void (*pads)(u32 what, void *, u32 id, s32 which, u32 value, u32 *out);
    u32 *active, *pad_in_use, *device;
    u64 *menu; // the address of the menu's functions
};
static u64 checks, bad;
static bool Same(const char *what, bool same) {
    ++checks;
    if (!same && ++bad <= 20) std::fprintf(stderr, "  differs: %s\n", what);
    return same;
}

static void Pads(const Blood &b, std::mt19937 &rng) {
    BbPadUse::Pads a{};
    BbPadUse::Pads c{};
    for (u32 i = 0; i < 300000; ++i) {
        const u32 id = rng() % 7, what = rng() % 32;
        const s32 which = what < 3 ? s32(rng()) : s32(rng() % 8) - 1;
        const s16 value = rng() % 4 ? s16(rng() % 5 * 4000 * (rng() % 2 ? 1 : -1) + s32(rng() % 3) - 1) : s16(rng());
        const u32 call = what < 12 ? 0 : what < 30 ? 1 : 2;
        const bool down = rng() % 2;
        u32 out[3]{};
        if (call == 0) a.Button(id, which, down);
        if (call == 1) a.Axis(id, which, value);
        if (call == 2) a.Removed(id);
        b.pads(call, &c, id, which, call == 0 ? down : u16(value), out);
        Same("controllers", !std::memcmp(&a, &c, sizeof(a)));
        Same("controllers in use", out[0] == a.InUse() && out[1] == a.SticksPushed(BbPadUse::OffRest) && out[2] == a.SticksPushed(BbPadUse::Turning));
        if (rng() % 2000 == 0) a = c = {};
    }
}

static const char *const Texts[] = {"a", "Hunter", "\xc3\xa9", "\xed\x95\x9c", "\xf0\x9f\xa9\xb8", "", "\xa9\x80", "a longer piece of text, longer than what a string keeps in itself"};
static SDL_Event Event(std::mt19937 &rng) {
    static const u32 kinds[] = {
        SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP,
        SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_GAMEPAD_BUTTON_DOWN,
        SDL_EVENT_GAMEPAD_BUTTON_UP, SDL_EVENT_GAMEPAD_BUTTON_UP, SDL_EVENT_GAMEPAD_REMOVED, SDL_EVENT_GAMEPAD_ADDED, SDL_EVENT_GAMEPAD_AXIS_MOTION,
        SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_TEXT_INPUT,
        SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_EDITING, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_HDR_STATE_CHANGED,
        SDL_EVENT_WINDOW_MOVED, SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_QUIT, 0x8001};
    static const SDL_Keycode keys[] = {SDLK_BACKSPACE, SDLK_BACKSPACE, SDLK_BACKSPACE, SDLK_A, SDLK_B, SDLK_RETURN, SDLK_KP_ENTER, SDLK_ESCAPE, SDLK_INSERT};
    SDL_Event e;
    for (u64 &w : reinterpret_cast<u64(&)[16]>(e)) w = u64(rng()) << 32 | rng();
    e.type = kinds[rng() % (rng() % 50 ? 27 : 30)];
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        e.key.scancode = SDL_Scancode(rng() % 3 ? 4 + rng() % 5 : 64 + rng() % 2);
        e.key.key = keys[rng() % std::size(keys)];
        e.key.repeat = rng() % 4 == 0;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        e.motion.which = rng() % 3;
        e.motion.xrel = (s32(rng() % 400) - 200) / 40.0f;
        e.motion.yrel = (s32(rng() % 400) - 200) / 40.0f;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: e.button.button = 1 + rng() % 5; break;
    case SDL_EVENT_MOUSE_WHEEL:
        e.wheel.x = s32(rng() % 3) - 1;
        e.wheel.y = s32(rng() % 3) - 1;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        e.gbutton.which = rng() % 6;
        e.gbutton.button = rng() % 5;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        e.gaxis.which = rng() % 6;
        e.gaxis.axis = rng() % 7;
        e.gaxis.value = rng() % 2 ? 0 : s16(rng());
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED: e.gdevice.which = rng() % 14; break;
    case SDL_EVENT_TEXT_INPUT: e.text.text = Texts[rng() % std::size(Texts)]; break;
    case SDL_EVENT_TEXT_EDITING: e.edit.text = rng() % 4 ? Texts[rng() % std::size(Texts)] : nullptr; break;
    case SDL_EVENT_WINDOW_HDR_STATE_CHANGED: e.window.data1 = rng() % 2; break;
    }
    return e;
}

/// The object's fields but the locks, the texts and the window's address, which each side keeps in its own way.
static bool SameWindow(const Window &a, const Window &b) {
    const bool same = a.width == b.width && a.height == b.height && a.is_open == b.is_open && a.on_hdr_display == b.on_hdr_display &&
        a.text_requested == b.text_requested && a.text_active == b.text_active && a.text_cancel_requested == b.text_cancel_requested &&
        a.text_state == b.text_state && !std::memcmp(a.text_area, b.text_area, sizeof(a.text_area)) && a.window == b.window &&
        a.window_info.type == b.window_info.type && a.window_info.render_surface == b.window_info.render_surface &&
        !a.window_info.display_connection && !b.window_info.display_connection && b.window_info.render_surface_scale == 1.0f &&
        !std::memcmp(&a.mouse, &b.mouse, 17) && a.mouse_mode_available == b.mouse_mode_available && a.mouse_mode_on == b.mouse_mode_on &&
        a.input_configured_once == b.input_configured_once && a.toggle_scancode == b.toggle_scancode && a.reload_scancode == b.reload_scancode &&
        a.reload_requested == b.reload_requested && a.window_focused == b.window_focused && a.mouse_captured_last == b.mouse_captured_last &&
        a.cursor_hidden == b.cursor_hidden && !std::memcmp(&a.pads, &b.pads, sizeof(a.pads)) && a.cam_hook_failed == b.cam_hook_failed;
    return Same("the window's object", same);
}
static void SameNotes(const World &a, const World &b, const char *when) {
    if (Same(when, a.notes == b.notes)) return;
    for (size_t i = 0; bad <= 20 && i < std::max(a.notes.size(), b.notes.size()); ++i) {
        const std::string x = i < a.notes.size() ? a.notes[i] : "(nothing)", y = i < b.notes.size() ? b.notes[i] : "(nothing)";
        if (x != y) { std::fprintf(stderr, "    call %zu: C++ %s, Blood %s\n", i, x.c_str(), y.c_str()); break; }
    }
}
template <class A, class B>
static void Both(World &base, const char *when, World *kept, A &&original, B &&blood) {
    for (int side = 0; side < 2; ++side) {
        World w = base;
        w.text_entry = kept[side].text_entry;
        w.active = kept[side].active;
        w.pad_in_use = kept[side].pad_in_use;
        kept[side] = std::move(w);
        world = &kept[side];
        recording = true;
        if (side) blood(); else original();
        recording = false;
    }
    SameNotes(kept[0], kept[1], when);
}

/// Room for a window as its class starts it, without its constructor's work.
static Window *Raw() {
    auto *w = static_cast<Window *>(std::calloc(1, sizeof(Window)));
    w->is_open = true;
    w->window_focused = true;
    w->window_info.render_surface_scale = 1.0f;
    return w;
}

static void Windows(const Blood &b, std::mt19937 &rng) {
    FakePrompts::device = *b.device = 0;
    World base, kept[2];
    // How it opens.
    static const char *const modes[] = {nullptr, "fullscreen", "borderless", "windowed", ""}, *const fulls[] = {nullptr, "1", "0", "", "10"};
    for (u32 i = 0; i < 1500; ++i) {
        SetEnvironmentVariableA("BB_WINDOW_MODE", modes[i % 5]);
        SetEnvironmentVariableA("BB_FULLSCREEN", fulls[i / 5 % 5]);
        base = {};
        base.hdr = rng() % 2;
        base.usable_there = rng() % 5;
        base.mode_there = rng() % 5;
        base.fullscreen_works = rng() % 5;
        base.usable[0] = rng() % 9 ? 300 + rng() % 4000 : 0;
        base.usable[1] = rng() % 9 ? 30 + rng() % 2500 : 0;
        base.mode.w = 100 + rng() % 4000;
        base.mode.h = 100 + rng() % 4000;
        base.mode.refresh_rate = rng() % 4 ? (rng() % 480000) / 1000.0f : rng() % 200 + 0.5f;
        base.pixels[0] = rng() % 5000;
        base.pixels[1] = rng() % 5000;
        const s32 w = rng() % 20 ? 1 + rng() % 8000 : 0, h = rng() % 20 ? 1 + rng() % 5000 : -5;
        const std::string title = std::string("Bloodborne ") + Texts[rng() % std::size(Texts)];
        Window *one = nullptr, *two = Raw();
        Both(base, "opening", kept, [&] { one = new Window(w, h, title.c_str()); }, [&] { b.open(two, w, h, title.c_str()); });
        SameWindow(*one, *two);
        if (i < 1499) {
            Both(base, "closing", kept, [&] { delete one; }, [&] { b.close(two); });
            std::free(two);
            continue;
        }
        // Then what comes in.
        std::string prompt, initial;
        u64 opened = 0, ended = 0, captured = 0, hooked = 0;
        for (u32 round = 0; round < 150000; ++round) {
            base.ticks += rng() % 25;
            base.menu_open = rng() % 40 ? base.menu_open : rng() % 2;
            base.menu_takes = rng() % 30 ? 0 : rng();
            base.area_there = rng() % 4;
            base.size_there = rng() % 20;
            if (rng() % 10 == 0) for (float &f : base.area) f = (s32(rng() % 6000) - 500) / 3.0f;
            if (rng() % 50 == 0) for (int *p : {base.window, base.pixels}) { p[0] = rng() % 5000; p[1] = rng() % 3000; }
            base.events.clear();
            for (u32 n = rng() % 6; n; --n) base.events.push_back(Event(rng));
            if (rng() % 60 == 0) {
                prompt = Texts[rng() % std::size(Texts)];
                initial = Texts[rng() % std::size(Texts)];
                one->BeginTextInput(initial, prompt);
                b.text_begin(two, initial.data(), initial.size(), prompt.data(), prompt.size());
                ++opened;
            }
            if (rng() % 300 == 0) { one->CancelTextInput(); b.text_cancel(two); }
            if (rng() % 200 == 0) {
                const bool available = rng() % 5;
                const s32 toggle = rng() % 5 ? 64 : 0, reload = rng() % 5 ? 65 : 0;
                one->ConfigureInput(available, toggle, reload);
                b.input(two, available, toggle, reload);
            }
            if (rng() % 200 == 0) {
                const bool direct = rng() % 2;
                Cam::Instance().Configure(direct, 1.5f);
                b.aim_configure(direct, 1.5f, 1.0f, 1.0f, 1);
            }
            // The camera's update runs, or not (then the camera counts as locked on).
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            Cam::Instance().m_lastApplyMs = static_cast<Cam *>(b.aim_at())->m_lastApplyMs = rng() % 4 ? now + 60000 : now - 5000;
            u32 open[2];
            Both(base, "events", kept, [&] { open[0] = one->PollEvents(); }, [&] { open[1] = b.poll(two); });
            Same("whether it is open", open[0] == open[1]);
            Same("whether the mouse is the camera's", kept[0].active == !!*b.active);
            Same("whether a controller turns", kept[0].pad_in_use == !!*b.pad_in_use);
            Same("the prompts' device", FakePrompts::device == *b.device);
            Same("the camera's hook", Cam::Instance().IsEnabled() == static_cast<Cam *>(b.aim_at())->IsEnabled());
            SameWindow(*one, *two);
            // The original gives a string, of which its caller (shim/bbgpu.cpp) copied what fits.
            static char typed[4096];
            const u64 room = rng() % 8 ? sizeof(typed) : rng() % 20;
            std::memset(typed, 'x', sizeof(typed));
            std::string x;
            const int s = one->PollTextInput(x), t = b.text_poll(two, typed, room);
            Same("the text", s == t && (room ? x.substr(0, room - 1) == typed : typed[0] == 'x'));
            ended += s != 0 && !base.events.empty();
            captured += one->mouse_captured_last;
            hooked += kept[0].active;
            if (rng() % 2) {
                MouseInput p{}, q{};
                world = &base;
                one->TakeMouseInput(p);
                b.mouse_take(two, &q);
                Same("the mouse's input", !std::memcmp(&p, &q, 17));
                SameWindow(*one, *two);
            }
            if (rng() % 2) Same("input.ini again", one->TakeInputReloadRequested() == b.reload(two));
            if (rng() % 100 == 0) one->is_open = two->is_open = true;
        }
        std::fprintf(stderr, "  150000 turns: %llu text dialogs, %llu with the mouse captured, %llu with the camera hooked\n", opened, captured, hooked);
        Both(base, "closing", kept, [&] { delete one; }, [&] { b.close(two); });
        std::free(two);
        Same("the camera's hook at the end", !Cam::Instance().IsEnabled() && !static_cast<Cam *>(b.aim_at())->IsEnabled());
    }
    SetEnvironmentVariableA("BB_WINDOW_MODE", nullptr);
    SetEnvironmentVariableA("BB_FULLSCREEN", nullptr);
}

// ---- The camera
/// A function (camera, out) around the two loads that the hook replaces, at +0x55: it fills the registers, sets the
/// carry flag, writes into the red zone and stores all of it afterwards.
static const u8 Update[] = {
    0x41, 0x55, 0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x49, 0x89, 0xcd, 0x48, 0x89, 0xd6, 0xb8, 0x11, 0x11, 0x00, 0x00, 0xb9, 0x22, 0x22, 0x00,
    0x00, 0xba, 0x33, 0x33, 0x00, 0x00, 0x41, 0xb8, 0x44, 0x44, 0x00, 0x00, 0x41, 0xb9, 0x55, 0x55, 0x00, 0x00, 0x41, 0xba, 0x66, 0x66, 0x00, 0x00,
    0x41, 0xbb, 0x77, 0x77, 0x00, 0x00, 0xbb, 0x88, 0x88, 0x00, 0x00, 0x66, 0x0f, 0x6e, 0xd0, 0x66, 0x0f, 0x6e, 0xd9, 0x66, 0x0f, 0x6e, 0xe2, 0x66,
    0x41, 0x0f, 0x6e, 0xe8, 0xc7, 0x44, 0x24, 0xf8, 0x99, 0x99, 0x00, 0x00, 0xf9, 0xc4, 0xc1, 0x7a, 0x10, 0x85, 0x40, 0x01, 0x00, 0x00, 0xc4, 0xc1,
    0x7a, 0x10, 0x8d, 0x50, 0x01, 0x00, 0x00, 0x48, 0x89, 0x06, 0x0f, 0x92, 0xc0, 0x88, 0x46, 0x08, 0x48, 0x89, 0x4e, 0x10, 0x48, 0x89, 0x56, 0x18,
    0x4c, 0x89, 0x46, 0x20, 0x4c, 0x89, 0x4e, 0x28, 0x4c, 0x89, 0x56, 0x30, 0x4c, 0x89, 0x5e, 0x38, 0x48, 0x89, 0x5e, 0x40, 0x8b, 0x44, 0x24, 0xf8,
    0x89, 0x46, 0x48, 0xf3, 0x0f, 0x7f, 0x46, 0x50, 0xf3, 0x0f, 0x7f, 0x4e, 0x60, 0xf3, 0x0f, 0x7f, 0x56, 0x70, 0xf3, 0x0f, 0x7f, 0x9e, 0x80, 0x00,
    0x00, 0x00, 0xf3, 0x0f, 0x7f, 0xa6, 0x90, 0x00, 0x00, 0x00, 0xf3, 0x0f, 0x7f, 0xae, 0xa0, 0x00, 0x00, 0x00, 0x48, 0x83, 0xc4, 0x28, 0x5f, 0x5e,
    0x5b, 0x41, 0x5d, 0xc3};
static constexpr u64 Main = 0x2000, Bytes = 0x5000000, Monocular = Main + 0x80553E8D0 - 0x80143CEAA;
static u8 *Region(u32 seed) {
    auto *r = static_cast<u8 *>(VirtualAlloc(nullptr, Bytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!r) return nullptr;
    std::mt19937 rng(seed);
    for (u32 i = 0; i < 0x4000; ++i) r[i] = u8(rng());
    std::memcpy(r + Main - 0x55, Update, sizeof(Update));
    DWORD was;
    VirtualProtect(r, Bytes, PAGE_EXECUTE_READ, &was); // one region, as the search wants it
    return r;
}
static DWORD Protection(const u8 *at) {
    MEMORY_BASIC_INFORMATION m{};
    VirtualQuery(at, &m, sizeof(m));
    return m.Protect;
}

static void RandomCamera(std::mt19937 &rng, float *c) {
    auto real = [&](float most) { return (s32(rng()) / 2147483648.0f) * most; };
    for (u32 i = 0; i < 0xa0; ++i) c[i] = real(5);
    c[0x140 / 4] = real(rng() % 8 ? 2.0f : 10.0f);
    c[0x144 / 4] = real(rng() % 8 ? 3.2f : 30.0f);
    c[0x154 / 4] = rng() % 16 ? 0.0f : 1.0f;
    c[0x1ec / 4] = rng() % 4 ? 1.2f : real(4);
    c[0x1f0 / 4] = rng() % 4 ? -1.1f : real(4);
    const float reach = rng() % 16 ? 6.0f : rng() % 2 ? 200.0f : 0.0005f;
    for (u32 i = 0; i < 3; ++i) {
        c[0xd0 / 4 + i] = real(rng() % 4 ? 300.0f : 0.0f);
        c[0x100 / 4 + i] = c[0xd0 / 4 + i] + real(rng() % 8 ? reach : 0.0f);
    }
}
static bool SameCam(const Cam &a, const Cam &b) {
    return Same("the camera's object", a.m_enabled == b.m_enabled && a.m_configured == b.m_configured && a.m_scale == b.m_scale && a.m_scale_x == b.m_scale_x &&
        a.m_scale_y == b.m_scale_y && a.m_sync == b.m_sync && a.m_lockedOn == b.m_lockedOn &&
        std::bit_cast<u32>(a.m_pendingX.load()) == std::bit_cast<u32>(b.m_pendingX.load()) && std::bit_cast<u32>(a.m_pendingY.load()) == std::bit_cast<u32>(b.m_pendingY.load()) &&
        a.m_addressesResolved == b.m_addressesResolved && a.m_addressSearchFailed == b.m_addressSearchFailed && !std::memcmp(a.m_camMainOrig, b.m_camMainOrig, 54));
}

static void Camera(const Blood &b, std::mt19937 &rng) {
    Cam &one = Cam::Instance();
    Cam &two = *new (b.aim_at()) Cam;
    SameCam(one, two);
    // Each side finds a region of its own: the second is there only once the first is hooked.
    u8 *r[2] = {Region(1), nullptr};
    if (!Same("a region", r[0])) return;
    Same("hooked", one.SetEnabled(true));
    r[1] = Region(1);
    if (!Same("a region", r[1])) return;
    Same("hooked", b.aim_enable(1));
    Same("where the code is", one.m_addrCamMain == u64(r[0]) + Main && two.m_addrCamMain == u64(r[1]) + Main && one.m_cameraOffset - s64(r[0]) == two.m_cameraOffset - s64(r[1]));
    for (u32 i = 0; i < 4; ++i) Same("where the code is", one.m_addrCamNop[i] - u64(r[0]) == two.m_addrCamNop[i] - u64(r[1]));
    for (u8 *region : r) { DWORD was; VirtualProtect(region + 0x10000, Bytes - 0x10000, PAGE_READWRITE, &was); }
    Same("where the monocular is", one.m_monocularBase == u64(r[0]) + Monocular && two.m_monocularBase == u64(r[1]) + Monocular);

    alignas(16) float cam[2][0xa0];
    alignas(16) u8 out[2][176];
    float hidden[2][0x60];
    std::unique_ptr<u8[]> clean(new u8[0x4000]);
    u8 *fresh = Region(1);
    if (!Same("a region", fresh)) return;
    std::memcpy(clean.get(), fresh, 0x4000);
    VirtualFree(fresh, 0, MEM_RELEASE);
    auto run = [&](u32 side) { reinterpret_cast<void (*)(void *, void *)>(r[side] + Main - 0x55)(cam[side], out[side]); };
    for (u32 round = 0; round < 400; ++round) {
        const bool on = round % 3 != 2;
        Same("switching", one.SetEnabled(on) == !!b.aim_enable(on));
        SameCam(one, two);
        bool same = true;
        for (u32 i = 0; i < 0x4000; ++i) same = same && (r[0][i] == r[1][i] || (on && i >= Main + 6 && i < Main + 14));
        Same("the game's code", same && (on ? r[1][Main] == 0xff : !std::memcmp(r[1], clean.get(), 0x4000)));
        Same("its protection", Protection(r[0] + Main) == PAGE_EXECUTE_READ && Protection(r[1] + Main) == PAGE_EXECUTE_READ);
        for (u32 i = 0; i < 100; ++i) {
            RandomCamera(rng, cam[0]);
            std::memcpy(cam[1], cam[0], sizeof(cam[0]));
            run(0), run(1); // the time of the last update
            if (rng() % 8) {
                const float x = s32(rng() % 200) - 100, y = s32(rng() % 200) - 100;
                for (u32 n = 1 + rng() % 3; n; --n) { one.OnMouseMotion(x, y); b.aim_motion(x, y); }
            }
            SameCam(one, two);
            std::memset(out, 0, sizeof(out));
            run(0), run(1);
            Same("the hooked update's registers", !std::memcmp(out[0], out[1], sizeof(out[0])));
            Same("the hooked update's camera", !std::memcmp(cam[0], cam[1], sizeof(cam[0])));
            SameCam(one, two);
            Same("locked on", one.IsLockedOn() == !!b.aim_locked_on());
        }
    }
    Same("hooked", one.SetEnabled(true) && b.aim_enable(1));
    // Turning, each configuration for a while.
    for (u32 i = 0; i < 2000000; ++i) {
        if (i % 5000 == 0) {
            const float s = rng() % 6 ? (rng() % 3000) / 1000.0f : rng() % 3 == 0 ? NAN : rng() % 2 ? -1.0f : 21.0f, x = rng() % 3 ? 1.0f : -1.25f, y = rng() % 3 ? 0.8f : -1.0f;
            const bool sync = rng() % 4, direct = rng() % 2;
            one.Configure(direct, s, x, y, sync);
            b.aim_configure(direct, s, x, y, sync);
            SameCam(one, two);
            // The monocular: base, +0x68, +0x84 whether it is used, +0x68 again, +0x148 and +0x14c. Or something wrong there.
            const u32 how = rng() % 6;
            for (u32 side = 0; side < 2; ++side) {
                u8 *p = r[side] + Bytes / 2;
                *reinterpret_cast<u8 **>(r[side] + Monocular) = how == 0 ? nullptr : how == 1 ? reinterpret_cast<u8 *>(0x10) : how == 2 ? reinterpret_cast<u8 *>(~0x20ull) : p;
                *reinterpret_cast<u8 **>(p + 0x68) = p + 0x1000;
                *reinterpret_cast<u32 *>(p + 0x1084) = how == 4;
                *reinterpret_cast<u8 **>(p + 0x1068) = p + 0x2000;
            }
        }
        if (i % 16 == 0) RandomCamera(rng, cam[0]), std::memcpy(cam[1], cam[0], sizeof(cam[0]));
        for (u32 side = 0; side < 2; ++side) {
            if (i % 16 == 0) std::memcpy(r[side] + Bytes / 2 + 0x2148, &cam[0][0x140 / 4], 8);
        }
        const float x = (s32(rng() % 4001) - 2000) / 8.0f, y = (s32(rng() % 4001) - 2000) / 16.0f;
        one.Turn(uintptr_t(cam[0]), x, y);
        b.aim_turn(uintptr_t(cam[1]), x, y);
        for (u32 side = 0; side < 2; ++side) std::memcpy(hidden[side], r[side] + Bytes / 2 + 0x2148, 8);
        if (!Same("a turn", !std::memcmp(cam[0], cam[1], sizeof(cam[0])) && !std::memcmp(hidden[0], hidden[1], 8)) && bad < 5)
            for (u32 k = 0; k < 0xa0; ++k) if (std::bit_cast<u32>(cam[0][k]) != std::bit_cast<u32>(cam[1][k])) std::fprintf(stderr, "    +0x%x: C++ %.9g, Blood %.9g\n", k * 4, cam[0][k], cam[1][k]);
    }
    for (u32 side = 0; side < 2; ++side) *reinterpret_cast<u8 **>(r[side] + Monocular) = nullptr;
    // Time without the camera's update.
    run(0), run(1);
    Same("locked on after an update", one.IsLockedOn() == !!b.aim_locked_on());
    one.OnMouseMotion(5, 6), b.aim_motion(5, 6);
    std::this_thread::sleep_for(std::chrono::milliseconds(130));
    Same("locked on without updates", one.IsLockedOn() && b.aim_locked_on());
    one.OnMouseMotion(7, 8), b.aim_motion(7, 8);
    SameCam(one, two);
    Same("motion that is not saved up", two.m_pendingX == 7.0f && two.m_pendingY == 8.0f);
    Same("unhooked", !one.SetEnabled(false) && !b.aim_enable(0));
    SameCam(one, two);
    // Code that was changed meanwhile is left alone.
    for (u32 side = 0; side < 2; ++side) { DWORD was; VirtualProtect(r[side], 0x4000, PAGE_EXECUTE_READWRITE, &was); r[side][Main + 3] ^= 1; }
    Same("changed code", !one.SetEnabled(true) && !b.aim_enable(1));
    for (u32 side = 0; side < 2; ++side) r[side][Main + 3] ^= 1;
    SameCam(one, two);
}

/// Blood's thread for the mouse: how often it asks, and that its motion reaches the camera.
static void Mouse(const Blood &b) {
    World w;
    world = &w;
    recording = true;
    Window *window = Raw();
    b.open(window, 800, 600, "mouse");
    recording = false;
    Cam &cam = *static_cast<Cam *>(b.aim_at());
    b.aim_enable(1);
    cam.m_lastApplyMs = 1;
    RefMouse::Start();
    const u32 before = rel_calls, ref_before = ref_calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    std::fprintf(stderr, "  the mouse is read %u times in 3 s, by C++ beside it %u times\n", rel_calls - before, ref_calls - ref_before);
    RefMouse::Stop();
    auto moved = [&](u32 active, u32 pad) {
        *b.active = active;
        *b.pad_in_use = pad;
        cam.m_pendingX = cam.m_pendingY = 0;
        rel_y = 4;
        rel_x = 3;
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        return rel_x == 0 && cam.m_pendingX == 3.0f && cam.m_pendingY == 4.0f;
    };
    // Twice, as the thread may take one half of the motion before the other is there.
    Same("the mouse's motion", moved(1, 0) || moved(1, 0));
    Same("the mouse's motion while not captured", !moved(0, 0) && cam.m_pendingX == 0 && cam.m_pendingY == 0);
    Same("the mouse's motion while a controller turns", !moved(1, 1) && cam.m_pendingX == 0 && cam.m_pendingY == 0);
    *b.active = *b.pad_in_use = 0;
    recording = true;
    b.close(window);
    recording = false;
    const u32 after = rel_calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Same("the thread's end", rel_calls == after && !cam.IsEnabled());
    std::free(window);
}

/// Nanoseconds of a call, the best of 20 times 20,000.
template <class F>
static double Time(F &&f) {
    u64 best = ~0ull;
    for (u32 k = 0; k < 20; ++k) {
        const auto start = std::chrono::steady_clock::now();
        for (u32 i = 0; i < 20000; ++i) f(i);
        best = std::min<u64>(best, std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    }
    return best / 20000.0;
}
static void Times(const Blood &b) {
    World w;
    world = &w;
    Cam &one = Cam::Instance(), &two = *static_cast<Cam *>(b.aim_at());
    recording = true;
    auto *a = new Window(800, 600, "a");
    Window *c = Raw();
    b.open(c, 800, 600, "a");
    alignas(16) float cam[0xa0];
    std::mt19937 rng(5);
    RandomCamera(rng, cam);
    cam[0x154 / 4] = 0;
    for (u32 i = 0; i < 3; ++i) cam[0xd0 / 4 + i] = 10.0f + i, cam[0x100 / 4 + i] = 12.0f - i;
    one.Configure(true, 1), b.aim_configure(1, 1, 1, 1, 1);
    one.SetEnabled(true), b.aim_enable(1);
    MouseInput m;
    volatile u32 sink = 0;
    auto say = [](const char *what, double blood, double original) { std::fprintf(stderr, "  %s: Blood %.1f ns, C++ %.1f ns\n", what, blood, original); };
    say("the camera's update, no motion", Time([&](u32) { b.aim_apply(uintptr_t(cam)); }), Time([&](u32) { one.Apply(uintptr_t(cam)); }));
    say("motion and the camera's update", Time([&](u32 i) { b.aim_motion(i & 1 ? 3 : -3, 1); b.aim_apply(uintptr_t(cam)); }),
        Time([&](u32 i) { one.OnMouseMotion(i & 1 ? 3 : -3, 1); one.Apply(uintptr_t(cam)); }));
    say("whether locked on", Time([&](u32) { sink = sink + b.aim_locked_on(); }), Time([&](u32) { sink = sink + one.IsLockedOn(); }));
    say("the mouse for the controller", Time([&](u32) { b.mouse_take(c, &m); }), Time([&](u32) { a->TakeMouseInput(m); }));
    say("whether to read input.ini", Time([&](u32) { sink = sink + b.reload(c); }), Time([&](u32) { sink = sink + a->TakeInputReloadRequested(); }));
    auto poll = [&](auto &&f) { return Time([&](u32 i) { if (i % 256 == 0) w.notes.clear(); f(); }); };
    say("a turn without events (with these notes)", poll([&] { sink = sink + b.poll(c); }), poll([&] { sink = sink + a->PollEvents(); }));
    w.notes.clear();
    b.close(c);
    delete a;
    recording = false;
    std::free(c);
    (void)two;
}

/// What differs, as `checks << 32 | bad`.
REF u64 ref_window(const Blood *b, u32 seed) {
    checks = bad = 0;
    std::mt19937 rng(seed);
    Pads(*b, rng);
    Camera(*b, rng);
    static const void *const menu[] = {
        reinterpret_cast<void *>(F_text_entry), reinterpret_cast<void *>(F_text_area), reinterpret_cast<void *>(F_menu_text),
        reinterpret_cast<void *>(F_menu_event), reinterpret_cast<void *>(F_menu_captures)};
    *b->menu = reinterpret_cast<u64>(menu);
    const u32 found = Replace(true);
    if (Same("all of SDL is replaced", found == 35)) {
        Windows(*b, rng);
        Mouse(*b);
        Times(*b);
    } else {
        std::fprintf(stderr, "  %u functions replaced\n", found);
    }
    Replace(false);
    *b->menu = 0;
    return checks << 32 | bad;
}
