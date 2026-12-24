// Doors for gpu_tests/overlay.blood: the original's overlay without a device and with a clock of the test.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <SDL3/SDL.h>
#include "bbport_overlay.h"
#include "bbport_process_memory.h"
#include "bbport_settings.h"
#include "bbport_fsr41_ui.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_vulkan.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#define REF extern "C" __declspec(dllexport)

static u64 fake_time;
namespace std::chrono {
struct RefClock {
    using duration = nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = chrono::time_point<RefClock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point(duration(fake_time)); }
};
}
static int restarts, renderings;
extern "C" void ref_overlay_restarted(void) { ++restarts; }

// Where the things are that a player can point at, so that the test can.
struct SeenItem { ImVec2 at; int kind; }; // 1 an entry of a list, 2 a list, 3 a button, 0 other things
static std::vector<SeenItem> seen_items;
static bool seeing = true;
namespace ImGui {
static void See(int kind = 0) {
    const ImVec2 a = GetItemRectMin(), b = GetItemRectMax();
    if (seeing && IsItemVisible()) seen_items.push_back({{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f}, kind});
}
static bool SeenBeginItemTooltip() { See(); return BeginItemTooltip(); }
#define SEEN(name, kind) template <class... A> static bool Seen##name(A... a) { const bool r = name(a...); See(kind); return r; }
SEEN(Button, 3) SEEN(SmallButton, 0) SEEN(RadioButton, 3) SEEN(Selectable, 1) SEEN(Checkbox, 0) SEEN(SliderInt, 0) SEEN(SliderFloat, 0) SEEN(BeginCombo, 2)
}

// Keeps what the original's trophy sound gives to SDL.
static std::vector<float> last_sound;
static bool RefPut(SDL_AudioStream *stream, const void *data, int bytes) {
    last_sound.assign(static_cast<const float *>(data), static_cast<const float *>(data) + bytes / 4);
    return SDL_PutAudioStreamData(stream, data, bytes);
}
#define SDL_PutAudioStreamData RefPut
#define CASE RefOverlay0
#include "overlay_case.h"
#define CASE RefOverlay1
#include "overlay_case.h"
#define CASE RefOverlay2
#include "overlay_case.h"
#define CASE RefOverlay3
#include "overlay_case.h"
#undef SDL_PutAudioStreamData

REF u64 ref_overlay(u32 which, u32 what, u64 a, u64 b, u64 c) {
    switch (which) {
    case 0: return RefOverlay0::Door(what, a, b, c);
    case 1: return RefOverlay1::Door(what, a, b, c);
    case 2: return RefOverlay2::Door(what, a, b, c);
    default: return RefOverlay3::Door(what, a, b, c);
    }
}

static SDL_Window *window;
// 0 begins: SDL without a screen and without sound hardware; 1 the time; 2 restarts; 3 how often a frame was drawn;
// 4 how many "quit" events wait, and takes them; 5 the last sound; 6 whether text input is on, b: 1 on, 2 off;
// 7 the draw data of a viewport; 8 a text about FSR 4.1; 9 where a restart is noted;
// 10 the place of thing `a` of the last frame, of kind b (4 any), 0 without any; 11 whether to note them; 12 takes the PC's clipboard from
// the ImGui with this io.
REF u64 ref_overlay_test(u32 what, u64 a, u64 b) {
    switch (what) {
    case 0:
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginRendering = [](VkCommandBuffer, const VkRenderingInfo *) { ++renderings; };
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndRendering = [](VkCommandBuffer) {};
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) return 0;
        window = SDL_CreateWindow("overlay test", 640, 360, SDL_WINDOW_HIDDEN);
        return u64(window);
    case 1: fake_time = a; return 0;
    case 2: return u64(restarts);
    case 3: return u64(renderings);
    case 4: {
        SDL_Event events[8];
        return u64(SDL_PeepEvents(events, 8, SDL_GETEVENT, SDL_EVENT_QUIT, SDL_EVENT_QUIT));
    }
    case 5: return last_sound.empty() ? 0 : u64(last_sound.data());
    case 6:
        if (b == 1) SDL_StartTextInput(window);
        if (b == 2) SDL_StopTextInput(window);
        return SDL_TextInputActive(window);
    case 7: return u64(&reinterpret_cast<ImGuiViewportP *>(a)->DrawDataP);
    case 8: return u64(a < 13 ? Fsr41Ui::texts[a][b] : Fsr41Ui::languages[b]);
    case 9: return u64(&ref_overlay_restarted);
    case 10: {
        std::vector<ImVec2> found;
        for (const SeenItem &i : seen_items) if (b == 4 || i.kind == int(b)) found.push_back(i.at);
        return found.empty() ? 0 : std::bit_cast<u64>(found[a % found.size()]);
    }
    case 11: seeing = a; return 0;
    case 12: {
        ImGuiPlatformIO &platform = reinterpret_cast<ImGuiIO *>(a)->Ctx->PlatformIO;
        platform.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * { return "0.75"; };
        platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *) {};
        return 0;
    }
    }
    return 0;
}

