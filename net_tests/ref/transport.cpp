// The doors for net_tests/transport.blood into the sockets between players, with the signatures of Blood's own.
#include "ref.h"
#include "core/net/p2p_transport.h"
using namespace Core::Net::P2P;
struct Box { std::shared_ptr<DatagramSocket> d; std::shared_ptr<StreamSocket> s; };
struct From { u64 player, port; };
static u64 Player(const Endpoint &e) {
    const auto *in = reinterpret_cast<const sockaddr_in *>(&e.addr);
    return in->sin_addr.s_addr | u64(in->sin_port) << 32;
}
static Endpoint Of(u64 player) {
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = u32(player);
    in.sin_port = u16(player >> 32);
    return Endpoint::FromSockaddr(reinterpret_cast<sockaddr *>(&in), sizeof(in));
}
static Protection Bits(u32 p) { return {(p & 1) != 0, (p & 2) != 0}; }
static u64 Pack(IoResult r) { return u32(r.bytes) | u64(u32(r.error)) << 32; }

REF void *ref_transport_socket(void *at, u32 stream, u32 end) {
    if (end) return delete static_cast<Box *>(at), nullptr;
    auto *t = static_cast<Transport *>(at);
    return stream ? new Box{nullptr, t->CreateStream()} : new Box{t->CreateDatagram(), nullptr};
}
REF const void *ref_transport_ready(Box *b, u32 stream) { return stream ? &b->s->Handles() : &b->d->Handles(); }
REF u32 ref_transport_ask(Box *b, u32 stream, u32 what) {
    const auto bits = [](Protection p) { return u32(p.crypto) | u32(p.signature) << 1; };
    switch (what) {
    case 0: return stream ? b->s->BoundVport() : b->d->BoundVport();
    case 1: return bits(stream ? b->s->GetProtection() : b->d->GetProtection());
    case 2: return stream ? b->s->Events() : b->d->Events();
    case 3: return stream ? b->s->TransportPort() : b->d->TransportPort();
    default: return u32(b->s->ConnectResult());
    }
}
REF u32 ref_transport_do(Box *b, u32 stream, u32 what, u64 player, s32 value) {
    switch (what) {
    case 0: return u32(stream ? b->s->Bind(u16(value)) : b->d->Bind(u16(value)));
    case 1: return u32(stream ? b->s->Connect(Of(player), u16(value)) : b->d->SetPeer(Of(player), u16(value)));
    case 2: return u32(b->s->Listen(value));
    case 3: return u32(b->s->Shutdown(value));
    case 4: return stream ? b->s->SetProtection(Bits(value)) : b->d->SetProtection(Bits(value)), 0;
    default: return stream ? b->s->Close() : b->d->Close(), 0;
    }
}
REF u64 ref_transport_send(Box *b, u32 stream, const u8 *at, u64 n, u64 player, u32 to) {
    if (stream) return Pack(b->s->Send({at, n}));
    const Endpoint e = Of(player);
    return Pack(b->d->SendTo({at, n}, player == ~0ull ? nullptr : &e, u16(to), Bits(to >> 16)));
}
REF u64 ref_transport_take(Box *b, u32 stream, u8 *to, u64 room, u32 peek, From *from) {
    if (stream) return Pack(b->s->Recv({to, room}, peek));
    Endpoint e{};
    u16 port = 0;
    const auto r = b->d->RecvFrom({to, room}, peek, &e, &port);
    *from = {Player(e), port};
    return Pack(r);
}
REF void *ref_transport_accept(Box *b, From *from) {
    Endpoint e{};
    u16 port = 0;
    Error error = Error::Internal;
    auto s = b->s->Accept(&e, &port, &error);
    *from = {s ? Player(e) : u64(error), port};
    return s ? new Box{nullptr, std::move(s)} : nullptr;
}
REF u32 ref_transport_peer(Box *b, u32 stream, From *from) {
    Endpoint e{};
    u16 port = 0;
    const bool there = stream ? b->s->GetPeer(&e, &port) : b->d->GetPeer(&e, &port);
    *from = {Player(e), port};
    return there;
}
