/* Functions of Blood's that the tests' C++ calls: each file names its own (port.h, port_gpu.h), and a test gives their
 * addresses. */
#include "port.h"
#include <string.h>
static void (*restart)(void);
void host_set_restart(void (*f)(void)) { restart = f; }
void runtime_restart(void) { restart(); }
static PortSlot *ports;
void host_port_add(PortSlot *slot) { slot->next = ports; ports = slot; }
/* 0 when no C code wants a function of this name. */
int host_set_port(const char *name, void *function) {
    int found = 0; /* several files may want the same one */
    for (PortSlot *p = ports; p; p = p->next) if (!strcmp(p->name, name)) { *p->at = function; found = 1; }
    return found;
}
/* The first function without an address, or NULL. */
const char *host_port_missing(void) {
    for (PortSlot *p = ports; p; p = p->next) if (!*p->at) return p->name;
    return 0;
}
