// The doors of copy.cpp once more, behind them the glue and Blood's copy threads.
#define BbCopy BbCopyGlue
#define DOOR(name) glue_copy_##name
#include "../glue/bbport_copy.cpp"
#include "copy.cpp"
extern "C" int host_set_port(const char *name, void *function);
REF int ref_set_port(const char *name, void *function) { return host_set_port(name, function); }
