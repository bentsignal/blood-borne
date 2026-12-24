// Dear ImGui (third_party/imgui, MIT) for Blood: the library has only a C++ interface, so these are its functions as plain
// ones, for gpu/overlay_ui.blood, and nothing else. Its Vulkan backend and the font are here, too. A text comes with its
// length.
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_vulkan.h"

// DejaVu Sans (third_party/fonts, Bitstream Vera's licence).
asm(".section .rdata,\"dr\"\n"
    ".balign 16\n"
    "bb_font_ttf:\n"
    ".incbin \"" BB_FONT_PATH "\"\n"
    "bb_font_ttf_end:\n"
    ".text\n");
extern "C" const unsigned char bb_font_ttf[];
extern "C" const unsigned char bb_font_ttf_end[];

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using S = const char *;
/// A label, which ImGui wants with an end. None is near this long.
struct Label {
    char text[512];
    Label(S s, u64 n) { n = std::min<u64>(n, sizeof(text) - 1); memcpy(text, s, n); text[n] = 0; }
    operator S() const { return text; }
};
static u64 Two(ImVec2 v) { return std::bit_cast<u64>(v); }

// Numbers that gpu/overlay*.blood has written out.
static_assert(ImGuiWindowFlags_NoCollapse == 0x20 && (ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
    ImGuiWindowFlags_NoFocusOnAppearing) == 0x3122b && ImGuiWindowFlags_AlwaysAutoResize == 0x40 && ImGuiWindowFlags_NoSavedSettings == 0x100 &&
    ImGuiWindowFlags_NoTitleBar == 1 && ImGuiCond_Always == 1 && ImGuiCond_Appearing == 8);
static_assert(ImGuiCol_Text == 0 && ImGuiCol_WindowBg == 2 && ImGuiCol_Border == 5 && ImGuiCol_PlotHistogram == 44 && ImGuiStyleVar_Alpha == 0 &&
    ImGuiStyleVar_WindowPadding == 2 && ImGuiStyleVar_WindowRounding == 3 && ImGuiStyleVar_WindowBorderSize == 4);
static_assert(ImGuiTableFlags_SizingStretchProp == 0x6000 && ImGuiTableColumnFlags_WidthStretch == 8 && ImGuiTableBgTarget_RowBg0 == 1 &&
    ImGuiHoveredFlags_DelayNormal == 0x10000 && ImDrawFlags_RoundCornersBottom == 0xc0 && ImTextureStatus_OK == 0 &&
    offsetof(ImTextureData, Status) == 4);
static_assert((ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad) == 3 && ImGuiBackendFlags_HasGamepad == 1);
static_assert(ImGuiKey_Tab == 512 && ImGuiKey_End == 520 && ImGuiKey_Delete == 522 && ImGuiKey_Escape == 526 && ImGuiKey_RightAlt == 533 &&
    ImGuiKey_KeypadEnter == 627 && ImGuiKey_GamepadStart == 632 && ImGuiKey_GamepadR1 == 643 && ImGuiMod_Ctrl == 0x1000 &&
    ImGuiMod_Shift == 0x2000 && ImGuiMod_Alt == 0x4000);

extern "C" {
// The context, its font and its Vulkan backend.
void bb_gpu_ui_new() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
}
void bb_gpu_ui_end() { ImGui::DestroyContext(); }
void *bb_gpu_ui_io() { return &ImGui::GetIO(); }
void *bb_gpu_ui_style() { return &ImGui::GetStyle(); }
void *bb_gpu_ui_viewport() { return ImGui::GetMainViewport(); }
void bb_gpu_ui_scale_style(float by) { ImGui::GetStyle().ScaleAllSizes(by); }

/// Adds the letters of a text to those that the font shows; a text of 0 begins with the Latin and Cyrillic ones.
static ImFontGlyphRangesBuilder *letters;
static ImVector<ImWchar> glyphs;
void bb_gpu_ui_glyphs(S s, u64 n) {
    if (!s) {
        delete letters;
        letters = new ImFontGlyphRangesBuilder;
        letters->AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
        letters->AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesCyrillic());
    } else if (n) {
        letters->AddText(s, s + n);
    }
}
void bb_gpu_ui_font() {
    glyphs.clear();
    letters->BuildRanges(&glyphs);
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;
    ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(bb_font_ttf), int(bb_font_ttf_end - bb_font_ttf), 18.0f,
                                               &config, glyphs.Data);
}
/// Merges a font file behind it; `all`: with every letter it has.
int bb_gpu_ui_font_file(S path, u64 n, int all) {
    ImFontConfig merge;
    merge.MergeMode = true;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(std::string(path, n).c_str(), 18.0f, &merge, all ? nullptr : glyphs.Data) != nullptr;
}

