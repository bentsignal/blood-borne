// The original's matching, for net_tests/rooms.blood: its functions as they are, but what they ask of the client, the
// signaling and the transport goes to the test, by the numbers of `WORLD_...` in net/room_contexts.blood. For that the
// first bytes of those functions are overwritten in this DLL's memory with a jump.
#include "ref.h"
#include <winsock2.h>
#include <windows.h>
#include <functional>
#include <map>
#include <mutex>
#include <semaphore>
#include <thread>
#define private public
#include "shadnet/client.h"
#undef private
#include "core/libraries/np/np_common.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_matching2/np_matching2_internal.h"
#include "core/libraries/np/np_matching2/np_matching2_mm.h"
#include "core/libraries/np/np_signaling/np_signaling_transport.h"
#include "core/libraries/np/signaling_handler.h"
#include "shadnet.pb.h"
using namespace Libraries;
using namespace Libraries::Np;
using namespace Libraries::Np::NpMatching2;
using ShadNet::ShadNetClient;

static u64 (*world)(u64 what, u64 a, u64 b, u64 c, u64 d);
static u64 at(const void *p) { return u64(p); }
static bool ready(const ShadNetClient *) { return world(0, 0, 0, 0, 0); }
static u64 submit(ShadNetClient *, ShadNet::CommandType c, const std::vector<u8> &b) { return world(1, u64(c), at(b.data()), b.size(), 0); }
static bool reading() { return world(2, 0, 0, 0, 0); }
static void meet(ContextObject &c) { world(4, at(&c), 0, 0, 0); }
static void leave_room(ContextObject &c, u64 room, s32 error) { world(5, at(&c), room, u32(error), 0); }
static void leave(ContextObject &c, s32 error) { world(6, at(&c), u32(error), 0, 0); }
static void leave_peer(s32 connection) { world(7, u32(connection), 0, 0, 0); }
static void use() { world(8, 0, 0, 0, 0); }
static void unuse() { world(9, 0, 0, 0, 0); }
static bool transport() { return world(10, 0, 0, 0, 0); }
static u32 local() { return u32(world(11, 0, 0, 0, 0)); }
static int send_to(const void *b, u32 n, u32 to, u16 port) { return int(world(12, at(b), n, to, port)); }
static PS4_SYSV_ABI s32 thread(Kernel::PthreadT *t, NpCommon::NpThreadEntry entry, void *, s32, u64, u64, const char *) { return s32(world(13, at(t), u64(entry), 0, 0)); }
static PS4_SYSV_ABI u32 join(Kernel::PthreadT t, void **) { return u32(world(14, at(t), 0, 0, 0)); }

