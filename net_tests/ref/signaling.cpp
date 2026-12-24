// The original's doors for net_tests/signaling.blood: its signaling with a clock, a P2P socket, a server and rooms that
// the test gives. The files are compiled here once more, so that their internal functions can be called one by one.
#include "ref.h"
#include "signaling_world.h"
#include <array>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <fmt/format.h>
#include "common/alignment.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/memory.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/libs.h"
#include "core/libraries/network/netctl.h"
#include "core/libraries/np/np_common.h"
#include "core/libraries/np/np_manager.h"
#include "core/libraries/np/np_signaling/np_signaling.h"
#include "core/libraries/np/np_signaling/np_signaling_helpers.h"
#include "core/libraries/np/np_signaling/np_signaling_state.h"
#include "core/libraries/np/np_signaling/np_signaling_transport.h"
#include "core/libraries/np/signaling_handler.h"
#include "core/memory.h"

namespace {
std::atomic<s64> given_us;
std::mutex trace_mutex;
std::string trace;
template <typename... A>
void Trace(fmt::format_string<A...> f, A&&... a) {
    std::lock_guard lock(trace_mutex);
    trace += fmt::format(f, std::forward<A>(a)...) + "\n";
}
std::string Hex(const void* data, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) s += fmt::format("{:02x}", static_cast<const u8*>(data)[i]);
    return s;
}
} // namespace
namespace std::chrono {
struct ref_clock {
    static steady_clock::time_point now() {
        const s64 us = given_us.load();
        return us ? steady_clock::time_point(microseconds(us)) : steady_clock::now();
    }
    using time_point = steady_clock::time_point;
};
} // namespace std::chrono
namespace Libraries::Net {
void RefRelayFor(u32 addr) { Trace("relay {:x}", addr); }
int echo_socket = 7, echo_ioctl = 0;
OrbisNetId RefSocket(const char* name, int family, int type, int protocol) {
    Trace("socket {} {} {} {}", name, family, type, protocol);
    return echo_socket;
}
int RefIoctl(OrbisNetId s, u64 request, void* data) {
    Trace("ioctl {} {:x}", s, request);
    std::memset(data, 0x5a, 36);
    return echo_ioctl;
}
int RefClose(OrbisNetId s) {
    Trace("close {}", s);
    return 0;
}
} // namespace Libraries::Net
namespace {
const void *given_frame, *given_caller;
s32 given_sdk;
bool given_mapped = true, run_threads;
std::atomic<u32> told;
} // namespace
namespace Libraries::Kernel {
s32 RefSdk(s32* version) {
    *version = given_sdk;
    return given_sdk == -1 ? -1 : 0;
}
} // namespace Libraries::Kernel
namespace Libraries::Np::NpCommon {
s32 RefThread(Kernel::PthreadT* thread, NpThreadEntry main, void* arg, s32 priority, u64 stack, u64 affinity, const char* name) {
    Trace("thread {} priority {} stack {:x} affinity {:x}", name, priority, stack, affinity);
    *thread = run_threads ? new std::thread([=] { main(arg); }) : new std::thread();
    return 0;
}
s32 RefJoin(Kernel::PthreadT thread, void**) {
    auto* t = static_cast<std::thread*>(thread);
    Trace("join {}", t->joinable());
    if (t->joinable()) t->join();
    delete t;
    return 0;
}
} // namespace Libraries::Np::NpCommon
namespace Core {
struct RefMemory {
    static RefMemory* Instance() {
        static RefMemory m;
        return &m;
    }
    bool IsValidMapping(u64, u64) { return given_mapped; }
};
} // namespace Core

// Every line of the log, whatever its level.
#undef LOG_DEBUG
#define LOG_DEBUG(log_class, fmt_str, ...)                                                                                       \
    Common::Log::Write(Common::Log::Class::log_class, spdlog::level::debug, __FILE__, __LINE__, __func__,                        \
                       fmt::format(fmt_str __VA_OPT__(, ) __VA_ARGS__))