/// The font's file as it is here, for stb_truetype.
const unsigned char *bb_gpu_ui_font_data() { return bb_font_ttf; }

int bb_gpu_ui_vulkan_new(PFN_vkGetInstanceProcAddr get, u32 api, VkInstance instance, VkPhysicalDevice physical, VkDevice device, u32 family,
                         VkQueue queue, u32 format, u32 images) {
    struct Loader { PFN_vkGetInstanceProcAddr get; VkInstance instance; } loader{get, instance};
    ImGui_ImplVulkan_LoadFunctions(api, [](const char *name, void *user) {
        const auto *from = static_cast<const Loader *>(user);
        return from->get(from->instance, name);
    }, &loader);
    const VkFormat color = VkFormat(format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = api;
    info.Instance = instance;
    info.PhysicalDevice = physical;
    info.Device = device;
    info.QueueFamily = family;
    info.Queue = queue;
    info.DescriptorPoolSize = 16;
    info.MinImageCount = info.ImageCount = std::max(images, 2u);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                         .colorAttachmentCount = 1, .pColorAttachmentFormats = &color};
    return ImGui_ImplVulkan_Init(&info);
}
void bb_gpu_ui_vulkan_frame() { ImGui_ImplVulkan_NewFrame(); }
/// Submits new letters of the font to the graphics queue at once: nobody else may use it meanwhile.
void bb_gpu_ui_vulkan_draw(VkCommandBuffer commands) { ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commands); }
void bb_gpu_ui_frame() { ImGui::NewFrame(); }
void bb_gpu_ui_render() { ImGui::Render(); }

// Input.
void bb_gpu_ui_key(int key, int down) { ImGui::GetIO().AddKeyEvent(ImGuiKey(key), down); }
void bb_gpu_ui_typed(S text) { ImGui::GetIO().AddInputCharactersUTF8(text); }
void bb_gpu_ui_mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }
void bb_gpu_ui_click(int button, int down) { ImGui::GetIO().AddMouseButtonEvent(button, down); }
void bb_gpu_ui_wheel(float x, float y) { ImGui::GetIO().AddMouseWheelEvent(x, y); }

// Windows, popups and tables.
void bb_gpu_ui_next_place(float x, float y, int when, float px, float py) { ImGui::SetNextWindowPos({x, y}, when, {px, py}); }
void bb_gpu_ui_next_size(float w, float h, int when) { ImGui::SetNextWindowSize({w, h}, when); }
void bb_gpu_ui_next_limits(float w, float h, float most_w, float most_h) { ImGui::SetNextWindowSizeConstraints({w, h}, {most_w, most_h}); }
void bb_gpu_ui_next_alpha(float alpha) { ImGui::SetNextWindowBgAlpha(alpha); }
/// `open`: 1, and 0 once the cross is pressed; 2 is a window without one.
int bb_gpu_ui_begin(S s, u64 n, u8 *open, int flags) {
    if (*open == 2) return ImGui::Begin(Label(s, n), nullptr, flags);
    bool stays = true;
    const bool shown = ImGui::Begin(Label(s, n), &stays, flags);
    *open = stays;
    return shown;
}
void bb_gpu_ui_close() { ImGui::End(); }
void bb_gpu_ui_font_scale(float scale) { ImGui::SetWindowFontScale(scale); }
int bb_gpu_ui_combo(S s, u64 n, S shown, u64 shown_n) { return ImGui::BeginCombo(Label(s, n), Label(shown, shown_n)); }
void bb_gpu_ui_combo_end() { ImGui::EndCombo(); }
void bb_gpu_ui_popup_open(S s, u64 n) { ImGui::OpenPopup(Label(s, n)); }
int bb_gpu_ui_popup(S s, u64 n, int flags) { return ImGui::BeginPopupModal(Label(s, n), nullptr, flags); }
void bb_gpu_ui_popup_close() { ImGui::CloseCurrentPopup(); }
void bb_gpu_ui_popup_end() { ImGui::EndPopup(); }
int bb_gpu_ui_table(S s, u64 n, int columns, int flags) { return ImGui::BeginTable(Label(s, n), columns, flags); }
void bb_gpu_ui_table_column(S s, u64 n, int flags, float weight) { ImGui::TableSetupColumn(Label(s, n), flags, weight); }
void bb_gpu_ui_table_row() { ImGui::TableNextRow(); }
void bb_gpu_ui_table_at(int column) { ImGui::TableSetColumnIndex(column); }
void bb_gpu_ui_table_color(int target, u32 color) { ImGui::TableSetBgColor(target, color); }
void bb_gpu_ui_table_end() { ImGui::EndTable(); }
int bb_gpu_ui_tooltip(int item) { return item ? ImGui::BeginItemTooltip() : ImGui::BeginTooltip(); }
void bb_gpu_ui_tooltip_end() { ImGui::EndTooltip(); }

