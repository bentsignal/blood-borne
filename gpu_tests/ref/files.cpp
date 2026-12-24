// Doors for gpu_tests/files.blood.
#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/path_util.h"
#include "common/thread.h"
#include "video_core/cache_storage.h"
#define REF extern "C" __declspec(dllexport)
using namespace Storage;
using namespace Common;
static DataBase *db;
namespace Core {
// A friend of ElfInfo.
class Emulator { public: static void Serial(const char *s) { auto &e = Common::ElfInfo::Instance(); e.initialized = true; e.game_serial = s; } };
} // namespace Core
// 0 open, 1 close, 2 clear
REF void ref_cache(u32 what, const char *dir) {
    // The original takes what getenv gives for UTF-8.
    if (what == 0) { Core::Emulator::Serial("CUSA00900"); _putenv_s("BB_CACHE_DIR", dir); db = new DataBase; db->Open(); }
    if (what == 1) { db->Close(); delete db; }
    if (what == 2) db->Clear();
}
REF u32 ref_cache_save(u32 kind, const char *name, const u8 *data, u64 bytes, u32 words) {
    if (words) return db->Save(BlobType(kind), name, std::vector<u32>((const u32 *)data, (const u32 *)(data + bytes)));
    return db->Save(BlobType(kind), name, std::vector<u8>(data, data + bytes));
}
REF u64 ref_cache_load(u32 kind, const char *name, u8 *to, u64 room, u32 words) {
    std::vector<u8> b; std::vector<u32> w;
    words ? db->Load(BlobType(kind), name, w) : db->Load(BlobType(kind), name, b);
    const u64 n = words ? w.size() * 4 : b.size();
    if (n && n <= room) memcpy(to, words ? (void *)w.data() : b.data(), n);
    return n;
}
// The blobs one after the other, each behind its length.
REF u64 ref_cache_each(u32 kind, u8 *to, u64 room) {
    u64 at = 0;
    db->ForEachBlob(BlobType(kind), [&](std::vector<u8> &&d) {
        if (at + 8 + d.size() > room) return;
        const u64 n = d.size(); memcpy(to + at, &n, 8); memcpy(to + at + 8, d.data(), n); at += 8 + n;
    });
    return at;
}
REF const wchar_t *ref_cache_driver() { static std::wstring s; s = db->DriverCachePath().wstring(); return s.c_str(); }
REF const wchar_t *ref_user_path(u32 which) { return FS::GetUserPath(FS::PathType(which)).c_str(); }
REF u64 ref_stream(const wchar_t *path, u32 mode, u32 text, u32 share, u64 *size) {
    FS::IOFile f{std::filesystem::path{path}, FS::FileAccessMode(mode), FS::FileType(text), FS::FileShareFlag(share)};
    *size = f.GetSize(); return f.IsOpen();
}
REF void ref_sleep_until(s64 at) { PreciseSleepUntil(std::chrono::steady_clock::time_point{std::chrono::nanoseconds{at}}); }
REF s64 ref_clock() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
REF void ref_timer(u32 what, AccurateTimer *t) { what ? t->End() : t->Start(); }
REF void ref_thread_name(const char *name) { SetCurrentThreadName(name); }
REF void ref_thread_priority(u32 p) { SetCurrentThreadPriority(ThreadPriority(p)); }
REF void ref_set_env(const char *name, const char *value) { _putenv_s(name, value); }