#define steady_clock ref_clock
#define UseP2PRelayFor RefRelayFor
#define sceNetSocketClose RefClose
#define sceNetSocket RefSocket
#define sceNetIoctl RefIoctl
#define sceKernelGetCompiledSdkVersion RefSdk
#define sceNpCreateThread RefThread
#define sceNpJoinThread RefJoin
#define Memory RefMemory
#define __builtin_return_address(level) given_caller
#define __builtin_frame_address(level) given_frame
#include "core/libraries/np/np_signaling/np_signaling_transport.cpp"
#include "core/libraries/np/np_signaling/np_signaling_state.cpp"
#include "core/libraries/np/signaling_handler.cpp"
#include "core/libraries/np/np_signaling/np_signaling_helpers.cpp"
#include "core/libraries/np/np_signaling/np_signaling.cpp"
#undef steady_clock
#undef UseP2PRelayFor
#undef sceNetSocketClose
#undef sceNetSocket
#undef sceNetIoctl
#undef sceKernelGetCompiledSdkVersion
#undef sceNpCreateThread
#undef sceNpJoinThread
#undef Memory
#undef __builtin_return_address
#undef __builtin_frame_address

using namespace Libraries;
using namespace Libraries::Np;
namespace Sig = NpSignaling;
namespace Run = SignalingHandler;

namespace {
Sig::NpSignalingState& State() { return NpHandler::GetInstance().GetSignalingState(); }

// ---- The P2P sockets of two players, and the server's list of addresses ----------------------------------------------
struct Letter {
    std::vector<u8> bytes;
    u32 addr;
    u16 port;
};
std::mutex mail_mutex;
std::deque<Letter> mail[2][2]; // player, then signaling or control
std::map<std::string, std::pair<u32, u16>> known;
bool joined, ready = true;
u32 lost; // of 100 packets between the two
std::minstd_rand dice;
constexpr u32 Addr[2] = {0x0100000a, 0x0200000a};
constexpr u16 Port[2] = {0x4a0e, 0x4b0e};

template <int P, int Channel>
int Send(const void* data, u32 len, u32 addr, u16 port) {
    if (!joined) Trace("send {} {:x}:{:x} {}", Channel, addr, port, Hex(data, len));
    std::lock_guard lock(mail_mutex);
    if (joined && addr == Addr[1 - P] && port == Port[1 - P] && dice() % 100 >= lost) {
        const auto* b = static_cast<const u8*>(data);
        mail[1 - P][Channel].push_back({{b, b + len}, Addr[P], Port[P]});
    }
    return int(len);
}
template <int P, int Channel>
int Receive(void* buf, u32 len, u32* addr, u16* port) {
    std::lock_guard lock(mail_mutex);
    auto& m = mail[P][Channel];
    if (m.empty()) return -1;
    const Letter l = m.front();
    m.pop_front();
    const u32 n = std::min<u32>(len, u32(l.bytes.size()));
    std::memcpy(buf, l.bytes.data(), n);
    *addr = l.addr;
    *port = l.port;
    return int(n);
}
template <int P>
Sig::Transport::TransportHooks hooks{
    .signaling_send = Send<P, 0>,
    .signaling_recv = Receive<P, 0>,
    .control_send = Send<P, 1>,
    .control_recv = Receive<P, 1>,
    .transport_ready = [] { return ready; },
    .configured_port = []() -> u16 { return 3658; },
    .advertised_addr = []() -> u32 { return 0x04030201; },
    .ensure_transport = [] { return ready; },
    .local_addr = []() -> u32 { return known.contains("*local") ? known["*local"].first : 0; },
};
bool Resolve(std::string_view name, u32* addr, u16* port) {
    if (!joined) Trace("resolve {}", name);
    std::lock_guard lock(mail_mutex);
    const auto it = known.find(std::string(name));
    if (it == known.end()) return false;
    *addr = it->second.first;
    *port = it->second.second;
    return true;
}

PS4_SYSV_ABI void OnEvent(u32 ctx, u32 conn, s32 event, s32 error, void* arg) {
    Trace("event {} {} {} {:x} {:x}", ctx, conn, event, u32(error), u64(arg));
    ++told;
}
PS4_SYSV_ABI void OnMatching(NpMatching2::OrbisNpMatching2ContextId, NpMatching2::OrbisNpMatching2RoomId,
                             NpMatching2::OrbisNpMatching2RoomMemberId, NpMatching2::OrbisNpMatching2Event, s32, void*) {}

OrbisNpId NpIdOf(const char* name) {
    OrbisNpId id{};
    SetNpId(id, name);
    return id;
}
struct World : BbSignalingWorld::SignalingWorld {
    World() {
        relay = Net::RefRelayFor;
        sdk = [] { return given_sdk == -1 ? 0 : u32(given_sdk); };
        mapped = [](u64, u64) { return given_mapped; };
        thread = [](void (*entry)(), s32 priority, u64 stack, u64 affinity) {
            Kernel::PthreadT t{};
            NpCommon::RefThread(&t, BbSignalingWorld::ThreadMain, reinterpret_cast<void*>(entry), priority, stack, affinity, "SceNpSignalingMain");
            return reinterpret_cast<u64>(t);
        };
        join = [](u64 t) { NpCommon::RefJoin(reinterpret_cast<Kernel::PthreadT>(t), nullptr); };
        echo = []() -> u64 {
            const auto s = Net::RefSocket("SceNpSignalingIoctl", Net::ORBIS_NET_AF_INET, Net::ORBIS_NET_SOCK_DGRAM_P2P, 0);
            if (s < 0) return u32(s) | 1ull << 32;
            u8 data[36];
            const u32 r = Net::RefIoctl(s, 0xc02450ca, data);
            Net::RefClose(s);
            return r;
        };
    }
} world;
} // namespace

