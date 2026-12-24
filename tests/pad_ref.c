/* The original's pad and input.ini in a DLL of their own, for tests/pad.blood: with a clock the test sets,
 * their log in a buffer, and stand-ins for the window (gpu/bbgpu.h) which the test also puts under Blood's
 * side. Controllers are SDL's virtual ones, on its dummy video driver: nothing of the PC's own is touched. */
#include "runtime.h"
#include "gpu/bbgpu.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#define EXPORT __declspec(dllexport)

/* What the test sets and reads. */
static struct {
    uint64_t clock;       /* microseconds */
    BbMouseInput mouse;
    int32_t menu, reload;
    uint64_t length;      /* of text */
    char text[1 << 22];   /* calls to the stand-ins, and C's log */
} state;
EXPORT void *pad_ref_state(void) { return &state; }

static void ref_note(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int n = vsnprintf(state.text + state.length, sizeof(state.text) - state.length, format, args);
    va_end(args);
    if (n > 0 && state.length + (size_t)n < sizeof(state.text)) state.length += (size_t)n;
}
static int ref_clock(struct timespec *t) {
    t->tv_sec = (time_t)(state.clock / 1000000);
    t->tv_nsec = (long)(state.clock % 1000000 * 1000);
    return 0;
}
#define clock_gettime(which, t) ref_clock(t)
#define printf ref_note
#define puts(line) ref_note("%s\n", line)
#define fprintf(file, ...) ((file) == stderr ? ref_note(__VA_ARGS__) : (void)(fprintf)(file, __VA_ARGS__))
#include "../old/src/runtime_input_config.c"
#include "../old/src/runtime_pad.c"
#undef printf

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    return 0;
}

void bbgpu_input_note_read(void) {}
int bbgpu_overlay_captures_input(void) { return state.menu; }
void bbgpu_mouse_take(BbMouseInput *out) { *out = state.mouse; state.mouse.dx = state.mouse.dy = 0; }
int bbgpu_input_reload_requested(void) { int r = state.reload; state.reload = 0; return r; }
void bbgpu_input_configure(int mouse, int32_t toggle, int32_t reload) { ref_note("call: configure %d %d %d\n", mouse, toggle, reload); }
void bbgpu_mouse_camera_configure(int direct, float sensitivity, float x, float y, int sync) {
    ref_note("call: camera %d %.9g %.9g %.9g %d\n", direct, sensitivity, x, y, sync);
}
static void note_list(const char *name, const char *const *list, int count) {
    ref_note("call: %s", name);
    for (int i = 0; i < count; ++i) ref_note(" [%s]", list[i]);
    ref_note("\n");
}
void bbgpu_prompts_configure(const char *const *list, int count) { note_list("prompts", list, count); }
void bbgpu_prompts_configure_pad(const char *const *list, int count) { note_list("pad prompts", list, count); }

/* The same for Blood: the first eight of the table that runtime/graphics.blood describes. */
EXPORT void pad_ref_stand_in(void **asks) {
    void *const all[] = {(void *)bbgpu_input_note_read, (void *)bbgpu_overlay_captures_input, (void *)bbgpu_mouse_take,
        (void *)bbgpu_input_reload_requested, (void *)bbgpu_input_configure, (void *)bbgpu_mouse_camera_configure,
        (void *)bbgpu_prompts_configure, (void *)bbgpu_prompts_configure_pad};
    memcpy(asks, all, sizeof(all));
}

EXPORT int pad_ref_start(void) {
    static const char *const off[] = {"SDL_JOYSTICK_HIDAPI", "SDL_JOYSTICK_RAWINPUT", "SDL_XINPUT_ENABLED",
        "SDL_JOYSTICK_DIRECTINPUT", "SDL_JOYSTICK_WGI", "SDL_JOYSTICK_GAMEINPUT"};
    for (size_t i = 0; i < sizeof(off) / sizeof(*off); ++i) SDL_SetHint(off[i], "0");
    SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    SDL_SetHint("SDL_VIDEO_DRIVER", "dummy");
    int count = 0;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return 0;
    SDL_free(SDL_GetGamepads(&count));
    return count == 0;
}

/* SDL itself ends the rumble, by the real clock: not noted. */
static bool SDLCALL rumble(void *name, Uint16 low, Uint16 high) {
    if (low || high) ref_note("call: rumble %s %u %u\n", (char *)name, low, high);
    return true;
}
EXPORT SDL_Joystick *pad_ref_attach(const char *name, int touchpads) {
    static const SDL_VirtualJoystickTouchpadDesc pad = {3, {0, 0, 0}};
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.ntouchpads = (Uint16)touchpads;
    d.touchpads = touchpads ? &pad : NULL;
    d.name = name;
    d.userdata = (void *)name;
    d.Rumble = rumble;
    return SDL_OpenJoystick(SDL_AttachVirtualJoystick(&d));
}
/* what: 0 the button `index`, 1 the axis, 2 a finger: value is x << 16 | y in 10000ths, or -1 for up. */
EXPORT void pad_ref_move(SDL_Joystick *j, int what, int index, int value) {
    if (what == 0) SDL_SetJoystickVirtualButton(j, index, value != 0);
    else if (what == 1) SDL_SetJoystickVirtualAxis(j, index, (Sint16)value);
    else SDL_SetJoystickVirtualTouchpad(j, 0, index, value >= 0, (float)(value >> 16) / 10000.0f, (float)(value & 0xffff) / 10000.0f, 1.0f);
}
EXPORT void pad_ref_detach(SDL_Joystick *j) { SDL_JoystickID id = SDL_GetJoystickID(j); SDL_CloseJoystick(j); SDL_DetachVirtualJoystick(id); }
EXPORT void pad_ref_update(void) { SDL_UpdateGamepads(); }
EXPORT bool *pad_ref_keys(void) { return (bool *)SDL_GetKeyboardState(NULL); }

EXPORT uintptr_t pad_ref_resolve(const char *name) { return runtime_pad_resolve(name); }
EXPORT void pad_ref_report(void) { runtime_pad_report(); }
EXPORT size_t pad_ref_config_bytes(void) { return sizeof(InputConfig); }
EXPORT void pad_ref_parse(InputConfig *out, const char *text) { input_config_parse(out, text); }
EXPORT int pad_ref_load(InputConfig *out, const char *path) { return input_config_load(out, path); }
EXPORT int pad_ref_path(char *out, size_t size) { return input_config_path(out, size); }
EXPORT const char *pad_ref_default(void) { return input_config_default_text(); }
