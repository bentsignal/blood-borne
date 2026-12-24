// The original's doors for net_tests/web_api.blood. Its two files are in here whole, for the SDK's number and the queue.
#include "ref.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#define private public
#include "core/libraries/np/np_handler/np_handler.h"
#undef private
#include "core/libraries/np/np_web_api/np_web_api_internal.cpp"
#include "core/libraries/np/np_web_api/np_web_api.cpp"
using namespace Libraries::Np;
using namespace Libraries::Np::NpWebApi;

REF s32 ref_sceNpWebApiInitialize(s32 http, u64 pool) { return sceNpWebApiInitialize(http, pool); }
REF s32 ref_sceNpWebApiTerminate(s32 id) { return sceNpWebApiTerminate(id); }
REF s32 ref_sceNpWebApiCreateContext(s32 id, OrbisNpOnlineId *name) { return sceNpWebApiCreateContext(id, name); }
REF s32 ref_sceNpWebApiDeleteContext(s32 id) { return sceNpWebApiDeleteContext(id); }
REF s32 ref_sceNpWebApiCreateRequest(s32 user, const char *group, const char *path, OrbisNpWebApiHttpMethod method, const OrbisNpWebApiContentParameter *content, s64 *to) {
    return sceNpWebApiCreateRequest(user, group, path, method, content, to);
}
REF s32 ref_sceNpWebApiSendRequest(s64 id, const void *data, u64 size) { return sceNpWebApiSendRequest(id, data, size); }
REF s32 ref_sceNpWebApiDeleteRequest(s64 id) { return sceNpWebApiDeleteRequest(id); }
REF s32 ref_sceNpWebApiAbortRequest(s64 id) { return sceNpWebApiAbortRequest(id); }
REF s32 ref_sceNpWebApiReadData(s64 id, void *to, u64 size) { return sceNpWebApiReadData(id, to, size); }
REF s32 ref_sceNpWebApiGetHttpStatusCode(s64 id, s32 *to) { return sceNpWebApiGetHttpStatusCode(id, to); }
REF s32 ref_sceNpWebApiGetHttpResponseHeaderValue(s64 id, const char *name, char *to, u64 size) { return sceNpWebApiGetHttpResponseHeaderValue(id, name, to, size); }
REF s32 ref_sceNpWebApiGetHttpResponseHeaderValueLength(s64 id, const char *name, u64 *to) { return sceNpWebApiGetHttpResponseHeaderValueLength(id, name, to); }
REF s32 ref_sceNpWebApiCreatePushEventFilter(s32 id, const OrbisNpWebApiPushEventFilterParameter *kinds, u64 n) { return sceNpWebApiCreatePushEventFilter(id, kinds, n); }
REF s32 ref_sceNpWebApiDeletePushEventFilter(s32 id, s32 filter) { return sceNpWebApiDeletePushEventFilter(id, filter); }
REF s32 ref_sceNpWebApiRegisterPushEventCallback(s32 user, s32 filter, OrbisNpWebApiPushEventCallback f, void *arg) { return sceNpWebApiRegisterPushEventCallback(user, filter, f, arg); }
REF s32 ref_sceNpWebApiUnregisterPushEventCallback(s32 user, s32 id) { return sceNpWebApiUnregisterPushEventCallback(user, id); }
REF s32 ref_sceNpWebApiUtilityParseNpId(const char *text, OrbisNpId *to) { return sceNpWebApiUtilityParseNpId(text, to); }

/// After an Initialize, which asks the console.
REF void ref_web_api_sdk(s32 version) { g_sdk_ver = version; }
struct Text { const char *at; u64 bytes; };
REF void ref_net_web_api_push(s32 user, const Text *t, u64 n, u64 to_account) {
    const auto text = [&](u64 i) { return std::string(t[i].at ? t[i].at : "", t[i].bytes); };
    ShadNet::NotifyWebApiPushEvent e;
    e.npServiceName = text(0);
    e.dataType = text(1);
    e.data = text(2);
    e.fromNpid = text(3);
    e.toNpid = text(4);
    for (u64 i = 5; i + 1 < n; i += 2) e.extdData.emplace_back(text(i), text(i + 1));
    e.toAccountId = to_account;
    NpHandler::GetInstance().OnWebApiPushEvent(user, e);
}
REF void ref_net_web_api_run() { DrainPushEvents(); }

/// The game's callback: writes down what it was told, and may end another one of this user's callbacks.
struct Heard {
    char *to;
    s32 (*end)(s32 user, s32 id);
    s32 other;
};
static void PS4_SYSV_ABI Hear(s32 user, s32 id, const PushPeerAddress *to, const PushPeerAddress *from, const OrbisNpWebApiPushEventDataType *kind, const char *data, u64 n, void *arg) {
    auto *h = static_cast<Heard *>(arg);
    std::string data_text = data ? "'" + std::string(data, n) + "' then " + std::to_string(data[n]) : "none";
    for (char &c : data_text) if (!c) c = '0';
    h->to += sprintf(h->to, "%x %d to '%.17s' %d from '%.17s' %d: '%s' %s (%llu)\n", user, id, to->onlineId.data, to->platform, from->onlineId.data, from->platform, kind->val, data_text.c_str(), (unsigned long long)n);
    if (h->end) h->to += sprintf(h->to, "ends %d: %x\n", h->other, h->end(user, h->other));
}
REF u64 ref_web_api_callback() { return u64(&Hear); }