// Texts.
void bb_gpu_ui_text(S s, u64 n) { ImGui::TextUnformatted(s, s + n); }
void bb_gpu_ui_text_dim(S s, u64 n) { ImGui::TextDisabled("%.*s", int(n), s); }
void bb_gpu_ui_text_wrapped(S s, u64 n) { ImGui::TextWrapped("%.*s", int(n), s); }
void bb_gpu_ui_text_colored(float r, float g, float b, S s, u64 n) { ImGui::TextColored({r, g, b, 1.0f}, "%.*s", int(n), s); }
void bb_gpu_ui_heading(S s, u64 n) { ImGui::SeparatorText(Label(s, n)); }
void bb_gpu_ui_wrap(float at) { ImGui::PushTextWrapPos(at); }
void bb_gpu_ui_wrap_end() { ImGui::PopTextWrapPos(); }
u64 bb_gpu_ui_text_size(S s, u64 n) { return Two(ImGui::CalcTextSize(s, s + n)); }
float bb_gpu_ui_font_size() { return ImGui::GetFontSize(); }
/// The middle of the capital letters of the font as it is set now, from the top of its line, and their height (the font's 'H').
u64 bb_gpu_ui_capitals() {
    ImFontBaked *baked = ImGui::GetFontBaked();
    const ImFontGlyph *capital = baked ? baked->FindGlyphNoFallback('H') : nullptr;
    const float unit = baked && baked->Size > 0.0f ? ImGui::GetFontSize() / baked->Size : 1.0f;
    const float line = ImGui::GetTextLineHeight();
    const float top = capital ? capital->Y0 * unit : line * 0.25f, bottom = capital ? capital->Y1 * unit : line * 0.75f;
    return Two({(top + bottom) * 0.5f, bottom - top});
}

// Widgets. What they return is whether the player changed or pressed them.
int bb_gpu_ui_checkbox(S s, u64 n, bool *v) { return ImGui::Checkbox(Label(s, n), v); }
int bb_gpu_ui_slider(S s, u64 n, float *v, float lo, float hi) { return ImGui::SliderFloat(Label(s, n), v, lo, hi, "%.2f"); }
int bb_gpu_ui_slider_int(S s, u64 n, int *v, int lo, int hi, S format, u64 format_n) {
    return ImGui::SliderInt(Label(s, n), v, lo, hi, Label(format, format_n));
}
int bb_gpu_ui_button(S s, u64 n) { return ImGui::Button(Label(s, n)); }
int bb_gpu_ui_small_button(S s, u64 n) { return ImGui::SmallButton(Label(s, n)); }
int bb_gpu_ui_radio(S s, u64 n, int on) { return ImGui::RadioButton(Label(s, n), on != 0); }
int bb_gpu_ui_selectable(S s, u64 n, int on) { return ImGui::Selectable(Label(s, n), on != 0); }
void bb_gpu_ui_bar(float fraction, float w, float h) { ImGui::ProgressBar(fraction, {w, h}, ""); }
void bb_gpu_ui_disable(int on) { ImGui::BeginDisabled(on != 0); }
void bb_gpu_ui_disable_end() { ImGui::EndDisabled(); }
void bb_gpu_ui_id(S s, u64 n) { ImGui::PushID(s, s + n); }
void bb_gpu_ui_id_end() { ImGui::PopID(); }
int bb_gpu_ui_hovered(int flags) { return ImGui::IsItemHovered(flags); }
int bb_gpu_ui_focused() { return ImGui::IsItemFocused(); }

