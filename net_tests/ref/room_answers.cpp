// The original's door for net_tests/room_answers.blood.
#include "ref.h"
#include "core/libraries/np/np_matching2/np_matching2_internal.h"
#include "core/libraries/np/np_matching2/np_matching2_signaling.h"
#include "shadnet.pb.h"
using namespace Libraries::Np::NpMatching2;
static CallbackPayload payload;
template <class M> static void *answer(void *(*build)(ContextObject &, CallbackPayload &, const M &), ContextObject *ctx, const char *b, u64 n) {
    M m;
    return m.ParseFromArray(b, int(n)) ? build(*ctx, payload, m) : nullptr;
}
/// Good until the next call.
REF void *ref_rooms_answer(u32 kind, ContextObject *ctx, const char *b, u64 n) {
    switch (kind) {
    case 0: return answer(BuildCreateJoinRoomPayload, ctx, b, n);
    case 1: return answer(BuildLeaveRoomPayload, ctx, b, n);
    case 2: return answer(BuildGetWorldInfoListPayload, ctx, b, n);
    case 3: return answer(BuildSearchRoomPayload, ctx, b, n);
    }
    return BuildSignalingGetPingInfoPayload(*ctx, payload, *reinterpret_cast<const u64 *>(b));
}
