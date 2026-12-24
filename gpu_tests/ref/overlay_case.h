// The whole original once more, as namespace CASE, with statics of its own: what it reads from the environment it keeps.
namespace CASE { using BbOverlay::TextArea; }
#define BbOverlay CASE
#define steady_clock RefClock
#define asm(...)
#define runtime_restart ref_overlay_restarted
#define ImGui_ImplVulkan_LoadFunctions(...) (void)0
#define ImGui_ImplVulkan_Init(...) true
#define ImGui_ImplVulkan_NewFrame() (void)0
#define ImGui_ImplVulkan_RenderDrawData(...) (void)0
#define BeginItemTooltip SeenBeginItemTooltip
#define Button SeenButton
#define SmallButton SeenSmallButton
#define RadioButton SeenRadioButton
#define Selectable SeenSelectable
#define Checkbox SeenCheckbox
#define SliderInt SeenSliderInt
#define SliderFloat SeenSliderFloat
#define BeginCombo SeenBeginCombo
#include "bbport_overlay.cpp"
#undef BeginItemTooltip
#undef Button
#undef SmallButton
#undef RadioButton
#undef Selectable
#undef Checkbox
#undef SliderInt
#undef SliderFloat
#undef BeginCombo
#undef BbOverlay
#undef steady_clock
#undef asm
#undef runtime_restart
#undef ImGui_ImplVulkan_LoadFunctions
#undef ImGui_ImplVulkan_Init
#undef ImGui_ImplVulkan_NewFrame
#undef ImGui_ImplVulkan_RenderDrawData

namespace CASE {
static u64 Door(u32 what, u64 a, u64 b, u64 c) {
    const auto text = [](u64 at) { return reinterpret_cast<const char *>(at); };
    const auto numbers = reinterpret_cast<const u64 *>(a);
    switch (what) {
    case 0: {
        alignas(64) static char zeros[sizeof(Vulkan::Instance)];
        const auto &instance = reinterpret_cast<const Vulkan::Instance &>(zeros);
        strcpy(const_cast<char *>(instance.GetModelName().data()), text(a));
        Init(instance, vk::Format::eB8G8R8A8Unorm, 3);
        return u64(ImGui::GetMainViewport());
    }
    case 1: return HandleEvent(*reinterpret_cast<const SDL_Event *>(a));
    case 2: seen_items.clear(); Render({}, {}, {u32(a), u32(b)}); return 0;
    case 3: SetTextEntry(c, text(a), text(b)); return 0;
    case 4: return CASE::TextEntryArea(*reinterpret_cast<TextArea *>(a));
    case 5: Warn(text(a), text(b), std::bit_cast<float>(u32(c))); return 0;
    case 6: TrophyUnlocked(int(a)); return 0;
    case 7: SetVramUsage(numbers[0], numbers[1], numbers[2], numbers[3], numbers[4]); return 0;
    case 8: NotePresent(); return 0;
    case 9: return Visible();
    case 10: return CapturesInput();
    case 11: UpdateTextInput(reinterpret_cast<SDL_Window *>(a)); return 0;
    case 12: // what the samplers would have found
        Load().cpu = std::bit_cast<float>(u32(a));
        Load().gpu = std::bit_cast<float>(u32(b));
        Load().ram = c;
        Load().ram_free = c * 3;
        return 0;
    case 13: ImGui::DestroyContext(); return 0;
    case 14: return u64(&ImGui::GetIO());
    case 15: return u64(CpuName().c_str());
    case 16: return u64(s64(QueryGpuLoad()));
    case 17: return Load().ram;
    case 18: return u64(s64(Load().cpu));
    case 19: { // the chime, as it is when a trophy has shown with sound
        PlayTrophySound();
        return 0;
    }
    }
    return 0;
}
} // namespace CASE
#undef CASE
