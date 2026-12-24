// The original's doors for net_tests/objects.blood: one call for each thing that can be done, `a` has its arguments. The
// result is the value or minus the errno.
#include "ref.h"
#include "core/net/guest_net.h"
#include "core/net/p2p_codec.h"
#include "core/net/p2p_transport.h"
using namespace Core::Net;
using Host::Error;
static s64 R(NetResult r) { return r.error == Error::Ok ? r.value : -s64(r.error); }
template <typename T> static T *At(s64 v) { return reinterpret_cast<T *>(v); }
REF void ref_objects_start() { Host::Initialize(); }
REF s64 ref_objects(u32 op, s64 *a) {
    const s32 id = s32(a[0]);
    using us = std::chrono::microseconds;
    switch (op) {
    case 0: return R(SocketCreate(id, int(a[1]), int(a[2])));
    case 1: return R(SocketBind(id, At<sockaddr>(a[1]), socklen_t(a[2])));
    case 2: return R(SocketListen(id, int(a[1])));
    case 3: return R(SocketConnect(id, At<sockaddr>(a[1]), socklen_t(a[2])));
    case 4: {
        socklen_t n = sizeof(sockaddr_storage);
        const auto r = R(SocketAccept(id, At<sockaddr>(a[1]), &n));
        a[7] = r > 0 ? n : 0;
        return r;
    }
    case 5: return R(SocketSendTo(id, At<void>(a[1]), size_t(a[2]), int(a[3]), a[4] != 0, At<sockaddr>(a[5]), socklen_t(a[6])));
    case 6: {
        socklen_t n = sizeof(sockaddr_storage);
        const auto r = R(SocketRecvFrom(id, At<void>(a[1]), size_t(a[2]), int(a[3]), a[4] != 0, At<sockaddr>(a[5]), a[5] ? &n : nullptr));
        a[7] = r >= 0 && a[5] ? n : 0;
        return r;
    }
    case 7: return R(SocketShutdown(id, int(a[1])));
    case 8: {
        socklen_t n = sizeof(sockaddr_storage);
        const auto r = R(a[1] ? SocketGetPeerName(id, At<sockaddr>(a[2]), &n) : SocketGetName(id, At<sockaddr>(a[2]), &n));
        return r < 0 ? r : n;
    }
    case 9: return R(SocketSetHostOption(id, int(a[1]), int(a[2]), At<void>(a[3]), socklen_t(a[4])));
    case 10: {
        socklen_t n = socklen_t(a[4]);
        const auto r = R(SocketGetHostOption(id, int(a[1]), int(a[2]), At<void>(a[3]), &n));
        a[7] = n;
        return r;
    }
    case 11: {
        SocketInfo i{};
        const auto r = R(SocketGetInfo(id, &i));
        const s64 all[] = {i.type, i.p2p, i.nonblocking, i.reuse_addr, i.connected, i.listening, i.rcv_timeout_us, i.snd_timeout_us, i.connect_timeout_us, i.accept_timeout_us, s64(i.pending_error)};
        if (r >= 0) std::memcpy(At<void>(a[1]), all, sizeof(all));
        return r;
    }
    case 12: return R(a[1] == 0 ? SocketSetNonBlocking(id, a[2] != 0) : a[1] == 1 ? SocketSetReuseAddr(id, a[2] != 0) : SocketSetReusePort(id, a[2] != 0));
    case 13: return R(a[1] == 0 ? SocketSetRecvTimeout(id, us(a[2])) : a[1] == 1 ? SocketSetSendTimeout(id, us(a[2])) : a[1] == 2 ? SocketSetConnectTimeout(id, us(a[2])) : SocketSetAcceptTimeout(id, us(a[2])));
    case 14: return R(SocketAbort(id, u32(a[1])));
    case 15: return R(SocketClose(id));
    case 16: return R(SocketBytesReadable(id));
    case 17: return R(EpollCreate());
    case 18: return R(EpollControl(id, EpollOp(a[1]), s32(a[2]), u32(a[3]), 0, u64(a[4])));
    case 19: {
        std::vector<GuestEpollEvent> out(static_cast<size_t>(a[2]));
        const auto r = R(EpollWait(id, out, a[3]));
        if (r > 0) std::memcpy(At<void>(a[1]), out.data(), size_t(r) * sizeof(GuestEpollEvent));
        return r;
    }
    case 20: return R(EpollAbort(id, u32(a[1])));
    case 21: return R(EpollDestroy(id));
    case 22: return R(ReserveExternalId());
    case 23: return R(SignalExternal(id, a[1] != 0));
    case 24: return R(ReleaseExternalId(id));
    case 25: {
        const auto k = GetObjectKind(id);
        return k ? s64(*k) + 1 : 0;
    }
    case 26: {
        s64 all = 0;
        for (const s32 s : ListSockets()) all = (all * 7 + s) % 1000003;
        return all;
    }
    case 27: return R(P2PSocketCreate(AF_INET, a[0] != 0));
    case 28: return R(P2PSocketBind(id, u16(a[1])));
    case 29: {
        P2P::Endpoint e;
        e.addr = *At<sockaddr_storage>(a[1]);
        return R(P2PSocketConnect(id, e, u16(a[2])));
    }
    case 30: {
        P2P::Endpoint e;
        u16 port = 0;
        const auto r = R(P2PSocketAccept(id, &e, &port));
        a[7] = port;
        if (r > 0) *At<sockaddr_storage>(a[1]) = e.addr;
        return r;
    }
    case 31: {
        P2P::Endpoint e;
        if (a[4]) e.addr = *At<sockaddr_storage>(a[4]);
        return R(P2PSocketSendTo(id, At<void>(a[1]), size_t(a[2]), a[3] != 0, a[4] ? &e : nullptr, u16(a[5]), {(a[6] & 1) != 0, (a[6] & 2) != 0}));
    }
    case 32: {
        P2P::Endpoint e;
        u16 port = 0;
        const auto r = R(P2PSocketRecvFrom(id, At<void>(a[1]), size_t(a[2]), (a[3] & MSG_PEEK) != 0, a[4] != 0, a[5] ? &e : nullptr, a[5] ? &port : nullptr, (a[3] & MSG_WAITALL) != 0));
        a[7] = port;
        if (r >= 0 && a[5]) *At<sockaddr_storage>(a[5]) = e.addr;
        return r;
    }
    case 33: {
        u16 udp = 0, port = 0;
        const auto r = R(P2PSocketGetName(id, &udp, &port));
        return r < 0 ? r : s64(udp) << 16 | port;
    }
    case 34: {
        P2P::Endpoint e;
        u16 port = 0;
        const auto r = R(P2PSocketGetPeerName(id, &e, &port));
        if (r < 0) return r;
        *At<sockaddr_storage>(a[1]) = e.addr;
        return port;
    }
    case 35: return R(P2PSocketSetProtection(id, (a[1] & 1) != 0, (a[1] & 2) != 0));
    case 36: {
        bool crypto = false, signature = false;
        const auto r = R(P2PSocketGetProtection(id, &crypto, &signature));
        return r < 0 ? r : s64(crypto | signature << 1);
    }
    default: {
        static std::shared_ptr<P2P::Transport> transport;
        Error e;
        transport = a[0] ? P2P::Transport::Create(AF_INET, P2P::Endpoint::IPv4("127.0.0.1", 0), std::make_unique<P2P::FramingCodec>(std::make_shared<P2P::Keyring>()), {}, &e) : nullptr;
        SetP2PTransport(AF_INET, transport);
        return transport ? transport->BoundPort() : 0;
    }
    }
}
