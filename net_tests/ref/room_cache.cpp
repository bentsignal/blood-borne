// What the matching rooms and their members are, as the server told us: std::map's, which signaling_handler.cpp walks
// too. Blood reaches them through these (net/room_cache.blood). The tests' DLL has them for the original's.
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_matching2/np_matching2_internal.h"
using namespace Libraries::Np;
using namespace Libraries::Np::NpMatching2;
using Guard = NpHandler::Matching2CacheGuard;
#define HOST extern "C" __declspec(dllexport)

HOST Guard *host_rooms_lock(u16 context) { return new Guard(NpHandler::GetInstance().LockMatching2Cache(context)); }
HOST void host_rooms_unlock(Guard *c) { delete c; }
// Of one context, or of all with 0.
HOST void host_rooms_forget(u16 context) {
    if (context) NpHandler::GetInstance().ResetMatching2Cache(context);
    else NpHandler::GetInstance().ResetMatching2Caches();
}

enum How { Find, Fresh, Drop, FindOrMake };
template <class M> static typename M::mapped_type *in(M &m, typename M::key_type key, int how) {
    if (how == Drop) { m.erase(key); return nullptr; }
    if (how == Fresh) { auto &v = m[key]; v = {}; return &v; }
    if (how == FindOrMake) return &m[key];
    const auto it = m.find(key);
    return it == m.end() ? nullptr : &it->second;
}
// The first with a key of at least `from`.
template <class M> static typename M::mapped_type *next(M &m, u64 from, u64 *key) {
    const auto it = from > std::numeric_limits<typename M::key_type>::max() ? m.end() : m.lower_bound(typename M::key_type(from));
    if (it == m.end()) return nullptr;
    *key = it->first;
    return &it->second;
}
HOST RoomCache *host_rooms_room(Guard *c, u64 id, int how) { return in((*c)->rooms, id, how); }
HOST RoomCache *host_rooms_room_next(Guard *c, u64 from, u64 *id) { return next((*c)->rooms, from, id); }
HOST PeerInfo *host_rooms_peer(Guard *c, u16 id, int how) { return in((*c)->peers, id, how); }
HOST PeerInfo *host_rooms_peer_next(Guard *c, u64 from, u64 *id) { return next((*c)->peers, from, id); }
HOST void host_rooms_no_peers(Guard *c) { (*c)->peers.clear(); }
HOST MemberCache *host_rooms_member(RoomCache *r, u16 id, int how) { return in(r->members, id, how); }
HOST MemberCache *host_rooms_member_next(RoomCache *r, u64 from, u64 *id) { return next(r->members, from, id); }
HOST OrbisNpMatching2RoomGroup *host_rooms_group(RoomCache *r, u8 id, int how) { return in(r->groups, id, how); }
HOST OrbisNpMatching2RoomGroup *host_rooms_group_next(RoomCache *r, u64 from, u64 *id) { return next(r->groups, from, id); }
HOST MemberBinCache *host_rooms_bin(MemberCache *m, u16 id, int how) { return in(m->bins, id, how); }
HOST MemberBinCache *host_rooms_bin_next(MemberCache *m, u64 from, u64 *id) { return next(m->bins, from, id); }
HOST const u8 *host_rooms_bin_data(MemberBinCache *b, u64 *n) { *n = b->data.size(); return b->data.data(); }
HOST void host_rooms_bin_put(MemberBinCache *b, const u8 *data, u64 n) { b->data.assign(data, data + n); }
