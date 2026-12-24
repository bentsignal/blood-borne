// A stand-in for the game's menu, for gpu_tests/pc_menu.blood: its functions at their places in an image. They write
// down how they are called, and call back as the game does. The original's menu and Blood's get the same one.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <windows.h>
#define REF extern "C" __declspec(dllexport)
#define SYSV __attribute__((sysv_abi))
extern "C" {
void bbgpu_pc_menu_set_image(unsigned char *);
void bbgpu_pc_menu_prepare(unsigned char *);
int bbgpu_pc_menu_add_line(void *);
int bbgpu_pc_menu_hide(void *);
int bbgpu_pc_menu_button_text(void *);
int bbgpu_pc_menu_question(void *);
int bbgpu_pc_menu_yes(void *);
void host_set_restart(void (*)(void));
}
using Byte = unsigned char;
static Byte *image;
static std::string text;
static int live, restarts, line_count;
static void *handlers[8];
static Byte page[0x1000], movie[0x100];
static void *lines_at[32]; // each line's value or switch
static bool is_switch[32];

static uint64_t &At(void *p, size_t at) { return *reinterpret_cast<uint64_t *>(static_cast<Byte *>(p) + at); }
template <typename... A> static void Note(const char *format, A... a) {
    char line[256]; snprintf(line, sizeof(line), format, a...); text += line; text += '\n';
}

// Strings: +8 characters or block, +0x20 capacity, +0x28 allocator.
static SYSV void Free(void *, void *block) { free(block); --live; }
static void *allocator_table[16];
static void *allocator[1] = {allocator_table};
static void MakeString(void *s, int id) {
    memset(s, 0, 0x30);
    const bool heap = id % 3 != 0;
    if (heap) { At(s, 8) = uint64_t(malloc(32)); ++live; }
    At(s, 0x18) = uint64_t(id); At(s, 0x20) = heap ? 15 : 7; At(s, 0x28) = uint64_t(allocator);
}
static SYSV void Text(Byte *out, int fmg, int id) {
    At(out, 0) = uint64_t(fmg) << 32 | uint32_t(id); MakeString(out + 8, id); At(out, 0x38) = 0; out[0x38] = id & 1;
}
static SYSV void *Assign(void *to, void *from, uint64_t position, uint64_t count) {
    Note("assign %llu of %llu at %llu, %llu; to %llu with %d", At(from, 0x18), At(from, 0x20), position, count, At(to, 0x20), At(to, 0x28) == uint64_t(allocator));
    MakeString(to, int(At(from, 0x18))); return to;
}
static SYSV void EndFunction(void *callable, int heap) { Note("end %d %d", heap, At(callable, 0) >= uint64_t(image)); }
static SYSV void *Copy(void *from, void *to) {
    memcpy(to, from, 16); Note("copy, table %llx", At(from, 0) - uint64_t(image)); return to;
}
static SYSV void *AddLine(void *list, Byte *texts, void *function, uint64_t *out) {
    Note("line in %llu, texts %llx %llx, out %llu", uint64_t(list), At(texts, 0), At(texts, 0x40), *out);
    handlers[line_count++ & 7] = reinterpret_cast<void *>(At(reinterpret_cast<void *>(At(function, 0x20)), 8));
    return static_cast<Byte *>(list) + 1;
}
static SYSV void Visible(void *, int v) { Note("  visible %d", v); }
static SYSV void EndValue(void *v, void *, uint64_t n) { Note("  end value %d, %llu", *static_cast<int *>(v) != 0, n); }
static void *child_table[4], *value_table[4];
static void *value[1] = {value_table};
static SYSV void Child(void *out, Byte *parent, const char *name) {
    const bool on_page = parent == page + 0xdf0;
    Note("child %s of %s, %llu", name, on_page ? "the page" : parent == movie ? "the movie" : "?", At(out, 0) | At(out, 0x48));
    At(out, 0) = strcmp(name, "PcTitle_1") ? uint64_t(child_table) : 0;
    At(out, 0x48) = on_page ? 0x40 : 0; At(out, 0x40) = uint64_t(value); At(out, 0x50) = 77;
}
static SYSV void *OnOff(Byte *list) { for (int i = 0; i < 2; ++i) MakeString(list + i * 0x48 + 0x10, 40300 + i); At(list, 0x98) = 2; return list; }
static void NoteLine(const char *kind, void *p, Byte *texts, void *v, bool s) {
    const int line = int(uint32_t(At(texts, 0))) - 119010;
    Note("%s %d on %d, texts %llx %llx", kind, line, p == page, At(texts, 0), At(texts, 0x40));
    lines_at[line & 31] = v; is_switch[line & 31] = s;
}
static SYSV void SwitchLine(void *p, Byte *texts, Byte *v, Byte *list, Byte *first) {
    NoteLine("switch", p, texts, v, true); Note("  is %d, default %d, %llu choices", *v, *first, At(list, 0x98));
}
static SYSV void Append(Byte *list, Byte *entry) {
    uint64_t &n = At(list, 0x908); Byte *to = list + n * 0x48;
    memcpy(to, entry, 0x48); MakeString(to + 0x10, int(At(entry, 0x28))); ++n;
    Note("  choice %d: text %llx, flag %d", *reinterpret_cast<int *>(entry), At(entry, 8), entry[0x40]);
}
static SYSV void ChoiceLine(void *p, Byte *texts, int *v, Byte *list, int *first) {
    NoteLine("choices", p, texts, v, false); Note("  is %d, default %d, %llu choices", *v, *first, At(list, 0x908));
}
static SYSV void *Page(void *a, void *b, const char *name, void *builder, uint64_t adjust, int first) {
    Note("page %llu %llu %s, %llu %d", uint64_t(a), uint64_t(b), name, adjust, first);
    reinterpret_cast<void(SYSV *)(void *, void *)>(builder)(page, movie); return page;
}
static SYSV void *OpenPage(void *out, void *context, void *factory) {
    void *callable = reinterpret_cast<void *>(At(factory, 0x20));
    Note("open %llu, table %llx", uint64_t(context), At(callable, 0) - uint64_t(image));
    void *made = reinterpret_cast<void *(SYSV *)(void *, void *)>(At(callable, 8))((void *)5, (void *)6);
    Note("opened %d", made == page); return out;
}

