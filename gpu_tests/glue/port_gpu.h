// The original's classes with their functions in Blood, for tests that drive them as the original's C++ does. A file here
// defines every function of the original's file that it replaces; the linker then leaves the original's object in
// libbbgpu.a alone. ("duplicate symbol" from the linker means one is missing here.)
#pragma once
extern "C" {
typedef struct PortSlot { const char *name; void **at; struct PortSlot *next; } PortSlot;
void host_port_add(PortSlot *slot);
}
// BLOOD(u32, gpu_example, (u32 a, u64 b)) declares a function that Blood gives by this name (gpu_tests/ports.blood).
#define BLOOD(result, name, parameters)                                                                          \
    static result(*name) parameters;                                                                             \
    __attribute__((constructor)) static void name##_add() {                                                      \
        static PortSlot slot = {#name, (void **)&name, nullptr};                                                 \
        host_port_add(&slot);                                                                                    \
    }
