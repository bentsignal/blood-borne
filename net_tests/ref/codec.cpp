// The original's door for net_tests/codec.blood.
#include "ref.h"
#include "core/net/p2p_codec.h"
using namespace Core::Net::P2P;
std::shared_ptr<Keyring> keys = std::make_shared<Keyring>();
static FramingCodec codec{keys};
static Endpoint Player(u64 player) {
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = u32(player);
    in.sin_port = u16(player >> 32);
    return Endpoint::FromSockaddr(reinterpret_cast<sockaddr *>(&in), sizeof(in));
}
REF void ref_codec_key_add(u64 player, const KeyEntry *entry) { keys->AddPeerKey(Player(player), *entry); }
REF u64 ref_codec_key_release(u64 player, const P2PKey *key, u32 number) { return keys->ReleasePeerKey(Player(player), *key, u8(number)); }
REF void ref_codec_keys_remove(u32 number) { keys->RemoveKeysWithId(u8(number)); }
REF void ref_codec_common_set(u32 wildcard, const P2PKey *key) {
    const auto k = key ? std::optional{*key} : std::nullopt;
    wildcard ? keys->SetWildcardKey(k) : keys->SetDefaultKey(k);
}
REF u64 ref_codec_common_get(u32 wildcard, P2PKey *to) {
    const auto k = wildcard ? keys->GetWildcardKey() : keys->GetDefaultKey();
    *to = k.value_or(P2PKey{});
    return k.has_value();
}
REF void ref_codec_id_set(const u8 *value) {
    keys->SetCommunicationId(value ? std::optional{DeriveCommunicationId(std::span<const u8, 16>(value, 16))} : std::nullopt);
}
/// Kind and ports; the content goes to `to`, its length to `n`.
REF u64 ref_codec_read(const u8 *at, u64 size, u64 player, u8 *to, u64 *n) {
    const auto d = codec.Decode({at, size}, Player(player));
    *n = d.payload.size();
    memcpy(to, d.payload.data(), d.payload.size());
    return u64(d.kind) | u64(d.src_vport) << 32 | u64(d.dst_vport) << 48;
}
REF u64 ref_codec_write(u64 what, const u8 *at, u64 n, u64 player, u8 *to) {
    const Protection p{(what & 256) != 0, (what & 512) != 0};
    const auto e = Player(player);
    const auto b = u8(what) == 1 ? codec.EncodeStream({at, n}, e, p)
                 : u8(what) == 2 ? codec.EncodeDatagram(u16(what >> 32), u16(what >> 48), {at, n}, e, p) : codec.EncodeSignaling({at, n}, e);
    memcpy(to, b.data(), b.size());
    return b.size();
}
REF u64 ref_codec_addresses(u64 player) {
    const auto p = codec.StreamPseudoHeader(Player(player));
    u32 local, remote;
    memcpy(&local, p.local.data(), 4);
    memcpy(&remote, p.remote.data(), 4);
    return local | u64(remote) << 32;
}
