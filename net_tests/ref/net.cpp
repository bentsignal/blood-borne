// The original's doors for net_tests/net.blood: the game's functions by name.
#include "ref.h"
#include "core/libraries/net/net.h"
#include "core/net/host_net.h"
using namespace Libraries::Net;
template <typename T> static T *At(s64 v) { return reinterpret_cast<T *>(v); }
REF u64 ref_net(const char *name, s64 *a) {
    const std::string_view f = name + 6;
    const s32 i = s32(a[0]), b = s32(a[1]), c = s32(a[2]), d = s32(a[3]);
    if (f == "Init") return u32(sceNetInit());
    if (f == "Term") return u32(sceNetTerm());
    if (f == "ErrnoLoc") return u64(sceNetErrnoLoc());
    if (f == "PoolCreate") return u32(sceNetPoolCreate(At<char>(a[0]), b, c));
    if (f == "PoolDestroy") return u32(sceNetPoolDestroy(i));
    if (f == "EpollCreate") return u32(sceNetEpollCreate(At<char>(a[0]), b));
    if (f == "EpollDestroy") return u32(sceNetEpollDestroy(i));
    if (f == "EpollControl") return u32(sceNetEpollControl(i, b, c, At<OrbisNetEpollEvent>(a[3])));
    if (f == "EpollWait") return u32(sceNetEpollWait(i, At<OrbisNetEpollEvent>(a[1]), c, d));
    if (f == "EpollAbort") return u32(sceNetEpollAbort(i, b));
    if (f == "ResolverCreate") return u32(sceNetResolverCreate(At<char>(a[0]), b, c));
    if (f == "ResolverDestroy") return u32(sceNetResolverDestroy(i));
    if (f == "ResolverStartNtoa") return u32(sceNetResolverStartNtoa(i, At<char>(a[1]), At<OrbisNetInAddr>(a[2]), d, s32(a[4]), s32(a[5])));
    if (f == "ResolverStartAton") return u32(sceNetResolverStartAton(i, At<OrbisNetInAddr>(a[1]), At<char>(a[2]), d, s32(a[4]), s32(a[5]), s32(a[6])));
    if (f == "Socket") return u32(sceNetSocket(At<char>(a[0]), b, c, d));
    if (f == "Connect") return u32(sceNetConnect(i, At<OrbisNetSockaddr>(a[1]), u32(a[2])));
    if (f == "Bind") return u32(sceNetBind(i, At<OrbisNetSockaddr>(a[1]), u32(a[2])));
    if (f == "Listen") return u32(sceNetListen(i, b));
    if (f == "Accept") return u32(sceNetAccept(i, At<OrbisNetSockaddr>(a[1]), At<u32>(a[2])));
    if (f == "Send") return u32(sceNetSend(i, At<void>(a[1]), u64(a[2]), d));
    if (f == "Sendto") return u32(sceNetSendto(i, At<void>(a[1]), u64(a[2]), d, At<OrbisNetSockaddr>(a[4]), u32(a[5])));
    if (f == "Recv") return u32(sceNetRecv(i, At<void>(a[1]), u64(a[2]), d));
    if (f == "Recvfrom") return u32(sceNetRecvfrom(i, At<void>(a[1]), u64(a[2]), d, At<OrbisNetSockaddr>(a[4]), At<u32>(a[5])));
    if (f == "Setsockopt") return u32(sceNetSetsockopt(i, b, c, At<void>(a[3]), u32(a[4])));
    if (f == "Getsockopt") return u32(sceNetGetsockopt(i, b, c, At<void>(a[3]), At<u32>(a[4])));
    if (f == "Getsockname") return u32(sceNetGetsockname(i, At<OrbisNetSockaddr>(a[1]), At<u32>(a[2])));
    if (f == "Shutdown") return u32(sceNetShutdown(i, b));
    if (f == "SocketClose") return u32(sceNetSocketClose(i));
    if (f == "SocketAbort") return u32(sceNetSocketAbort(i, b));
    if (f == "Htons") return sceNetHtons(u16(a[0]));
    if (f == "Ntohs") return sceNetNtohs(u16(a[0]));
    if (f == "Htonl") return sceNetHtonl(u32(a[0]));
    if (f == "Ntohl") return sceNetNtohl(u32(a[0]));
    if (f == "InetPton") return u32(sceNetInetPton(i, At<char>(a[1]), At<void>(a[2])));
    if (f == "InetNtop") return u64(sceNetInetNtop(i, At<void>(a[1]), At<char>(a[2]), u32(a[3])));
    if (f == "Ioctl") return u32(sceNetIoctl(i, u64(a[1]), At<void>(a[2])));
    return ~0ull;
}
