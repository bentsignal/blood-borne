// The original's doors for net_tests/manager.blood.
#include "ref.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_auth.h"
#include "core/libraries/np/np_common.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_manager.h"
#include "core/libraries/np/np_utility/np_utility.h"
using namespace Libraries::Np;

extern "C" uintptr_t bbgpu_resolve(const char *nid);
extern "C" void bbnet_configure(const char *app0, const char *serial, const char *title, const char *version);

// What the game imports, with the numbers it asks for them by.
static const char *const kImports[][2] = {
    {"sceNpCreateAsyncRequest", "eiqMCt9UshI"},
    {"sceNpCheckNpAvailability", "2rsFmlGWleQ"},
    {"sceNpCheckPlus", "r6MyYJkryz8"},
    {"sceNpGetParentalControlInfo", "ilwLM4zOmu4"},
    {"sceNpAbortRequest", "OzKvTvg3ZYU"},
    {"sceNpPollAsync", "uqcPJLWL08M"},
    {"sceNpDeleteRequest", "S7QTn72PrDw"},
    {"sceNpGetGamePresenceStatus", "IPb1hd1wAGc"},
    {"sceNpRegisterGamePresenceCallback", "uFJpaKNBAj4"},
    {"sceNpNotifyPlusFeature", "Gaxrp3EWY-M"},
    {"sceNpRegisterPlusEventCallback", "GImICnh+boA"},
    {"sceNpUnregisterPlusEventCallback", "xViqJdDgKl0"},
    {"sceNpGetNpId", "p-o74CnoNzY"},
    {"sceNpGetOnlineId", "XDncXQIJUSk"},
    {"sceNpGetState", "eQH7nWPcAgc"},
    {"sceNpSetContentRestriction", "A2CQ3kgSopQ"},
    {"sceNpSetNpTitleId", "Ec63y59l9tw"},
    {"sceNpCheckCallback", "3Zl8BePTh9Y"},
    {"sceNpRegisterStateCallback", "VfRSmPmj8Q8"},
    {"sceNpUnregisterStateCallback", "mjjTXh+NHWY"},
    {"sceNpCmpNpId", "i8UmXTSq7N4"},
    {"sceNpCmpOnlineId", "dj+O5aD2a0Q"},
    {"sceNpAuthCreateAsyncRequest", "N+mr7GjTvr8"},
    {"sceNpAuthGetAuthorizationCode", "KxGkOrQJTqY"},
    {"sceNpAuthPollAsync", "gjSyfzSsDcE"},
    {"sceNpAuthDeleteRequest", "H8wG9Bk-nPc"},
    {"sceNpLookupCreateTitleCtx", "8533Q+LU7EQ"},
    {"sceNpLookupDeleteTitleCtx", "mtqDK9zkoIE"},
    {"sceNpLookupCreateAsyncRequest", "JA4+sS39GMs"},
    {"sceNpLookupDeleteRequest", "wLaxchvEEnk"},
    {"sceNpLookupAbortRequest", "eYz4v5Uek9U"},
    {"sceNpLookupNpId", "T6tnM1Uti4g"},
    {"sceNpLookupPollAsync", "V4EVrruHuy8"},
};
/// The game's function of this name, for ref_np_call.
REF u64 ref_np_import(const char *name) {
    static bool done = [] {
        Core::Loader::SymbolsResolver sym;
        NpManager::RegisterLib(&sym);
        NpCommon::RegisterLib(&sym);
        NpAuth::RegisterLib(&sym);
        NpUtility::RegisterLib(&sym);
        return true;
    }();
    for (const auto &i : kImports)
        if (!std::strcmp(i[0], name)) return bbgpu_resolve(i[1]);
    return 0;
}
/// Calls it the console's way. A function without a result has whatever is left in rax.
REF u64 ref_np_call(u64 function, const u64 *a) {
    return reinterpret_cast<u64 PS4_SYSV_ABI (*)(u64, u64, u64, u64)>(function)(a[0], a[1], a[2], a[3]);
}
/// Signs in, as the start of the game does. sceNpAuth looks once whether online play is on.
void ref_user(); // handler.cpp
REF void ref_np_start() {
    ref_user();
    bbnet_configure("no such folder", "TEST00000", "Test", "01.00");
    Core::Loader::SymbolsResolver sym;
    NpAuth::RegisterLib(&sym);
    NpManager::InitializeRuntime();
}
REF void ref_np_sign_out() { NpHandler::GetInstance().Shutdown(); }

/// The game's callback for sign-in: notes in `to` how often it was called, and each time user, state and NP id.
struct Heard {
    u32 calls;
    struct { s32 user; u32 state; u32 has_id; OrbisNpId id; } last[4];
};
static void PS4_SYSV_ABI Hear(s32 user, NpManager::OrbisNpState state, OrbisNpId *id, void *to) {
    auto *h = static_cast<Heard *>(to);
    auto &l = h->last[h->calls++ & 3];
    l.user = user;
    l.state = u32(state);
    l.has_id = id != nullptr;
    if (id) l.id = *id;
}
REF u64 ref_np_callback() { return u64(&Hear); }
