// The original's door for net_tests/probe.blood.
#include "ref.h"
#include "shadnet/server_probe.h"
REF u64 ref_probe(const char *host, u16 port, u32 ms) {
    const auto r = ShadNet::ProbeServer(host, port, ms);
    return u64(r.server_version) << 32 | u64(r.result);
}
