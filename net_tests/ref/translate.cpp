// The original's doors for net_tests/translate.blood.
#include "ref.h"
#include "core/libraries/net/net_log.h"
#include "core/libraries/net/net_translate.h"
using namespace Libraries::Net;
static u64 Give(std::string_view s, char *out, u64 room) {
    const u64 n = s.size() < room ? s.size() : room;
    std::memcpy(out, s.data(), n);
    return n;
}
REF u64 ref_translate_text(u32 which, s64 a, s32 b, char *out, u64 room) {
    switch (which) {
    case 0: return Give(ErrnoName(s32(a)), out, room);
    case 1: return Give(ErrorCodeName(s32(a)), out, room);
    case 2: return Give(FormatSockaddr(reinterpret_cast<const OrbisNetSockaddr *>(a), b), out, room);
    case 3: return Give(SocketTypeName(s32(a)), out, room);
    case 4: return Give(OptionName(s32(a), b), out, room);
    default: return Give(EpollEventsName(u32(a)), out, room);
    }
}
REF s64 ref_translate_number(u32 which, s32 v, s32 w) {
    switch (which) {
    case 0: return ToHostFamily(v).value_or(-1);
    case 1: return ToOrbisFamily(v);
    case 2: return ToOrbisSocketType(v, w != 0);
    case 3: return IsReservedPort(u16(v));
    case 4: return IsReservedP2PVport(u16(v));
    case 5: return DefaultSendBuffer(v);
    case 6: return DefaultReceiveBuffer(v);
    case 7: return s32(ToHostEpollEvents(v));
    case 8: return s32(ToOrbisEpollEvents(v));
    default: return ToOrbisErrno(Host::Error(v));
    }
}
REF u32 ref_translate_kind(s32 family, s32 type, s32 protocol, s32 *out) {
    int e = 0;
    const auto k = ToHostSocketKind(family, type, protocol, &e);
    if (!k) return e;
    out[0] = k->family, out[1] = k->type, out[2] = k->protocol, out[3] = k->p2p;
    return 0;
}
REF s32 ref_translate_to_host(const OrbisNetSockaddr *at, u32 n, sockaddr_storage *out) {
    socklen_t length = 0;
    const int e = ToHostSockaddr(at, n, out, &length);
    return e ? -e : length;
}
REF void ref_translate_from_host(const sockaddr *at, s32 n, OrbisNetSockaddr *out, u32 *length) { ToOrbisSockaddr(at, n, out, length); }
REF u64 ref_translate_to_peer(const OrbisNetSockaddr *at, u32 n, u32 stream, sockaddr_storage *out) {
    P2P::Endpoint e;
    u16 port = 0;
    if (const int bad = ToP2PAddress(at, n, stream ? P2PKind::Stream : P2PKind::Datagram, &e, &port)) return u64(bad) << 32;
    *out = e.addr;
    return port;
}
REF void ref_translate_from_peer(const sockaddr_storage *at, u32 port, u32 stream, OrbisNetSockaddr *out, u32 *length) {
    P2P::Endpoint e;
    e.addr = *at;
    ToOrbisP2PAddress(e, u16(port), stream ? P2PKind::Stream : P2PKind::Datagram, out, length);
}
REF u64 ref_translate_flags(u32 flags, u32 *out) {
    const auto f = ToHostMsgFlags(flags);
    out[0] = f.host, out[1] = f.unsupported;
    return f.dontwait | f.peek << 1 | f.peeklen << 2 | f.waitall << 3 | f.crypto << 4 | f.signature << 5;
}
REF u64 ref_translate_option(s32 level, s32 name, s32 *out) {
    const auto o = ToHostOption(level, name);
    if (!o) return 0;
    out[0] = o->level;
    return u64(u32(o->name)) << 32 | (u32(o->value) + 1);
}
// Which function fails, and where; the caller tells Blood the same.
REF u64 ref_translate_fail(int e, u32 which, char *function, char *file) {
    static std::source_location at;
    if (which < 2) { at = std::source_location::current(); } else { at = [] { return std::source_location::current(); }(); }
    if (which == 1) { struct L { static std::source_location sceNetThingImpl() { return std::source_location::current(); } }; at = L::sceNetThingImpl(); }
    std::strcpy(function, at.function_name());
    std::strcpy(file, at.file_name());
    LogFailure(e, at);
    return at.line();
}
REF void ref_translate_traffic(s32 s, u32 what, s64 bytes, const OrbisNetSockaddr *at, u32 n) {
    if (what < 2) CountTraffic(s, what == 1, bytes);
    else if (what < 4) NoteP2PPeer(s, what == 3, at, n);
    else LogSocketClosed(s);
}
