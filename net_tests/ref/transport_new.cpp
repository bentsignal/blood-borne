// The original's transport and the game's ioctl for net_tests/transport.blood. `net_p2p.cpp` is not run: it binds to
// every address, and Windows would ask about the firewall.
#include "ref.h"
#include "core/libraries/net/net_p2p_ioctl.h"
#include "core/net/p2p_codec.h"
#include "core/net/p2p_transport.h"
using namespace Core::Net::P2P;
extern std::shared_ptr<Keyring> keys;
static std::map<Transport *, std::shared_ptr<Transport>> transports;
static Endpoint Of(u64 player) {
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = u32(player);
    in.sin_port = u16(player >> 32);
    return Endpoint::FromSockaddr(reinterpret_cast<sockaddr *>(&in), sizeof(in));
}
REF Transport *ref_transport_new(u64 player, u32 *error) {
    if (u32(player) != 0x0100007f) return nullptr;
    TransportConfig config;
    config.signaling_channels = 3;
    // As ClassifySignaling in net_p2p.cpp, which cannot be reached.
    config.classify_signaling = [](std::span<const u8> p) -> size_t {
        if (p.size() < 5 || memcmp(p.data(), "SHAD", 4) != 0) return 0;
        return p[4] == 0x10 ? 1 : p[4] == 0x21 ? 2 : 0;
    };
    Error e = Error::Ok;
    auto t = Transport::Create(AF_INET, Of(player), std::make_unique<FramingCodec>(keys), config, &e);
    *error = u32(e);
    if (t) transports[t.get()] = t;
    return t.get();
}
REF void ref_transport_end(Transport *t) { transports.erase(t); }
REF u32 ref_transport_port(Transport *t) { return t->BoundPort(); }
REF void ref_transport_lose(Transport *t, u64 thousandths) { t->SetOutgoingLossForTesting(thousandths / 1000.0); }
REF void ref_transport_relay(Transport *t, u64 server) { t->SetRelayServer(server ? std::optional{Of(server)} : std::nullopt); }
REF void ref_transport_relay_for(Transport *t, u32 ip) { t->UseRelayFor(ip); }
REF u32 ref_transport_signal(Transport *t, const u8 *at, u64 n, u64 player) { return u32(t->SendSignaling({at, n}, Of(player))); }
REF s64 ref_transport_signaled(Transport *t, u64 channel, u8 *to, u64 *player) {
    std::vector<u8> b;
    Endpoint e{};
    if (!t->RecvSignaling(channel, &b, &e)) return -1;
    memcpy(to, b.data(), b.size());
    const auto *in = reinterpret_cast<const sockaddr_in *>(&e.addr);
    *player = in->sin_addr.s_addr | u64(in->sin_port) << 32;
    return s64(b.size());
}
REF u32 ref_transport_keys(u16 port, u64 command, void *record) { return u32(Libraries::Net::P2PKeyIoctl(*keys, port, command, record)); }
