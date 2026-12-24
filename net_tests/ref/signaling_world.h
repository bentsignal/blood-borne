// What signaling (net/signaling.blood) needs of the online side that is still C++: matching's contexts, rooms and
// peers (np_matching2_internal.cpp, np_handler.cpp), our address as others see it, the relay. Also included by
// net_tests/ref/signaling.cpp. The functions on matching's cache are those of signaling_handler.cpp, whose names and
// lines they keep in the log.
#pragma once
#include <algorithm>
#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_p2p.h"
#include "core/libraries/net/net_util.h"
#include "core/libraries/np/np_common.h"
#include "core/libraries/np/np_error.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_matching2/np_matching2_internal.h"
#include "core/libraries/np/np_matching2/np_matching2_signaling.h"
#include "core/memory.h"

namespace BbSignalingWorld {
using namespace Libraries;
using namespace Libraries::Np;
using NpMatching2::ContextManager;
using NpMatching2::ContextObject;
using NpMatching2::OrbisNpMatching2ContextId;
using NpMatching2::OrbisNpMatching2RoomId;
using NpMatching2::OrbisNpMatching2RoomMemberId;
constexpr s64 EstablishDelayUs = 1'000'000;
constexpr s32 Inactive = 0, Pending = 1, Active = 2;

inline std::shared_ptr<ContextObject> Context(u32 id) {
    return NpHandler::GetInstance().GetMatching2ContextManager().Get(OrbisNpMatching2ContextId(id));
}

// The owners of the contexts that are started, 16 bytes each. Room for 10.
inline u32 Contexts(char* names) {
    u32 n = 0;
    for (u32 id = 1; id <= ContextManager::kMaxContexts; ++id) {
        if (auto ctx = Context(id); ctx && ctx->started) {
            std::memcpy(names + 16 * n++, ctx->online_id.data, 16);
        }
    }
    return n;
}

inline OrbisNpMatching2RoomId RoomOf(const NpMatching2::Matching2ContextCache& cache, OrbisNpMatching2RoomMemberId member) {
    for (const auto& [id, room] : cache.rooms) {
        if (room.members.contains(member)) {
            return id;
        }
    }
    return 0;
}

// Every member that has a transport, 4 words each: context and transport, room, member. Returns how many there are;
// writes at most `most`. Called under signaling's lock.
inline u64 Peers(u64* rows, u64 most) {
    u64 n = 0;
    for (u32 id = 1; id <= ContextManager::kMaxContexts; ++id) {
        auto ctx = Context(id);
        if (!ctx || !ctx->signaling_callback) {
            continue;
        }
        auto cache = NpHandler::GetInstance().LockMatching2Cache(ctx->ctx_id);
        for (const auto& [member, peer] : cache->peers) {
            const u64 room = peer.conn_id != 0 ? RoomOf(*cache.operator->(), member) : 0;
            if (room == 0) {
                continue;
            }
            if (n < most) {
                rows[n * 4] = ctx->ctx_id | u64(u32(peer.conn_id)) << 32;
                rows[n * 4 + 1] = room;
                rows[n * 4 + 2] = member;
                rows[n * 4 + 3] = 0;
            }
            ++n;
        }
    }
    return n;
}

// The same row, now with port and status above the member, and address and round trip.
inline void SyncMatching2Peers(const u64* row, s64 now_us) {
    const s32 transport = s32(row[0] >> 32), status = s32(row[2] >> 32);
    const u16 member = u16(row[2]), port = u16(row[2] >> 16);
    const u32 addr = u32(row[3]);
    auto ctx = Context(u16(row[0]));
    if (!ctx || !ctx->signaling_callback) {
        return;
    }
    auto cache = NpHandler::GetInstance().LockMatching2Cache(ctx->ctx_id);
    auto& peer = cache->peers[member];
    peer.conn_id = transport;
    peer.member_id = member;
    peer.addr = addr;
    peer.port = port;
    peer.ping_us = u32(row[3] >> 32);
    peer.status = status;
    if (peer.status != Active) {
        peer.active_since_us = 0;
    } else if (!peer.sent_established) {
        // Report pending (status and event) until the establish delay has passed.
        if (peer.active_since_us == 0) {
            peer.active_since_us = now_us;
        }
        if (now_us - peer.active_since_us < EstablishDelayUs) {
            peer.status = Pending;
        }
    }
    if (peer.status == Active && !peer.sent_established) {
        peer.sent_established = true;
        NpMatching2::QueueMatching2SignalingEvent(*ctx, row[1], member, NpMatching2::ORBIS_NP_MATCHING2_SIGNALING_EVENT_ESTABLISHED,
                                                  ORBIS_OK);
        const u32 ctx_id = ctx->ctx_id;
#line 1258 "signaling_handler.cpp"
        LOG_INFO(Lib_NpMatching2, "Matching2 signaling established: ctx={} room={} member={} addr={:#x}:{}", ctx_id, row[1], member, addr, Net::sceNetNtohs(port));
#line 118 "signaling_world.h"
    }
}

// The transport has ended: so have the peers that use it, and the game is told.
inline void Dead(s32 transport, s32 error) {
    for (u32 id = 1; id <= ContextManager::kMaxContexts; ++id) {
        auto ctx = Context(id);
        if (!ctx) {
            continue;
        }
        auto cache = NpHandler::GetInstance().LockMatching2Cache(ctx->ctx_id);
        for (auto& [member, peer] : cache->peers) {
            if (peer.conn_id != transport) {
                continue;
            }
            peer.status = Inactive;
            peer.sent_established = false;
            peer.active_since_us = 0;
            if (const auto room = RoomOf(*cache.operator->(), member)) {
                NpMatching2::QueueMatching2SignalingEvent(*ctx, room, member, NpMatching2::ORBIS_NP_MATCHING2_SIGNALING_EVENT_DEAD,
                                                          error);
            }
        }
    }
}

inline bool ShouldConnect(const NpMatching2::RoomCache& room, OrbisNpMatching2RoomMemberId self, OrbisNpMatching2RoomMemberId peer) {
    if (peer == 0 || peer == self || room.signaling_type == NpMatching2::ORBIS_NP_MATCHING2_SIGNALING_TYPE_NONE) {
        return false;
    }
    if (room.signaling_type == NpMatching2::ORBIS_NP_MATCHING2_SIGNALING_TYPE_STAR && room.signaling_main_member != 0) {
        return self == room.signaling_main_member || peer == room.signaling_main_member;
    }
    return true;
}

// The members that this context shall connect to, 4 words each: member and port, address, online ID.
inline u64 Targets(const ContextObject* ctx, u64, u64* rows, u64 most) {
    u64 n = 0;
    auto cache = NpHandler::GetInstance().LockMatching2Cache(ctx->ctx_id);
    for (const auto& [room_id, room] : cache->rooms) {
        for (const auto& [id, member] : room.members) {
            if (!ShouldConnect(room, ctx->my_member_id, id)) {
                continue;
            }
            if (n < most) {
                rows[n * 4] = id | u64(member.port) << 16;
                rows[n * 4 + 1] = member.addr;
                std::memcpy(&rows[n * 4 + 2], member.np_id.handle.data, 16);
            }
            ++n;
        }
    }
    return n;
}

// A member has a transport now. A row as in SyncMatching2Peers, without room and round trip.
inline void PeerNew(const u64* row, u64) {
    const u16 member = u16(row[2]);
    auto cache = NpHandler::GetInstance().LockMatching2Cache(u16(row[0]));
    auto& peer = cache->peers[member];
    peer.conn_id = s32(row[0] >> 32);
    peer.member_id = member;
    peer.addr = u32(row[3]);
    peer.port = u16(row[2] >> 16);
    peer.status = s32(row[2] >> 32);
}

// The transports of a room's members.
inline u64 Members(u64 ctx_id, OrbisNpMatching2RoomId room_id, u64* rows, u64 most) {
    u64 n = 0;
    auto cache = NpHandler::GetInstance().LockMatching2Cache(OrbisNpMatching2ContextId(ctx_id));
    const auto room = cache->rooms.find(room_id);
    if (room == cache->rooms.end()) {
        return 0;
    }
    for (const auto& [id, member] : room->second.members) {
        const auto peer = cache->peers.find(id);
        if (peer != cache->peers.end() && peer->second.conn_id != 0) {
            if (n < most) {
                rows[n] = u32(peer->second.conn_id);
            }
            ++n;
        }
    }
    return n;
}

inline NetUtil::NetUtilInternal& Pc() { return *Common::Singleton<NetUtil::NetUtilInternal>::Instance(); }

inline u32 Sdk() {
    s32 version = 0;
    return Kernel::sceKernelGetCompiledSdkVersion(&version) < 0 ? 0 : u32(version);
}
inline bool Mapped(u64 at, u64 n) { return Core::Memory::Instance()->IsValidMapping(at, n); }

// A guest thread, which may call the game, for a function of Blood's.
inline PS4_SYSV_ABI void* ThreadMain(void* entry) {
    reinterpret_cast<void (*)()>(entry)();
    return nullptr;
}
inline u64 Thread(void (*entry)(), s32 priority, u64 stack, u64 affinity) {
    Kernel::PthreadT thread{};
    NpCommon::sceNpCreateThread(&thread, ThreadMain, reinterpret_cast<void*>(entry), priority, stack, affinity, "SceNpSignalingMain");
    return reinterpret_cast<u64>(thread);
}
inline void Join(u64 thread) { NpCommon::sceNpJoinThread(reinterpret_cast<Kernel::PthreadT>(thread), nullptr); }

// Makes a P2P socket and with it our UDP port, and asks it something of which only the result counts.
inline u64 Echo() {
    const auto s = Net::sceNetSocket("SceNpSignalingIoctl", Net::ORBIS_NET_AF_INET, Net::ORBIS_NET_SOCK_DGRAM_P2P, 0);
    if (s < 0) {
        return u32(s) | 1ull << 32;
    }
    u8 data[36]{};
    const u32 result = Net::sceNetIoctl(s, 0xc02450ca, data);
    Net::sceNetSocketClose(s);
    return result;
}

// WORLD_... in net/signaling.blood and signaling_calls.blood.
struct SignalingWorld {
    u32 (*contexts)(char*) = Contexts;
    u64 (*peers)(u64*, u64) = Peers;
    void (*peer_is)(const u64*, s64) = SyncMatching2Peers;
    void (*dead)(s32, s32) = Dead;
    u64 (*targets)(const ContextObject*, u64, u64*, u64) = Targets;
    void (*peer_new)(const u64*, u64) = PeerNew;
    u64 (*members)(u64, OrbisNpMatching2RoomId, u64*, u64) = Members;
    u32 (*external)() = [] { return Pc().GetExternalIp(); };
    void (*set_external)(u32) = [](u32 address) { Pc().SetExternalIp(address); };
    void (*relay)(u32) = Net::UseP2PRelayFor;
    u32 (*sdk)() = Sdk;
    bool (*mapped)(u64, u64) = Mapped;
    u64 (*thread)(void (*)(), s32, u64, u64) = Thread;
    void (*join)(u64) = Join;
    u64 (*echo)() = Echo;
};
} // namespace BbSignalingWorld
