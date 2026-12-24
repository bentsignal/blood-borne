// Doors for gpu_tests/settings.blood.
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <new>
#include <windows.h>
#include "common/types.h"
#include "bbport_settings.h"
#define REF extern "C" __declspec(dllexport)
using namespace BbSettings;

// What gpu/settings.blood numbers so, asked of the original.
REF u64 ref_settings(u32 what, int i, u64 a, u64 b) {
    const auto text = [](u64 at) { return reinterpret_cast<const char *>(at); };
    switch (what) {
    case 0: Load(); return 0;
    case 1: Save(); return 0;
    case 2: ConfigureUpscalerSupport(i, a, text(b)); return 0;
    case 3: ConfigureFsr412Replay(i, text(a)); return 0;
    case 4: SelectUpscaler(i); return 0;
    case 5: UpscalerFailure(i); return 0;
    case 6: ConfigureFg401Support(a, text(b), i); return 0;
    case 7: SelectFrameGen(i); return 0;
    case 8: FrameGenFailure(i, text(a)); return 0;
    case 9: ConfigureDlssSupport(i, text(a)); return 0;
    case 10: return FixedRenderSession();
    case 11: return u64(RenderPreset());
    case 12: return ResolutionNeedsRestart();
    case 13: return FsrSettingsNeedRestart();
    case 14: return u64(PresetName(i));
    case 15: return u64(UpscalerName(i));
    case 16: return u64(FrameGenName(i));
    case 17: return u64(&Get());
    }
    return 0;
}
REF float ref_preset_scale(int preset) { return PresetScale(preset); }
// The values as C++ makes them, padding zero as in the original's static one.
REF void ref_settings_fresh(void *at) { memset(at, 0, sizeof(Values)); new (at) Values; }

// Sends what both sides print to the end of a file, or back where it went.
REF void ref_print_to(const wchar_t *path) {
    static const int kept = _dup(1);
    fflush(stdout);
    const int fd = path ? _wopen(path, _O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY, 0600) : kept;
    _dup2(fd, 1);
    if (path) { _close(fd); _lseeki64(1, 0, SEEK_END); }
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
}