// ---- What both sides stand on ---------------------------------------------------------------------------------------
REF void ref_sig_reset() {
    auto& s = State();
    s.ResetSig1Data();
    s.peer_transports.clear();
    // With a bucket for each id these go the newest first, as Blood's lists; else nearly always.
    s.contexts.reserve(1000);
    s.connections.reserve(1000);
    s.peer_transports.reserve(1000);
    s.transport_id_seed = 0;
    s.connection_id_seed = 1;
    s.dispatch_queue.clear();
    s.initialized = true;
    NpHandler::GetInstance().GetMatching2ContextManager().Reset();
    NpHandler::GetInstance().GetMatching2State().pending_events.clear();
    BbSignalingWorld::Pc().SetExternalIp(0);
    for (auto& p : mail) for (auto& m : p) m.clear();
    known.clear();
    joined = false;
    ready = true;
    lost = 0;
    trace.clear();
    Sig::Transport::SetTransportHooks(hooks<0>);
    Sig::Transport::SetPeerResolver(Resolve);
    Sig::Transport::SetMatching2Enabled(true);
    Sig::Transport::SetMmServerEndpoint(0x09090909, 0x1234);
}
REF void ref_sig_clock(s64 us) { given_us = us; }
REF const void* ref_sig_hooks(u32 player) { return player ? &hooks<1> : &hooks<0>; }
REF const void* ref_sig_resolver() { return reinterpret_cast<const void*>(Resolve); }
REF const void* ref_sig_world() { return &world; }
REF const void* ref_sig_callback() { return reinterpret_cast<const void*>(OnEvent); }
REF void ref_sig_join(u32 loss) {
    joined = true;
    lost = loss;
}
REF void ref_sig_ready(u32 is) { ready = is; }
REF void ref_sig_arrive(u32 channel, const u8* b, u64 n, u32 addr, u16 port) {
    std::lock_guard lock(mail_mutex);
    mail[0][channel].push_back({{b, b + n}, addr, port});
}
REF void ref_sig_know(const char* name, u32 addr, u16 port) {
    std::lock_guard lock(mail_mutex);
    if (addr) known[name] = {addr, port}; else known.erase(name);
}
// What was sent, asked and told since the last call.
REF u64 ref_sig_trace(char* out, u64 most) {
    std::lock_guard lock(trace_mutex);
    auto& m2 = NpHandler::GetInstance().GetMatching2State();
    for (const auto& e : m2.pending_events)
        trace += fmt::format("matching {} {} {} {:x} {:x}\n", e.ctx_id, e.room_id, e.member_id, u32(e.sig_event), u32(e.error_code));
    m2.pending_events.clear();
    const u64 n = std::min<u64>(most, trace.size());
    std::memcpy(out, trace.data(), n);
    trace.clear();
    return n;
}