// The backend's part: makes the textures that a frame wants. The same numbers on both sides.
REF void ref_overlay_textures(ImDrawData *data) {
    if (!data->Textures) return;
    for (ImTextureData *t : *data->Textures) {
        if (t->Status == ImTextureStatus_WantCreate || t->Status == ImTextureStatus_WantUpdates) {
            t->SetTexID(ImTextureID(t->UniqueID + 1));
            t->SetStatus(ImTextureStatus_OK);
        } else if (t->Status == ImTextureStatus_WantDestroy) {
            t->SetTexID(ImTextureID_Invalid);
            t->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

// How many places of two frames differ; `say` gets the first (256 bytes). `count`: vertices, indices, commands.
REF u64 ref_overlay_compare(const ImDrawData *a, const ImDrawData *b, char *say, u64 *count, u32 pixels) {
    u64 bad = 0;
    const auto same = [&](bool ok, const char *what, int i, double x, double y) {
        if (!ok && !bad++) snprintf(say, 256, "%s %d: Blood %g, C++ %g", what, i, x, y);
    };
    same(a->Valid == b->Valid, "valid", 0, a->Valid, b->Valid);
    if (!a->Valid || !b->Valid) return bad;
    same(!memcmp(&a->DisplayPos, &b->DisplayPos, 24), "display", 0, a->DisplaySize.x, b->DisplaySize.x);
    same(a->CmdLists.Size == b->CmdLists.Size, "lists", 0, a->CmdLists.Size, b->CmdLists.Size);
    for (int l = 0; l < std::min(a->CmdLists.Size, b->CmdLists.Size); ++l) {
        const ImDrawList *x = a->CmdLists[l], *y = b->CmdLists[l];
        same(!strcmp(x->_OwnerName ? x->_OwnerName : "", y->_OwnerName ? y->_OwnerName : ""), "owner of list", l, 0, 0);
        same(x->VtxBuffer.Size == y->VtxBuffer.Size, "vertices of list", l, x->VtxBuffer.Size, y->VtxBuffer.Size);
        same(x->IdxBuffer.Size == y->IdxBuffer.Size, "indices of list", l, x->IdxBuffer.Size, y->IdxBuffer.Size);
        same(x->CmdBuffer.Size == y->CmdBuffer.Size, "commands of list", l, x->CmdBuffer.Size, y->CmdBuffer.Size);
        count[0] += x->VtxBuffer.Size; count[1] += x->IdxBuffer.Size; count[2] += x->CmdBuffer.Size;
        for (int i = 0; i < std::min(x->VtxBuffer.Size, y->VtxBuffer.Size); ++i) {
            const ImDrawVert &p = x->VtxBuffer[i], &q = y->VtxBuffer[i];
            if (!memcmp(&p, &q, sizeof(p))) continue;
            same(!memcmp(&p.pos.x, &q.pos.x, 4), "vertex x", i, p.pos.x, q.pos.x);
            same(!memcmp(&p.pos.y, &q.pos.y, 4), "vertex y", i, p.pos.y, q.pos.y);
            same(p.col == q.col, "vertex color", i, p.col, q.col);
            same(!memcmp(&p.uv, &q.uv, 8), "vertex uv", i, p.uv.x, q.uv.x);
        }
        for (int i = 0; i < std::min(x->IdxBuffer.Size, y->IdxBuffer.Size); ++i)
            same(x->IdxBuffer[i] == y->IdxBuffer[i], "index", i, x->IdxBuffer[i], y->IdxBuffer[i]);
        for (int i = 0; i < std::min(x->CmdBuffer.Size, y->CmdBuffer.Size); ++i) {
            const ImDrawCmd &p = x->CmdBuffer[i], &q = y->CmdBuffer[i];
            same(!memcmp(&p.ClipRect, &q.ClipRect, 16), "clip of command", i, p.ClipRect.x, q.ClipRect.x);
            same(p.GetTexID() == q.GetTexID(), "texture of command", i, double(p.GetTexID()), double(q.GetTexID()));
            same(p.VtxOffset == q.VtxOffset && p.IdxOffset == q.IdxOffset && p.ElemCount == q.ElemCount, "range of command", i, p.ElemCount, q.ElemCount);
        }
    }
    if (!pixels || !a->Textures || !b->Textures) return bad;
    same(a->Textures->Size == b->Textures->Size, "textures", 0, a->Textures->Size, b->Textures->Size);
    for (int i = 0; i < std::min(a->Textures->Size, b->Textures->Size); ++i) {
        ImTextureData *x = (*a->Textures)[i], *y = (*b->Textures)[i];
        same(x->Width == y->Width && x->Height == y->Height && x->Format == y->Format, "size of texture", i, x->Width, y->Width);
        if (bad || !x->Pixels || !y->Pixels) continue;
        same(!memcmp(x->Pixels, y->Pixels, x->GetSizeInBytes()), "pixels of texture", i, 0, 0);
    }
    return bad;
}

// Where what is printed goes: 0 the first file, 1 the second, 2 back. The files are opened at the first call.
REF void ref_overlay_print(u32 to, const char *first, const char *second) {
    static int fds[3] = {-1, -1, -1};
    fflush(stdout);
    if (fds[2] < 0) {
        fds[2] = _dup(1);
        fds[0] = _open(first, _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, 0600);
        fds[1] = _open(second, _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, 0600);
    }
    _dup2(fds[to], 1);
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
}
