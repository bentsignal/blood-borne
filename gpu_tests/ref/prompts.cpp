// The original's button prompts for gpu_tests/prompts.blood: its pictures, and the whole of bbport_prompts.cpp again
// with a memory of the test's own. Also pictures made up here that have the hashes of the game's, which are not in
// this repository.
#define XXH_INLINE_ALL
#include <xxhash.h>
#include "../../old/gpu/shim/bbport_prompt_icons.h"
#include "../../old/gpu/shim/bbport_settings.h"
#include "../../old/gpu/shim/core/memory.h"
#define REF extern "C" __declspec(dllexport)
using u32 = uint32_t;
using u64 = uint64_t;

static u64 hole[2], *notes; // nothing is mapped at [0, 1); notes: a count, then the ranges that were invalidated
namespace Core {
struct TestMemory {
    static TestMemory *Instance() { static TestMemory one; return &one; }
    bool IsValidMapping(u64 at, u64 size) { return at + size <= hole[0] || at >= hole[1]; }
    void InvalidateMemory(u64 at, u64 size) { notes[1 + notes[0] * 2] = at; notes[2 + notes[0] * 2] = size; ++notes[0]; }
};
} // namespace Core
#define BbPrompts RefPrompts
#define Memory TestMemory
#define bbgpu_prompts_configure ref_prompts_c_configure
#define bbgpu_prompts_configure_pad ref_prompts_c_configure_pad
#include "../../old/gpu/shim/bbport_prompts.cpp"
#undef Memory
#undef BbPrompts

REF void ref_prompts_memory(u64 from, u64 to, u64 *log) { hole[0] = from; hole[1] = to; notes = log; }
REF void ref_prompts_do(u32 what, const char *const *list, int v) {
    switch (what) {
    case 0: RefPrompts::Configure(list, v); break;
    case 1: RefPrompts::ConfigurePad(list, v); break;
    case 2: RefPrompts::OnInput(RefPrompts::Device(v)); break;
    case 3: RefPrompts::OnControllerConnected(RefPrompts::Device(v)); break;
    case 4: RefPrompts::Apply(); break;
    case 5: BbSettings::Get().button_prompts = v; break;
    }
}
REF void ref_prompts_upload(const u64 *a) { RefPrompts::OnUpload(a[0], a[1], u32(a[2]), u32(a[3]), u32(a[4]), u32(a[5])); }

static BbPromptIcons::Inputs Split(const char *text) {
    BbPromptIcons::Inputs out;
    std::string one;
    for (;; ++text) {
        if (*text && *text != ' ') { one += *text; continue; }
        if (!one.empty()) out.push_back(one);
        one.clear();
        if (!*text) return out;
    }
}
REF u32 ref_prompts_font() { return BbPromptIcons::SetFont(bb_font_ttf); }
REF void ref_prompts_draw(const char *inputs, u8 *pixels) { std::memcpy(pixels, BbPromptIcons::Draw(Split(inputs)).data(), 4096); }
REF u32 ref_prompts_pad(int icon, int pad, u8 *out) {
    BbPromptIcons::Pixels pixels;
    if (!BbPromptIcons::DrawPad(BbPromptIcons::Icon(icon), BbPromptIcons::Pad(pad), pixels)) return 0;
    std::memcpy(out, pixels.data(), 4096);
    return 1;
}
REF void ref_prompts_encode(const u8 *pixels, u8 *out) {
    BbPromptIcons::Pixels p;
    std::memcpy(p.data(), pixels, 4096);
    std::memcpy(out, BbPromptIcons::Encode(p).data(), 1024);
}
REF u64 ref_prompts_area(const u8 *pixels, int w, int h, u8 *out) {
    BbPromptIcons::Pixels p;
    std::memcpy(p.data(), pixels, 4096);
    const auto blocks = BbPromptIcons::RenderIconArea(p, {0, 0, w, h});
    std::memcpy(out, blocks.data(), blocks.size());
    return blocks.size();
}
REF void ref_prompts_label(const char *input, char *out) { std::strcpy(out, BbPromptIcons::KeyLabel(input).c_str()); }
REF u64 ref_prompts_block_at(int bx, int by, int width) { return BbPromptIcons::TiledBlockOffset(bx, by, width); }
REF u64 ref_prompts_hash_of(int id) {
    return id < BbPromptIcons::Count ? BbPromptIcons::PlayStationHash[id] : BbPromptIcons::HudPlayStationHash[id - BbPromptIcons::Count];
}

// Changes a random picture so that its XXH3-64 is `want`. The hash of a long input is an avalanche, which can be
// undone, of its length and four products of two lanes each; the two lanes of the first are free to choose.
static u64 Lane(const u8 *at) { u64 v; std::memcpy(&v, at, 8); return v; }
static void Set(u8 *at, u64 v) { std::memcpy(at, &v, 8); }
static void Accumulate(const u8 *data, size_t size, u64 acc[8]) {
    alignas(64) u64 lanes[8] = XXH3_INIT_ACC;
    const size_t stripes = (size - 1) / 64;
    XXH3_accumulate_scalar(lanes, data, XXH3_kSecret, stripes);
    XXH3_accumulate_512_scalar(lanes, data + size - 64, XXH3_kSecret + 192 - 64 - 7);
    std::memcpy(acc, lanes, 64);
}
REF u32 ref_prompts_forge(u8 *data, u64 size, u64 want) {
    u64 h = want ^ (want >> 32);
    u64 inverse = 1;
    for (int i = 0; i < 6; ++i) inverse *= 2 - 0x165667919E3779F9ull * inverse;
    h *= inverse;
    h ^= h >> 37;
    const u8 *s = XXH3_kSecret, *merge = s + 11;
    // Stripe 0's lane 0 sets lane 1's sum; stripes 1 and 2 set lane 0's, each half of the number, with a product of 0.
    Set(data + 64 + 8, Lane(s + 8 + 8) & 0xffffffff);
    Set(data + 128 + 8, Lane(s + 16 + 8) & ~0xffffffffull);
    u64 acc[8];
    Accumulate(data, size, acc);
    h -= size * XXH_PRIME64_1;
    for (int i = 1; i < 4; ++i) h -= XXH3_mul128_fold64(acc[2 * i] ^ Lane(merge + 16 * i), acc[2 * i + 1] ^ Lane(merge + 16 * i + 8));
    // 1 times what is left.
    Set(data, Lane(data) + (h ^ Lane(merge + 8)) - acc[1]);
    Accumulate(data, size, acc);
    const u64 more = (1 ^ Lane(merge)) - acc[0];
    Set(data + 128 + 8, Lane(data + 128 + 8) | (more & 0xffffffff));
    Set(data + 64 + 8, Lane(data + 64 + 8) + (more & ~0xffffffffull));
    return XXH3_64bits(data, size) == want;
}
