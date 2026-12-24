// The class of shadnet/client.h around Blood's client, for client_glue.cpp: its callbacks, and the two texts it lends
// out. Blood's client is in m_sock.
#include "../../gpu_tests/glue/port_gpu.h"
#include "common/elf_info.h"
#include "shadnet/client.h"
#include <cstring>
namespace ShadNet {
namespace {
struct Text {
    const char *at;
    u64 size;
    Text(const std::string &s) : at(s.data()), size(s.size()) {}
};
} // namespace
BLOOD(u64, net_client_new, (u32 (*sink)(ShadNetClient *, u32, const u8 *, u64), ShadNetClient *owner))
BLOOD(u64, net_client_end, (u64 client))
BLOOD(u64, net_client_start, (u64 client, const Text *texts, u16 port))
BLOOD(u64, net_client_stop, (u64 client))
BLOOD(u32, net_client_wait, (u64 client, u32 signed_in))
BLOOD(u64, net_client_get, (u64 client, u32 what))
BLOOD(u64, net_client_bearer, (u64 client, char *to, u64 room))
BLOOD(u64, net_client_submit, (u64 client, u16 command, const u8 *body, u64 size))
BLOOD(u64, net_client_about, (u64 client, u16 command, const char *name, u64 size))
BLOOD(u64, net_client_appear_offline, (u64 client, u32 on))
BLOOD(u64, net_client_trophies, (u64 client, const char *id, u64 id_size, const s64 *list, u64 count, u32 sync))
BLOOD(u32, net_client_reading, ())

namespace {
/// An event's fields as Blood writes them.
struct Fields {
    const u8 *at;
    u64 number() {
        u64 v;
        std::memcpy(&v, at, 8);
        at += 8;
        return v;
    }
    template <class T = std::string> T text() {
        const u64 n = number();
        T s(at, at + n);
        at += n;
        return s;
    }
    std::vector<std::string> texts() {
        std::vector<std::string> all(number());
        for (auto &s : all) s = text();
        return all;
    }
    std::vector<MatchingBinAttr> attributes() {
        std::vector<MatchingBinAttr> all(number());
        for (auto &a : all) {
            a.attr_id = u32(number());
            a.update_date = number();
            a.update_member_id = u32(number());
            a.data = text<std::vector<u8>>();
        }
        return all;
    }
};
template <class N> u32 Tell(const std::function<void(const N &)> &callback, const N &n) {
    if (callback) callback(n);
    return bool(callback);
}
/// Keeps what the class lends out before it tells the owner.
struct Mine {
    std::string *avatar;
    std::mutex *mutex;
    std::vector<FriendEntry> *friends;
};
u32 Event(ShadNetClient &c, const Mine &mine, u32 event, Fields f) {
    switch (event) {
    case 1: {
        LoginResult r;
        r.error = ErrorType(f.number());
        r.avatarUrl = f.text();
        r.userId = f.number();
        r.friends.resize(f.number());
        for (auto &one : r.friends) {
            one.npid = f.text();
            one.online = f.number() != 0;
        }
        r.requestsSent = f.texts();
        r.requestsReceived = f.texts();
        r.blocked = f.texts();
        if (r.error == ErrorType::NoError) {
            *mine.avatar = r.avatarUrl;
            std::lock_guard lock(*mine.mutex);
            *mine.friends = r.friends;
        }
        return Tell(c.onLoginResult, r);
    }
    case 2: {
        const auto command = CommandType(f.number());
        const u64 number = f.number();
        const auto error = ErrorType(f.number());
        if (c.onAsyncReply) c.onAsyncReply(command, number, error, f.text<std::vector<u8>>());
        return bool(c.onAsyncReply);
    }
    case 5: return Tell(c.onFriendQuery, {f.text()});
    case 6: {
        NotifyFriendNew n{f.text()};
        n.online = f.number() != 0;
        return Tell(c.onFriendNew, n);
    }
    case 7: return Tell(c.onFriendLost, {f.text()});
    case 8: {
        NotifyFriendStatus n{f.text()};
        n.online = f.number() != 0;
        n.timestamp = f.number();
        return Tell(c.onFriendStatus, n);
    }
    case 10: {
        NotifyRoomEvent n;
        n.ctx_id = u32(f.number());
        n.room_id = f.number();
        n.event = u32(f.number());
        n.event_cause = u32(f.number());
        n.error_code = s32(f.number());
        n.flags = u32(f.number());
        n.has_passwd_mask = f.number() != 0;
        n.passwd_slot_mask = f.number();
        n.member_npid = f.text();
        n.member_account_id = f.number();
        n.member_platform = u32(f.number());
        n.member_id = u32(f.number());
        n.member_team_id = u32(f.number());
        n.member_is_owner = f.number() != 0;
        n.member_join_date = f.number();
        n.member_nat_type = u32(f.number());
        n.member_flag_attr = u32(f.number());
        n.member_group_id = u32(f.number());
        n.member_addr = f.text();
        n.member_port = u32(f.number());
        n.member_bin_attrs = f.attributes();
        n.bin_attrs = f.attributes();
        return Tell(c.onRoomEvent, n);
    }
    case 11: {
        NotifyRoomMessage n;
        n.ctx_id = u32(f.number());
        n.room_id = f.number();
        n.src_member_id = u32(f.number());
        n.event = u32(f.number());
        n.cast_type = u32(f.number());
        n.dst_member_ids.resize(f.number());
        for (auto &id : n.dst_member_ids) id = u32(f.number());
        n.src_npid = f.text();
        n.src_account_id = f.number();
        n.src_platform = u32(f.number());
        n.msg = f.text<std::vector<u8>>();
        return Tell(c.onRoomMessage, n);
    }
    case 17: {
        NotifyWebApiPushEvent n;
        n.npServiceName = f.text();
        n.npServiceLabel = u32(f.number());
        n.dataType = f.text();
        n.data = f.text();
        n.fromNpid = f.text();
        n.toNpid = f.text();
        n.extdData.resize(f.number());
        for (auto &[key, value] : n.extdData) {
            key = f.text();
            value = f.text();
        }
        n.fromAccountId = f.number();
        n.toAccountId = f.number();
        return Tell(c.onWebApiPushEvent, n);
    }
    case 18: {
        NotifyServiceUnavailable n;
        n.service = u32(f.number());
        n.reason = u32(f.number());
        n.inUse = u32(f.number());
        n.limit = u32(f.number());
        return Tell(c.onServiceUnavailable, n);
    }
    case 19: {
        NotifyClientRejected n;
        n.reason = u32(f.number());
        n.message = f.text();
        n.version = f.text();
        return Tell(c.onClientRejected, n);
    }
    case 100: {
        NotifySignalingHelper n;
        n.npid = f.text();
        n.ip = f.text();
        n.port = u16(f.number());
        return Tell(c.onSignalingHelper, n);
    }
    }
    return 0;
}
} // namespace

ShadNetClient::ShadNetClient() {
    const auto sink = [](ShadNetClient *c, u32 event, const u8 *fields, u64) {
        return Event(*c, {&c->m_avatar_url, &c->m_mutex_friends, &c->m_friends}, event, {fields});
    };
    m_sock = net_client_new(sink, this);
}
ShadNetClient::~ShadNetClient() { net_client_end(m_sock); }
void ShadNetClient::Start(const std::string &host, u16 port, const std::string &npid, const std::string &password,
                          const std::string &token) {
    m_npid = npid;
    const std::string serial(Common::ElfInfo::Instance().GameSerial()), title(Common::ElfInfo::Instance().Title());
    const Text texts[] = {host, npid, password, token, serial, title};
    net_client_start(m_sock, texts, port);
}
void ShadNetClient::Stop() { net_client_stop(m_sock); }
ShadNetState ShadNetClient::WaitForConnection() {
    const auto state = ShadNetState(net_client_wait(m_sock, 0));
    m_server_protocol_version = u32(net_client_get(m_sock, 5)); // the header reads it itself
    return state;
}
ShadNetState ShadNetClient::WaitForAuthenticated() { return ShadNetState(net_client_wait(m_sock, 1)); }
bool ShadNetClient::IsConnected() const { return net_client_get(m_sock, 0); }
bool ShadNetClient::IsAuthenticated() const { return net_client_get(m_sock, 1); }
ShadNetState ShadNetClient::GetState() const { return ShadNetState(net_client_get(m_sock, 2)); }
u32 ShadNetClient::GetAddrLocal() const { return u32(net_client_get(m_sock, 3)); }
u32 ShadNetClient::GetAddrServer() const { return u32(net_client_get(m_sock, 4)); }
bool ShadNetClient::IsMatching2Enabled() const { return net_client_get(m_sock, 6); }
bool ShadNetClient::IsTrophiesEnabled() const { return net_client_get(m_sock, 7); }
u64 ShadNetClient::GetUserId() const { return net_client_get(m_sock, 8); }
const std::string &ShadNetClient::GetAvatarUrl() const { return m_avatar_url; }
const std::string &ShadNetClient::GetNpid() const { return m_npid; }
bool ShadNetClient::OnReaderThread() { return net_client_reading(); }
u32 ShadNetClient::GetNumFriends() const {
    std::lock_guard lock(m_mutex_friends);
    return u32(m_friends.size());
}
std::optional<std::string> ShadNetClient::GetFriendNpid(u32 index) const {
    std::lock_guard lock(m_mutex_friends);
    if (index >= m_friends.size()) return std::nullopt;
    return m_friends[index].npid;
}
std::string ShadNetClient::GetBearerToken() const {
    std::string s(1024, '\0');
    for (;;) {
        const u64 n = net_client_bearer(m_sock, s.data(), s.size()), room = s.size();
        s.resize(n);
        if (n <= room) return s;
    }
}
u64 ShadNetClient::SubmitRequest(CommandType cmd, const std::vector<u8> &payload) {
    return net_client_submit(m_sock, u16(cmd), payload.data(), payload.size());
}
u64 ShadNetClient::AddFriend(const std::string &npid) { return net_client_about(m_sock, u16(CommandType::AddFriend), npid.data(), npid.size()); }
u64 ShadNetClient::RemoveFriend(const std::string &npid) { return net_client_about(m_sock, u16(CommandType::RemoveFriend), npid.data(), npid.size()); }
u64 ShadNetClient::AddBlock(const std::string &npid) { return net_client_about(m_sock, u16(CommandType::AddBlock), npid.data(), npid.size()); }
u64 ShadNetClient::RemoveBlock(const std::string &npid) { return net_client_about(m_sock, u16(CommandType::RemoveBlock), npid.data(), npid.size()); }
u64 ShadNetClient::LookupOnlineId(const std::string &npid) { return net_client_about(m_sock, u16(CommandType::LookupOnlineId), npid.data(), npid.size()); }
u64 ShadNetClient::SetAppearOffline(bool enable) { return net_client_appear_offline(m_sock, enable); }
u64 ShadNetClient::UnlockTrophy(const std::string &com_id, s32 trophy_id, u64 timestamp) {
    const s64 one[] = {trophy_id, s64(timestamp)};
    return net_client_trophies(m_sock, com_id.data(), com_id.size(), one, 1, 0);
}
u64 ShadNetClient::SyncTrophies(const std::string &com_id, const std::vector<std::pair<s32, u64>> &local_trophies) {
    std::vector<s64> list;
    for (const auto &[id, time] : local_trophies) list.insert(list.end(), {id, s64(time)});
    return net_client_trophies(m_sock, com_id.data(), com_id.size(), list.data(), local_trophies.size(), 1);
}
} // namespace ShadNet
