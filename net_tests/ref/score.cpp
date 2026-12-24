// The doors for net_tests/score.blood.
#include "ref.h"
#include "common/elf_info.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_score/np_score.h"
#include <map>
#include <thread>
#include <tuple>
using namespace Libraries::Np;

namespace {
struct Inside {
    friend auto Members(Inside);
};
template <auto... M> struct Open {
    friend auto Members(Inside) { return std::make_tuple(M...); }
};
template struct Open<&NpHandler::m_mutex_clients, &NpHandler::m_clients, &NpHandler::m_np_ids, &NpHandler::OnScoreReply,
                     &NpHandler::DisconnectUser, &Common::ElfInfo::npCommIds>;

struct Call {
    const char *name;
    void *blood; // 0: the original's
    u64 a[14];
};
// The original's functions have the game's calling convention, Blood's the host's. Arguments too many do no harm.
u32 Run(const Call &c) {
    using namespace NpScore;
    static const std::map<std::string, void *> all{
#define ONE(name) {#name, (void *)name}
        ONE(sceNpScoreCreateNpTitleCtx),  ONE(sceNpScoreDeleteNpTitleCtx), ONE(sceNpScoreCreateRequest),
        ONE(sceNpScoreDeleteRequest),     ONE(sceNpScoreAbortRequest),     ONE(sceNpScoreSetPlayerCharacterId),
        ONE(sceNpScoreRecordScore),       ONE(sceNpScoreRecordGameData),   ONE(sceNpScoreGetGameData),
        ONE(sceNpScoreGetBoardInfo),      ONE(sceNpScoreGetRankingByRange), ONE(sceNpScoreGetRankingByNpIdPcId),
        ONE(sceNpScoreCensorComment),     ONE(sceNpScoreSanitizeComment),
    };
    if (std::string(c.name) == "end" && !c.blood) {
        (NpHandler::GetInstance().*std::get<4>(Members(Inside{})))(1, false);
        return 0;
    }
    using Host = u32 (*)(u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64);
    using Game = u32 (PS4_SYSV_ABI *)(u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64);
    const u64 *a = c.a;
    if (c.blood) return Host(c.blood)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]);
    return Game(all.at(c.name))(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12], a[13]);
}
} // namespace

/// The game's communication ids, separated by commas.
REF void ref_score_ids(const char *ids) {
    std::vector<std::string> all;
    for (std::string s = ids; !s.empty();) {
        const size_t n = std::min(s.find(','), s.size());
        all.push_back(s.substr(0, n));
        s.erase(0, n + 1);
    }
    Common::ElfInfo::Instance().*std::get<5>(Members(Inside{})) = all;
}
/// User 1, "Tester", at 127.0.0.1. With port 0 it is there but not signed in.
REF u32 ref_score_connect(u16 port) {
    auto &h = NpHandler::GetInstance();
    const auto [mutex, clients, names, reply, end, ids] = Members(Inside{});
    auto client = std::make_shared<ShadNet::ShadNetClient>();
    // The sign-in's last answer comes here too, and nobody has asked for it.
    auto quiet = std::make_shared<std::atomic<bool>>(false);
    client->onAsyncReply = [&h, reply, quiet](ShadNet::CommandType c, u64 number, ShadNet::ErrorType e, const std::vector<u8> &body) {
        // The original puts a request on its list after it has sent it: an answer that is faster is lost, and the call
        // waits for ever. That happens here once in some thousand calls, so its answers come a little later.
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        (h.*reply)(1, c, number, e, body), *quiet = true;
    };
    u32 state = 0;
    if (port) {
        client->Start("127.0.0.1", port, "Tester", "a password");
        state = u32(client->WaitForConnection()) << 8;
        state |= u32(client->WaitForAuthenticated());
        for (int i = 0; i < 5000 && !*quiet; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::lock_guard lock(h.*mutex);
    std::memset(&(h.*names)[1], 0, sizeof(OrbisNpId));
    std::memcpy((h.*names)[1].handle.data, "Tester", 6);
    (h.*clients)[1] = client;
    return state;
}
/// Calls the first one; the second, if there is one, 200 ms later from another thread, while the first waits.
REF u32 ref_score_call(const Call *calls, u32 count) {
    std::thread other;
    if (count > 1) other = std::thread([calls] { std::this_thread::sleep_for(std::chrono::milliseconds(200)), Run(calls[1]); });
    const u32 r = Run(calls[0]);
    if (other.joinable()) other.join();
    return r;
}