// ---- Rooms ----------------------------------------------------------------------------------------------------------
REF u32 ref_sig_m2_context(const char* name, u32 started, u32 callback, u32 self) {
    const auto npid = NpIdOf(name);
    NpMatching2::OrbisNpMatching2ContextId id{};
    if (NpHandler::GetInstance().GetMatching2ContextManager().CreateContext(&npid, 0, &id)) return 0;
    const auto ctx = BbSignalingWorld::Context(id);
    ctx->started = started;
    ctx->signaling_callback = callback ? OnMatching : nullptr;
    ctx->my_member_id = u16(self);
    return id;
}
REF void* ref_sig_m2_at(u32 id) { return BbSignalingWorld::Context(id).get(); }
REF void* ref_sig_m2_name(u32 id) { return BbSignalingWorld::Context(id)->online_id.data; }
REF void ref_sig_room(u32 id, u64 room, u32 type, u32 main) {
    auto cache = NpHandler::GetInstance().LockMatching2Cache(u16(id));
    cache->rooms[room].signaling_type = NpMatching2::OrbisNpMatching2SignalingType(type);
    cache->rooms[room].signaling_main_member = u16(main);
}
REF void ref_sig_member(u32 id, u64 room, u32 member, const char* name, u64 address) {
    auto cache = NpHandler::GetInstance().LockMatching2Cache(u16(id));
    if (!name) {
        cache->rooms[room].members.erase(u16(member));
        return;
    }
    auto& m = cache->rooms[room].members[u16(member)];
    m.np_id = NpIdOf(name);
    m.addr = u32(address);
    m.port = u16(address >> 32);
}
REF u64 ref_sig_peers(char* out, u64 most) {
    std::string s = fmt::format("external {:x}\n", BbSignalingWorld::Pc().GetExternalIp());
    for (u32 id = 1; id <= 10; ++id) {
        if (!BbSignalingWorld::Context(id)) continue;
        auto cache = NpHandler::GetInstance().LockMatching2Cache(u16(id));
        for (const auto& [m, p] : cache->peers)
            s += fmt::format("peer {} {}: {:x}:{:x} member {} conn {} status {} told {} since {} ping {}\n", id, m, p.addr, p.port, p.member_id,
                             p.conn_id, p.status, p.sent_established, p.active_since_us, p.ping_us);
    }
    const u64 n = std::min<u64>(most, s.size());
    std::memcpy(out, s.data(), n);
    return n;
}

// ---- The original's engine ------------------------------------------------------------------------------------------
REF u32 ref_sig_context(const char* name, u32 sdk, u64 arg) {
    Sig::SignalingMutexGuard lock;
    const s32 id = Sig::AllocateContextIdLocked();
    if (id < 0) return 0;
    auto& c = State().contexts[id];
    c.callback = OnEvent;
    c.callback_arg = reinterpret_cast<void*>(arg);
    c.active = true;
    c.owner_npid = NpIdOf(name);
    c.owner_online_id = c.owner_npid.handle;
    c.compiled_sdk_version = sdk;
    c.activate_budget_us = Sig::kActivateBudgetMaxUs;
    c.activate_last_update_us = Sig::NowUs();
    return id;
}
REF void ref_sig_context_drop(u32 id) {
    Sig::SignalingMutexGuard lock;
    Sig::RemoveContextConnectionsLocked(s32(id));
    State().contexts.erase(s32(id));
}
REF void ref_sig_run(u32 what) {
    switch (what) {
    case 0: Run::DrainControlPackets(); Run::DrainSignalingPackets(); break;
    case 1: Run::StepPendingConnections(); break;
    case 2: Run::SendEchoPings(); break;
    case 3: Run::SyncMatching2Peers(); break;
    case 4: Trace("published {}", Run::PublishSignalingInfo()); break;
    case 5: Run::ProcessPendingActivations(); break;
    case 6: Run::AddContextRef(); break;
    case 7: Run::ReleaseContextRef(); break;
    case 8: Run::Start(); break;
    case 9: Run::Stop(); break;
    }
}
REF void ref_sig_note_published(u32 n) { Trace("published {}", n); }
REF u32 ref_sig_activate(u32 ctx, const OrbisNpId* npid, s32* out) { return u32(Run::ActivateSig1(s32(ctx), *npid, npid->handle, out)); }
REF void ref_sig_end(u32 id, u32 deactivate) { deactivate ? Run::DeactivateSig1(s32(id)) : Run::TerminateSig1(s32(id)); }
REF void ref_sig_wanted(const char* name, u64 n, u32 addr, u16 port) { Run::HandlePeerConnectRequest({name, n}, addr, port); }
REF void ref_sig_meet(u32 id) { Run::StartMatching2(*BbSignalingWorld::Context(id)); }
REF void ref_sig_leave(u32 id, u64 room, u32 error) { Run::StopMatching2(*BbSignalingWorld::Context(id), room, s32(error)); }
REF void ref_sig_leave_peer(u32 transport) { Run::StopMatching2Peer(s32(transport)); }
REF u32 ref_sig_ipv4(const char* s, u64 n) { return Sig::ParseIpv4Nbo(std::string(s, n)); }

