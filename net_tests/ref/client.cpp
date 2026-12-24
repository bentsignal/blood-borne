// The doors for net_tests/client.blood and score.blood: a ShadNetClient that does what a line of letters says and writes
// down everything it gets. client_glue.cpp includes this file again with Blood's client under the same class.
#include "ref.h"
#include "common/elf_info.h"
#include "shadnet/client.h"
#include <chrono>
#include <cstdio>
#include <memory>
#ifndef CLIENT_DOOR
#define CLIENT_DOOR(name) ref_client_##name
// The class's friend, which is the one that may set the game's name. (Another function of it is in bbnet_glue.cpp.)
namespace Core {
class Emulator {
public:
    static void NameForClientTest(const char *serial, const char *title) {
        auto &info = Common::ElfInfo::Instance();
        info.game_serial = serial;
        info.title = title;
        info.initialized = true;
    }
};
} // namespace Core
REF void ref_client_game(const char *serial, const char *title) { Core::Emulator::NameForClientTest(serial, title); }
#endif

namespace {
using namespace ShadNet;
struct ClientDoor {
    std::unique_ptr<ShadNetClient> client = std::make_unique<ShadNetClient>();
    std::mutex mutex;
    std::string said;
    std::atomic<bool> over{false};

    static std::string Hex(const void *at, size_t n) {
        std::string s;
        char b[3];
        for (size_t i = 0; i < n; i++) std::snprintf(b, 3, "%02x", static_cast<const u8 *>(at)[i]), s += b;
        return s + ".";
    }
    template <class T> void One(std::string &s, const T &v) {
        if constexpr (requires { v.size(); v.data(); }) {
            if constexpr (sizeof(*v.data()) == 1) {
                s += " '" + Hex(v.data(), v.size()) + "'";
            } else {
                s += " [" + std::to_string(v.size());
                for (const auto &x : v) One(s, x);
                s += "]";
            }
        } else if constexpr (std::is_same_v<T, MatchingBinAttr>) {
            One(s, v.attr_id), One(s, v.update_date), One(s, v.update_member_id), One(s, v.data);
        } else if constexpr (std::is_same_v<T, FriendEntry>) {
            One(s, v.npid), One(s, v.online);
        } else if constexpr (std::is_same_v<T, std::pair<std::string, std::string>>) {
            One(s, v.first), One(s, v.second);
        } else {
            s += " " + std::to_string(s64(v));
        }
    }
    template <class... T> void Say(const char *what, const T &...values) {
        std::string s = what;
        (One(s, values), ...);
        std::lock_guard lock(mutex);
        said += s + (client && ShadNetClient::OnReaderThread() ? " (reader)\n" : "\n");
    }
    void Listen() {
        auto &c = *client;
        c.onLoginResult = [this](const LoginResult &r) {
            Say("login", r.error, r.avatarUrl, r.userId, r.friends, r.requestsSent, r.requestsReceived, r.blocked);
        };
        c.onFriendQuery = [this](const NotifyFriendQuery &n) { Say("query", n.fromNpid); };
        c.onFriendNew = [this](const NotifyFriendNew &n) { Say("new", n.npid, n.online); };
        c.onFriendLost = [this](const NotifyFriendLost &n) { Say("lost", n.npid); };
        c.onFriendStatus = [this](const NotifyFriendStatus &n) { Say("status", n.npid, n.online, n.timestamp); };
        c.onRoomEvent = [this](const NotifyRoomEvent &n) {
            Say("room", n.ctx_id, n.room_id, n.event, n.event_cause, n.error_code, n.flags, n.has_passwd_mask, n.passwd_slot_mask,
                  n.member_npid, n.member_account_id, n.member_platform, n.member_id, n.member_team_id, n.member_is_owner,
                  n.member_join_date, n.member_nat_type, n.member_flag_attr, n.member_group_id, n.member_addr, n.member_port,
                  n.member_bin_attrs, n.bin_attrs);
        };
        c.onRoomMessage = [this](const NotifyRoomMessage &n) {
            Say("message", n.ctx_id, n.room_id, n.src_member_id, n.event, n.cast_type, n.dst_member_ids, n.src_npid, n.src_account_id,
                  n.src_platform, n.msg);
        };
        c.onWebApiPushEvent = [this](const NotifyWebApiPushEvent &n) {
            Say("push", n.npServiceName, n.npServiceLabel, n.dataType, n.data, n.fromNpid, n.toNpid, n.extdData, n.fromAccountId,
                  n.toAccountId);
        };
        c.onServiceUnavailable = [this](const NotifyServiceUnavailable &n) { Say("refused", n.service, n.reason, n.inUse, n.limit); };
        c.onClientRejected = [this](const NotifyClientRejected &n) { Say("rejected", n.reason, n.message, n.version); };
        c.onSignalingHelper = [this](const NotifySignalingHelper &n) { Say("peer", n.npid, n.ip, n.port); };
        c.onAsyncReply = [this](CommandType command, u64 number, ErrorType error, const std::vector<u8> &body) {
            Say("reply", u16(command), number, u8(error), body);
            if (u16(command) == 999) over = true;
        };
    }
    void Wait(auto done) {
        for (int i = 0; i < 8000 && !done(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!done()) Say("waited in vain");
    }
};
} // namespace

// S starts, L sets the callbacks, c and a wait for the connection and the sign-in, o and O say "appear offline" and not,
// r asks for everything there is, n waits for a reply to command 999, d until the connection is gone, g asks for all there is to
// know, u takes the callbacks away, X stops. What came is written to `to`.
REF u64 CLIENT_DOOR(run)(const char *letters, u16 port, char *to, u64 room) {
    ClientDoor door;
    ShadNetClient *c = door.client.get();
    for (; *letters; letters++) switch (*letters) {
        case 'L': door.Listen(); break;
        case 'S': c->Start("127.0.0.1", port, "Tester", "a password"); break;
        case 'T': c->Start("127.0.0.1", port, "T\xc3\xa9ster", "", "a token of mine"); break;
        case 'N': c->Start("300.1.2.3.", port, "Tester", "x"); break;
        case 'c': door.Say("connected", c->WaitForConnection()); break;
        case 'a': door.Say("signed in", c->WaitForAuthenticated()); break;
        case 'o': door.Say("offline", c->SetAppearOffline(true)); break;
        case 'O': door.Say("online", c->SetAppearOffline(false)); break;
        case 'n': door.Wait([&] { return door.over.load(); }); break;
        case 'd': door.Wait([&] { return !c->IsConnected(); }); break;
        case 'u': c->onAsyncReply = nullptr, c->onFriendNew = nullptr; break;
        case 'X': c->Stop(); break;
        case 'r':
            door.Say("numbers", c->AddFriend("Bob"), c->RemoveFriend("B\xc3\xb6""b"), c->AddBlock(""), c->RemoveBlock("Eve"),
                     c->LookupOnlineId("Somebody"), c->UnlockTrophy(std::string("NPWR05818_00"), 7, 0x123456789abcdef),
                     c->UnlockTrophy(std::string("NPWR05818_00"), -1, 0), c->SyncTrophies(std::string("NPWR05818_00"), {{0, 1}, {39, ~0ull}, {-5, 0}}),
                     c->SyncTrophies(std::string("NPWR05818_00"), {}), c->SubmitRequest(CommandType::GetScoreRange, {1, 2, 3}),
                     c->SubmitRequest(CommandType::ContextStart, {}));
            break;
        case 'g':
            door.Say("known", c->IsConnected(), c->IsAuthenticated(), c->GetState(), c->GetAvatarUrl(), c->GetUserId(), c->GetNpid(),
                     c->GetServerProtocolVersion(), c->GetAddrLocal(), c->GetAddrServer(), c->IsMatching2Enabled(), c->IsTrophiesEnabled(),
                     c->GetNumFriends(), c->GetFriendNpid(0).value_or("none"), c->GetFriendNpid(1).value_or("none"), c->GetBearerToken());
            break;
        }
    c->Stop();
    door.client.reset();
    const u64 n = door.said.size();
    if (n <= room) std::memcpy(to, door.said.data(), n);
    return n;
}
