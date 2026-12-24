// The original's door for net_tests/messages.blood.
#include "ref.h"
#include "message_list.h"
#include "shadnet.pb.h"
#include <absl/log/globals.h>
template <class M> static s64 recode(const u8 *b, u64 n, u8 *to, u64 room) {
    M m;
    if (!m.ParseFromArray(b, int(n))) return -1;
    const auto s = m.SerializeAsString();
    if (s.size() <= room) memcpy(to, s.data(), s.size());
    return s64(s.size());
}
// Protobuf says on stderr what it refuses.
REF void ref_messages_quiet() { absl::SetMinLogLevel(absl::LogSeverityAtLeast::kInfinity); }
/// Reads a message and writes it again; its length, or -1 if it is refused.
REF s64 ref_message(u32 which, const u8 *b, u64 n, u8 *to, u64 room) {
    switch (which) {
#define X(i, name) case i: return recode<shadnet::name>(b, n, to, room);
        MESSAGES(X)
    }
    return -2;
}
// Sets it for the C library and for Windows.
REF void ref_set_env(const char *name, const char *value) { _putenv_s(name, value); }