// ---- The game's functions -------------------------------------------------------------------------------------------
// The library as before its start, with the runtime's threads counted as running.
REF void ref_sig_unused() {
    auto& s = State();
    s.initialized = false;
    s.connection_id_seed = 1;
    s.context_refs = 1000;
    if (!s.runtime_thread.joinable()) s.runtime_thread = std::thread([] {});
    Net::echo_socket = 7;
    Net::echo_ioctl = 0;
    told = 0;
}
REF void ref_sig_used() {
    auto& s = State();
    s.context_refs = 0;
    if (s.runtime_thread.joinable()) s.runtime_thread.join();
    run_threads = false;
    Sig::Helpers::ShutdownRuntime();
    Sig::Helpers::ShutdownSignalingHeap();
    s.dispatch_stop = false;
}
REF void ref_sig_given(u32 what, u64 value) {
    switch (what) {
    case 0: Net::echo_socket = int(value); break;
    case 1: Net::echo_ioctl = int(value); break;
    case 2: given_sdk = s32(value); break;
    case 3: given_mapped = value; break;
    case 4: run_threads = value; break;
    case 5: State().connection_id_seed = u32(value); break;
    }
}
REF u32 ref_sig_told() { return told; }
REF u32 ref_sig_initialize(u64 memory, s32 priority, s32 affinity, u64 stack) { return Sig::sceNpSignalingInitialize(memory, priority, affinity, stack); }
REF u32 ref_sig_terminate() { return Sig::sceNpSignalingTerminate(); }
REF u32 ref_sig_create(const void* npid, void* callback, void* arg, s32* out) { return Sig::sceNpSignalingCreateContext(npid, callback, arg, out); }
REF u32 ref_sig_delete(s32 ctx) { return Sig::sceNpSignalingDeleteContext(ctx); }
// The arguments are below the frame, as in the adapter for Blood.
REF u32 ref_sig_activate_call(const u64* frame) {
    given_frame = frame;
    given_caller = reinterpret_cast<const void*>(frame[1]);
    return Sig::sceNpSignalingActivateConnection(s32(frame[-1]), reinterpret_cast<const void*>(frame[-2]), reinterpret_cast<s32*>(frame[-3]));
}
REF u32 ref_sig_deactivate(s32 ctx, s32 conn) { return Sig::sceNpSignalingDeactivateConnection(ctx, conn); }
REF u32 ref_sig_status(s32 ctx, s32 conn, u32* status, u32* addr, u16* port) { return Sig::sceNpSignalingGetConnectionStatus(ctx, conn, status, addr, port); }

// Contexts, connections and transports in order of their ids, what waits for an address, and the queued events.
REF u64 ref_sig_state(char* out, u64 most) {
    auto& st = State();
    std::string s;
    for (u32 id = 1; id <= 8; ++id)
        if (const auto it = st.contexts.find(s32(id)); it != st.contexts.end())
            s += fmt::format("context {} {} budget {} at {}\n", id, Sig::OnlineIdToString(it->second.owner_online_id), it->second.activate_budget_us,
                             it->second.activate_last_update_us);
    for (const auto& [id, c] : std::map(st.connections.begin(), st.connections.end()))
        s += fmt::format("connection {} context {} transport {} status {} {} us {} peer {} told {} {} {}\n", id, c.ctx_id, c.transport_id, c.status,
                         Sig::OnlineIdToString(c.online_id), int(c.locally_activated), int(c.peer_activated), int(c.peer_activated_fired),
                         int(c.sig1_established_event_fired), int(c.mutual_fired));
    for (const auto& [id, t] : std::map(st.peer_transports.begin(), st.peer_transports.end())) {
        s += fmt::format("transport {} state {} {:x}:{:x} {} from {} up {} relayed {} pinged {} heard {} shook {} began {} trips", id, int(t.state), t.addr,
                         t.port, Sig::OnlineIdToString(t.online_id), Sig::OnlineIdToString(t.local_online_id), int(t.transport_established_fired),
                         int(t.relayed), t.last_echo_ping_us, t.last_peer_rx_us, t.last_handshake_send_us, t.handshake_start_us);
        for (const s32 v : t.probe_rtt_samples) s += fmt::format(" {:x}", u32(v));
        s += "\n";
    }
    for (const auto& a : st.pending_activations) s += fmt::format("waits {} {} {}\n", a.conn_id, a.peer_online_id, int(a.start_handshake));
    for (const auto& [at, e] : st.dispatch_queue) s += fmt::format("queued {} {} {} {:x}\n", e.ctx_id, e.conn_id, e.event_type, e.error_code);
    st.dispatch_queue.clear();
    const u64 n = std::min<u64>(most, s.size());
    std::memcpy(out, s.data(), n);
    return n;
}
