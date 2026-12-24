/* A function of the runtime that is Blood's, for C and C++ (runtime.c). */
#ifndef BB_HOST_PORT_H
#define BB_HOST_PORT_H
#include "runtime.h"
typedef struct PortSlot { const char *name; void **at; struct PortSlot *next; } PortSlot;
void host_port_add(PortSlot *slot);
/* PORT(int, runtime_example, (const char *a, int b), (a, b)) */
#define PORT(result, name, parameters, arguments) \
    static result (*name##_at) parameters; \
    result name parameters { return name##_at arguments; } \
    __attribute__((constructor)) static void name##_add(void) { \
        static PortSlot slot={#name,(void **)&name##_at,0}; host_port_add(&slot); }
#endif