// Places.
void bb_gpu_ui_same_line(float at, float gap) { ImGui::SameLine(at, gap); }
void bb_gpu_ui_spacing() { ImGui::Spacing(); }
void bb_gpu_ui_separator() { ImGui::Separator(); }
void bb_gpu_ui_dummy(float w, float h) { ImGui::Dummy({w, h}); }
void bb_gpu_ui_group() { ImGui::BeginGroup(); }
void bb_gpu_ui_group_end() { ImGui::EndGroup(); }
u64 bb_gpu_ui_at() { return Two(ImGui::GetCursorScreenPos()); }
void bb_gpu_ui_go(float x, float y) { ImGui::SetCursorScreenPos({x, y}); }
void bb_gpu_ui_go_down(float by) { ImGui::SetCursorPosY(ImGui::GetCursorPosY() + by); }
u64 bb_gpu_ui_item(int end) { return Two(end ? ImGui::GetItemRectMax() : ImGui::GetItemRectMin()); }

// The style for what follows.
void bb_gpu_ui_color(int what, float r, float g, float b, float a) { ImGui::PushStyleColor(what, {r, g, b, a}); }
void bb_gpu_ui_color_end(int n) { ImGui::PopStyleColor(n); }
void bb_gpu_ui_style_one(int what, float v) { ImGui::PushStyleVar(what, v); }
void bb_gpu_ui_style_two(int what, float x, float y) { ImGui::PushStyleVar(what, ImVec2(x, y)); }
void bb_gpu_ui_style_end(int n) { ImGui::PopStyleVar(n); }
/// A color as shapes take it; `styled` with the window's alpha.
u32 bb_gpu_ui_paint(float r, float g, float b, float a, int styled) {
    return styled ? ImGui::GetColorU32({r, g, b, a}) : ImGui::ColorConvertFloat4ToU32({r, g, b, a});
}

// Shapes in the window.
void bb_gpu_ui_rect(float x, float y, float x1, float y1, u32 color, float rounding, int corners) {
    ImGui::GetWindowDrawList()->AddRectFilled({x, y}, {x1, y1}, color, rounding, corners);
}
void bb_gpu_ui_line(float x, float y, float x1, float y1, u32 color, float thick) {
    ImGui::GetWindowDrawList()->AddLine({x, y}, {x1, y1}, color, thick);
}
void bb_gpu_ui_letters(float x, float y, u32 color, S s, u64 n) { ImGui::GetWindowDrawList()->AddText({x, y}, color, s, s + n); }
/// `n` points of a curve: the area under each down to `bottom`, then the line and a dot at its end.
void bb_gpu_ui_curve(const ImVec2 *points, int n, float step, float bottom, u32 top_color, u32 bottom_color, u32 color, float thick, float dot) {
    ImDrawList *draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < n; ++i) {
        draw->AddRectFilledMultiColor({points[i].x - step, points[i].y}, {points[i].x, bottom}, top_color, top_color, bottom_color, bottom_color);
    }
    draw->AddPolyline(points, n, color, ImDrawFlags_None, thick);
    draw->AddCircleFilled(points[n - 1], dot, color);
}
void bb_gpu_ui_arc(float x, float y, float radius, float from, float to, u32 color, float thick) {
    ImDrawList *draw = ImGui::GetWindowDrawList();
    draw->PathArcTo({x, y}, radius, from, to, 12);
    draw->PathStroke(color, ImDrawFlags_None, thick);
}

// Pictures: the backend makes them with the frame's draw data.
void *bb_gpu_ui_picture(const void *rgba, int size) {
    ImTextureData *picture = IM_NEW(ImTextureData)();
    picture->Create(ImTextureFormat_RGBA32, size, size);
    memcpy(picture->GetPixels(), rgba, u64(size) * size * 4);
    picture->UseColors = true;
    ImGui::RegisterUserTexture(picture);
    return picture;
}
int bb_gpu_ui_picture_ready(const ImTextureData *picture) { return picture->Status == ImTextureStatus_OK; }
void bb_gpu_ui_picture_draw(ImTextureData *picture, float x, float y, float size, u32 color, float rounding) {
    ImGui::GetWindowDrawList()->AddImageRounded(picture->GetTexRef(), {x, y}, {x + size, y + size}, {0.0f, 0.0f}, {1.0f, 1.0f}, color, rounding);
}
}
