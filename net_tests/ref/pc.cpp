// The original's doors for net_tests/pc.blood and net_tests/resolver.blood.
#include "ref.h"
#include "common/singleton.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_kernel.h"
#include "core/libraries/net/net_resolver.h"
#include "core/libraries/net/net_util.h"
#include "core/libraries/network/netctl.h"
using namespace Libraries;
static auto *Util() { return Common::Singleton<NetUtil::NetUtilInternal>::Instance(); }
/// The MAC, the gateway or the netmask. Our own address is not asked: that connects to the internet.
REF u32 ref_pc_fact(u32 which, char *to) {
    std::memset(to, 0, 16);
    if (which == 0) {
        const bool good = Util()->RetrieveEthernetAddr();
        std::memcpy(to, Util()->GetEthernetAddr().data(), 6);
        return good;
    }
    const bool good = which == 1 ? Util()->RetrieveDefaultGateway() : Util()->RetrieveNetmask();
    std::strncpy(to, (which == 1 ? Util()->GetDefaultGateway() : Util()->GetNetmask()).c_str(), 16);
    return good;
}
REF u32 ref_pc_external(u32 set, u32 address) {
    if (set) Util()->SetExternalIp(address);
    return Util()->GetExternalIp();
}
REF u32 ref_pc_hook(u32 which, u32 port) {
    Net::InstallSystemHooks();
    const auto h = Net::GetSystemHooks();
    switch (which) {
    case 0: return h.p2p_port();
    case 1: h.p2p_started(u16(port)); return 0;
    case 2: h.p2p_stopped(u16(port)); return 0;
    }
    return h.public_addr();
}
REF u32 ref_ctl(u32 which, u64 a, void *b, int *c) {
    switch (which) {
    case 0: return NetCtl::sceNetCtlCheckCallback();
    case 1: return NetCtl::sceNetCtlUnregisterCallback();
    case 2: return NetCtl::sceNetCtlGetState(static_cast<int *>(b));
    case 3: return NetCtl::sceNetCtlGetInfo(int(a), static_cast<NetCtl::OrbisNetCtlInfo *>(b));
    case 4: return NetCtl::sceNetCtlRegisterCallback(NetCtl::OrbisNetCtlCallback(a), b, c);
    }
    return NetCtl::sceNetCtlGetNatInfo(static_cast<NetCtl::OrbisNetCtlNatInfo *>(b));
}
REF s32 ref_resolver_new() {
    Net::InstallSystemHooks(); // tells the resolver whether we are online
    return Net::CreateResolver("test");
}
REF s32 ref_resolver_destroy(s32 id) { return Net::DestroyResolver(id); }
REF s32 ref_resolver_abort(s32 id, u32 flags) { return Net::AbortResolver(id, flags); }
REF s32 ref_resolver_status(s32 id, s32 *to) { return Net::ResolverGetError(id, to); }
REF s32 ref_resolver_ntoa(s32 id, const char *name, Net::OrbisNetInAddr *to, Net::OrbisNetResolverInfo *list, u32 flags) {
    return Net::ResolverStartNtoa(id, name, {to, list}, (flags & 1) != 0, (flags & 2) != 0);
}
REF s32 ref_resolver_aton(s32 id, const Net::OrbisNetInAddr *address, char *to, s32 room, u32 async) {
    return Net::ResolverStartAton(id, address, to, room, async != 0);
}
