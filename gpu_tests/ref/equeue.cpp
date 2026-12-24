// The original's event queues. A null queue answers 9.
#include "core/libraries/kernel/equeue.h"
#define REF extern "C" __declspec(dllexport)
namespace Libraries::Kernel {
int PS4_SYSV_ABI sceKernelCreateEqueue(OrbisKernelEqueue *eq, const char *name);
int PS4_SYSV_ABI sceKernelDeleteEqueue(OrbisKernelEqueue eq);
int PS4_SYSV_ABI sceKernelWaitEqueue(OrbisKernelEqueue eq, OrbisKernelEvent *ev, int num, int *out, OrbisKernelUseconds *timo);
} // namespace Libraries::Kernel
using namespace Libraries::Kernel;
REF u32 ref_equeue_create(OrbisKernelEqueue *eq, const char *name) { return sceKernelCreateEqueue(eq, name); }
REF u32 ref_equeue_delete(OrbisKernelEqueue eq) { return sceKernelDeleteEqueue(eq); }
REF u32 ref_equeue_wait(OrbisKernelEqueue eq, OrbisKernelEvent *ev, int num, int *out, OrbisKernelUseconds *timo) {
    return sceKernelWaitEqueue(eq, ev, num, out, timo);
}
REF u32 ref_equeue_add(OrbisKernelEqueue eq, u64 ident, u32 filter, u32 flags, void *udata) {
    auto *q = GetEqueue(eq);
    if (!q) return 9;
    EqueueEvent e{};
    e.event.ident = ident;
    e.event.filter = OrbisKernelEvent::Filter(s16(filter));
    e.event.flags = u16(flags);
    e.event.data = ident;
    e.event.udata = udata;
    return q->AddEvent(e);
}
REF u32 ref_equeue_remove(OrbisKernelEqueue eq, u64 ident, u32 filter) {
    auto *q = GetEqueue(eq);
    return q ? q->RemoveEvent(ident, s16(filter)) : 9;
}
REF u32 ref_equeue_trigger(OrbisKernelEqueue eq, u64 ident, u32 filter, void *data) {
    auto *q = GetEqueue(eq);
    return q ? q->TriggerEvent(ident, s16(filter), data) : 9;
}
