// The original's door for net_tests/stream.blood.
#include "ref.h"
#include "core/net/p2p_tcp.h"
using namespace Core::Net::P2P;
static Clock::time_point At(s64 ns) { return Clock::time_point{Clock::duration{ns}}; }
static PseudoHeader Of(u64 addresses) {
    PseudoHeader p;
    memcpy(p.local.data(), &addresses, 4);
    memcpy(p.remote.data(), reinterpret_cast<u8 *>(&addresses) + 4, 4);
    return p;
}
REF void *ref_stream_new(u64 addresses, u32 ports, u32 first, void (*emit)(u64, const u8 *, u64), u64 owner) {
    return new TcpConnection({}, Of(addresses), u16(ports), u16(ports >> 16), first, [=](std::span<const u8> s) { emit(owner, s.data(), s.size()); });
}
REF void ref_stream_free(TcpConnection *c) { delete c; }
REF void ref_stream_do(TcpConnection *c, u32 what, s64 now) {
    switch (what) {
    case 0: return c->Connect(At(now));
    case 1: return c->OnTimer(At(now));
    case 2: return c->Shutdown(At(now));
    case 3: return c->Close(At(now));
    default: return c->Abort();
    }
}
REF u64 ref_stream_segment(TcpConnection *c, const u8 *at, u64 n, u32 accept, s64 now) {
    const auto s = ParseTcpSegment({at, n});
    if (s) accept ? c->AcceptSyn(*s, At(now)) : c->OnSegment(*s, At(now));
    return s.has_value();
}
REF u64 ref_stream_move(TcpConnection *c, u32 what, u8 *at, u64 n, s64 now) {
    const auto r = what == 0 ? c->Send({at, n}, At(now)) : c->Recv({at, n}, what == 2, At(now));
    return u32(r.bytes) | u64(u32(r.error)) << 32;
}
REF u64 ref_stream_ask(TcpConnection *c, u32 what) {
    if (what == 0) {
        const auto d = c->NextDeadline();
        return d ? d->time_since_epoch().count() : INT64_MAX;
    }
    if (what == 1) return u64(c->State()) | u64((c->Readable() ? 1 : 0) | (c->Writable() ? 2 : 0) | (c->ReceivedFin() ? 4 : 0)) << 16 | u64(u32(c->PendingError())) << 32;
    return u32(c->BytesToRead()) | u64(c->Retransmissions()) << 32;
}
REF u64 ref_stream_refuse(const u8 *at, u64 n, u64 addresses, u8 *to) {
    const auto s = ParseTcpSegment({at, n});
    const auto r = s ? BuildResetFor(Of(addresses), *s) : std::nullopt;
    if (r) memcpy(to, r->data(), r->size());
    return r ? r->size() : 0;
}
