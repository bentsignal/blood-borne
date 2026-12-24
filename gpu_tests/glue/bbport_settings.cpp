// shim/bbport_settings.cpp is gpu/settings.blood now. The values lie in Blood's memory; C++ reads them there.
#include "port_gpu.h"
#include "common/types.h"
#include "bbport_settings.h"
namespace BbSettings {
static Values *gpu_settings_values;
__attribute__((constructor)) static void gpu_settings_values_add() {
    static PortSlot slot = {"gpu_settings_values", (void **)&gpu_settings_values, nullptr};
    host_port_add(&slot);
}
static_assert(sizeof(Values) == 408); // gpu/layouts/settings.txt
Values &Get() { return *gpu_settings_values; }
} // namespace BbSettings
