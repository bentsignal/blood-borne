// The original's door for net_tests/game.blood.
#include "ref.h"
#include "common/elf_info.h"
#include <cstdio>
#include <fcntl.h>
#include <io.h>
extern "C" void bbnet_configure(const char *app0, const char *serial, const char *title, const char *app_ver);
/// Reads npbind.dat below `app0`. What it prints goes to `said`. Returns how many ids there are.
REF u32 ref_game(const char *app0, const char *serial, const char *title, char *said, u32 room) {
    std::memset(said, 0, room);
    std::fflush(stdout);
    const int before = _dup(1);
    std::FILE *file = std::tmpfile();
    if (before < 0 || !file) return ~0u;
    _dup2(_fileno(file), 1);
    bbnet_configure(app0, serial, title, "01.09");
    std::fflush(stdout);
    _dup2(before, 1);
    _close(before);
    std::fseek(file, 0, SEEK_SET);
    std::fread(said, 1, room - 1, file);
    std::fclose(file);
    return u32(Common::ElfInfo::Instance().GetNpCommIds().size());
}
/// The id `i`, or with ~0 the serial, with ~1 the title. Its length.
REF u32 ref_game_text(u32 i, char *to, u32 room) {
    const auto &info = Common::ElfInfo::Instance();
    const std::string s{i == ~0u ? info.GameSerial() : i == ~1u ? info.Title() : std::string_view(info.GetNpCommIds().at(i))};
    std::memcpy(to, s.data(), std::min<size_t>(s.size(), room));
    return u32(s.size());
}
