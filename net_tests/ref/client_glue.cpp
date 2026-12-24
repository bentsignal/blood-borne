// The same doors as in client.cpp, `glue_client_...`, but behind the class is Blood's client by its glue. `glue_give` hands
// over Blood's functions (net.ports()), as the loader does for bbhost.dll.
#define ShadNet ShadNetOfBlood
#define CLIENT_DOOR(name) glue_client_##name
#include "client_class.h"
#include "client.cpp"
extern "C" int host_set_port(const char *name, void *function);
REF int glue_give(const char *name, void *function) { return host_set_port(name, function); }
