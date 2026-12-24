// The original's snapshots of the threads, its log of writes and its check of command buffers.
#include "../bbgpu.h"
#include "bbport_command_buffers.h"
#include "bbport_hang.h"
#include "bbport_hang_snapshot.h"
#include "bbport_process_memory.h"
#include "bbport_write_log.h"
#include "common/types.h"
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#define REF extern "C" __declspec(dllexport)
REF u64 ref_hang_threads(u64 image, u64 size, char *out, u64 room) {
    const std::string text = BbHangSnapshot::Taker{image, size}.Take();
    const u64 n = std::min<u64>(room, text.size());
    std::memcpy(out, text.data(), n);
    return n;
}
REF u64 ref_hang_after_call(u64 at) { return BbHangSnapshot::AfterCall(at); }
REF u64 ref_hang_next_file(s32 last, s32 kept) { return u32(BbHang::NextSnapshotFile(last, kept, 9)); }
REF void ref_hang_flip() { BbHang::OnFlip(); }
REF void ref_process_memory(BbProcessMemory::Usage *out) { *out = BbProcessMemory::Get(); }
REF void ref_write_note(u32 mode, u64 at, const void *data, u64 size, u32 source) {
    if (mode == 1) BbWriteLog::Note(at, data, size, BbWriteLog::Source(source)); else BbWriteLog::NoteIntent(at, data, size, BbWriteLog::Source(source));
}
REF void ref_write_dump(void *info) { bbgpu_dump_guest_writes(info); }
REF void ref_dcb_compare(const u32 *copy, u64 words, const u32 *now, u64 now_words, u32 start) {
    BbCommandBufferCopy snapshot({copy, words}, {});
    snapshot.queued_ahead = 3;
    BbDcbCompare(snapshot, {now, now_words}, start ? "start" : "end");
}
REF int ref_putenv(const char *line) { return _putenv(line); }

// What each side prints, in a file of its own: C++ writes to the C runtime's 1 and 2, Blood to Windows' handles.
static int kept_out = -1, kept_err = -1;
static HANDLE kept_blood[2];
REF int ref_capture(const char *mine, const char *blood) {
    std::fflush(stdout);
    kept_blood[0] = GetStdHandle(STD_OUTPUT_HANDLE);
    kept_blood[1] = GetStdHandle(STD_ERROR_HANDLE);
    kept_out = _dup(1);
    kept_err = _dup(2);
    const int file = _open(mine, _O_CREAT | _O_TRUNC | _O_WRONLY | _O_APPEND | _O_BINARY, _S_IREAD | _S_IWRITE);
    const HANDLE theirs = CreateFileA(blood, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file < 0 || theirs == INVALID_HANDLE_VALUE) return 0;
    if (_dup2(file, 1) || _dup2(file, 2)) return 0;
    _close(file);
    SetStdHandle(STD_OUTPUT_HANDLE, theirs);
    SetStdHandle(STD_ERROR_HANDLE, theirs);
    return 1;
}
REF void ref_release() {
    std::fflush(stdout);
    CloseHandle(GetStdHandle(STD_OUTPUT_HANDLE));
    if (kept_out >= 0) _dup2(kept_out, 1), _close(kept_out); else _close(1);
    if (kept_err >= 0) _dup2(kept_err, 2), _close(kept_err); else _close(2);
    // Windows' handles were those of 1 and 2, which are others now.
    SetStdHandle(STD_OUTPUT_HANDLE, kept_out >= 0 ? HANDLE(_get_osfhandle(1)) : kept_blood[0]);
    SetStdHandle(STD_ERROR_HANDLE, kept_err >= 0 ? HANDLE(_get_osfhandle(2)) : kept_blood[1]);
}
REF u64 ref_file(const char *path, char *out, u64 room) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return 0;
    const u64 n = std::fread(out, 1, room, f);
    std::fclose(f);
    return n;
}
REF void ref_hang_image(unsigned char *image, u64 size) { bbgpu_hang_set_image(image, size); }