template <class F> static void divert(F original, F mine) {
    u8 *p; void *to; DWORD old;
    memcpy(&p, &original, sizeof p); memcpy(&to, &mine, sizeof to);
    VirtualProtect(p, 14, PAGE_EXECUTE_READWRITE, &old);
    const u8 jump[] = {0xff, 0x25, 0, 0, 0, 0};
    memcpy(p, jump, 6); memcpy(p + 6, &to, 8);
    VirtualProtect(p, 14, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 14);
}
template <class F, class M> static void divert_member(M original, F mine) {
    F f; memcpy(&f, &original, sizeof f);
    divert(f, mine);
}
static std::shared_ptr<ShadNetClient> client;
REF void ref_rooms_open(decltype(world) w) {
    world = w;
    client = std::make_shared<ShadNetClient>();
    divert_member(&ShadNetClient::IsAuthenticated, &ready);
    divert_member(&ShadNetClient::SubmitRequest, &submit);
    divert(&ShadNetClient::OnReaderThread, &reading);
    divert(&SignalingHandler::StartMatching2, &meet);
    divert(static_cast<void (*)(ContextObject &, OrbisNpMatching2RoomId, s32)>(&SignalingHandler::StopMatching2), &leave_room);
    divert(static_cast<void (*)(ContextObject &, s32)>(&SignalingHandler::StopMatching2), &leave);
    divert(&SignalingHandler::StopMatching2Peer, &leave_peer);
    divert(&SignalingHandler::AddContextRef, &use);
    divert(&SignalingHandler::ReleaseContextRef, &unuse);
    divert(&NpSignaling::Transport::EnsureTransport, &transport);
    divert(&NpSignaling::Transport::LocalAddr, &local);
    divert(&NpSignaling::Transport::SignalingSendTo, &send_to);
    divert(&NpCommon::sceNpCreateThread, &thread);
    divert(&NpCommon::sceNpJoinThread, &join);
}
REF void ref_rooms_server(u32 on, u32 address, u32 port) {
    client->m_matching2_enabled = on != 0;
    client->m_addr_server = address;
    SetMmShadNetClient(client, "", u16((port >> 8 | port << 8) - 1));
}
REF void ref_rooms_reply(u32 command, u64 number, u32 error, const u8 *b, u64 n) { OnMatchingReply(ShadNet::CommandType(command), number, ShadNet::ErrorType(error), {b, b + n}); }
// As the client reads it.
static ShadNet::MatchingBinAttr bin(const shadnet::MatchingBinAttr &a) {
    ShadNet::MatchingBinAttr b;
    b.attr_id = a.attr_id(); b.update_date = a.update_date(); b.update_member_id = a.update_member_id();
    b.data.assign(a.data().begin(), a.data().end());
    return b;
}
REF void ref_rooms_event(const char *b, u64 bytes) {
    shadnet::NotifyRoomEvent m;
    if (!m.ParseFromArray(b, int(bytes))) return;
    ShadNet::NotifyRoomEvent n;
    n.ctx_id = m.ctx_id(); n.room_id = m.room_id(); n.event = m.event(); n.event_cause = m.event_cause(); n.error_code = m.error_code();
    n.flags = m.flags(); n.has_passwd_mask = m.has_passwd_mask(); n.passwd_slot_mask = m.passwd_slot_mask();
    if (m.has_member()) {
        const auto &p = m.member();
        n.member_npid = p.npid(); n.member_account_id = p.account_id(); n.member_platform = p.platform(); n.member_id = p.member_id();
        n.member_team_id = p.team_id(); n.member_is_owner = p.is_owner(); n.member_join_date = p.join_date(); n.member_nat_type = p.nat_type();
        n.member_flag_attr = p.flag_attr(); n.member_group_id = p.group_id(); n.member_addr = p.addr(); n.member_port = p.port();
        for (const auto &a : p.bin_attrs_internal()) n.member_bin_attrs.push_back(bin(a));
    }
    for (const auto &a : m.bin_attrs()) n.bin_attrs.push_back(bin(a));
    client->onRoomEvent(n);
}
REF void ref_rooms_message(u32 context, u64 room) {
    ShadNet::NotifyRoomMessage n;
    n.ctx_id = context; n.room_id = room;
    client->onRoomMessage(n);
}
REF u32 ref_rooms_where_is(const char *name, u64 n, u32 *address, u16 *port) { return RequestSignalingInfos({name, n}, address, port); }
REF void *ref_rooms_context(u32 id) { return NpHandler::GetInstance().GetMatching2ContextManager().Get(OrbisNpMatching2ContextId(id)).get(); }

// One round of the thread that calls the game: until an event of this file's own, which is the last.
static PS4_SYSV_ABI void last(OrbisNpMatching2ContextId, OrbisNpMatching2Event, OrbisNpMatching2EventCause, int, void *) { NpHandler::GetInstance().GetMatching2State().dispatch_running = false; }
REF void ref_rooms_tell() {
    auto &state = NpHandler::GetInstance().GetMatching2State();
    const bool before = state.dispatch_running.exchange(true);
    PendingEvent e{};
    e.context_owner = std::make_shared<ContextObject>();
    e.context_owner->context_callback = last;
    e.ctx_id = 65535;
    e.fire_at = std::chrono::steady_clock::now();
    ScheduleEvent(std::move(e));
    EventDispatcherThreadMain(nullptr);
    state.dispatch_running = before;
}

#define GAME(f) {#f, u64(&sceNpMatching2##f)}
REF u64 ref_rooms_function(const char *name) {
    static const std::map<std::string, u64> all = {
        GAME(Initialize), GAME(Terminate), GAME(RegisterContextCallback), GAME(CreateContext), GAME(ContextStart), GAME(ContextStop), GAME(DestroyContext),
        GAME(GetServerId), GAME(SetDefaultRequestOptParam), GAME(RegisterRoomEventCallback), GAME(RegisterSignalingCallback), GAME(RegisterLobbyEventCallback),
        GAME(JoinLobby), GAME(LeaveLobby), GAME(GetLobbyInfoList), GAME(GrantRoomOwner), GAME(GetWorldInfoList), GAME(SearchRoom), GAME(CreateJoinRoom),
        GAME(JoinRoom), GAME(LeaveRoom), GAME(KickoutRoomMember), GAME(SetRoomDataInternal), GAME(SetRoomDataExternal), GAME(SetRoomMemberDataInternal),
        GAME(SignalingGetPingInfo), GAME(SignalingGetConnectionStatus),
    };
    return all.at(name);
}