template <typename F> static void Put(uint32_t at, F *f) {
    Byte *p = image + at; // mov rax, f; jmp rax
    p[0] = 0x48; p[1] = 0xb8; const auto target = reinterpret_cast<uint64_t>(f); memcpy(p + 2, &target, 8); p[10] = 0xff; p[11] = 0xe0;
}
static void Restarted() { ++restarts; }

REF Byte *ref_menu_image() {
    if (image) return image;
    image = static_cast<Byte *>(VirtualAlloc(nullptr, 0x5400000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    Put(0x1AE8CC0, Text); Put(0x26279A0, Assign); Put(0x1B6ED90, Copy); Put(0x1B4E2A0, AddLine); Put(0x1BB4C70, OpenPage);
    Put(0x1B20900, Page); Put(0x1B1C0C0, Append); Put(0x1B29370, ChoiceLine); Put(0x1B2B3B0, OnOff); Put(0x1B2A100, SwitchLine);
    Put(0x1ADB220, Child);
    At(image, 0x533D120 + 0x20) = At(image, 0x5343880 + 0x20) = uint64_t(&EndFunction);
    allocator_table[14] = (void *)&Free; child_table[1] = (void *)&Visible; value_table[3] = (void *)&EndValue;
    host_set_restart(Restarted);
    return image;
}
// 0-4: the original's questions; 5: its start; 6: prepare.
REF int ref_menu_ask(uint32_t what, void *at) {
    switch (what) {
    case 0: return bbgpu_pc_menu_add_line(at);
    case 1: return bbgpu_pc_menu_hide(at);
    case 2: return bbgpu_pc_menu_button_text(at);
    case 3: return bbgpu_pc_menu_question(at);
    case 4: return bbgpu_pc_menu_yes(at);
    case 5: bbgpu_pc_menu_set_image(static_cast<Byte *>(at)); return 0;
    default: bbgpu_pc_menu_prepare(static_cast<Byte *>(at)); return 0;
    }
}
// Of the game: 0 forgets everything; 1 the page; 2 the movie; 3 what to call for a restart; 4 how often; 5 strings
// that nobody freed; 6 what was written down.
REF uint64_t ref_menu_game(uint32_t what) {
    switch (what) {
    case 0: text.clear(); live = restarts = line_count = 0; memset(handlers, 0, sizeof(handlers)); return 0;
    case 1: return uint64_t(page);
    case 2: return uint64_t(movie);
    case 3: return uint64_t(&Restarted);
    case 4: return uint64_t(restarts);
    case 5: return uint64_t(live);
    default: return uint64_t(text.c_str());
    }
}
// The player: chooses System line `line`; then writes a line's value, reads it.
REF uint64_t ref_menu_choose(uint32_t line) {
    return uint64_t(reinterpret_cast<void *(SYSV *)(void *, void *)>(handlers[line])((void *)3, (void *)4));
}
REF void ref_menu_write(uint32_t line, int v) {
    if (is_switch[line]) *static_cast<Byte *>(lines_at[line]) = Byte(v); else *static_cast<int *>(lines_at[line]) = v;
}
REF int ref_menu_read(uint32_t line) { return is_switch[line] ? *static_cast<Byte *>(lines_at[line]) : *static_cast<int *>(lines_at[line]); }
