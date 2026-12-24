// The doors of commands.cpp once more, behind them the glue and Blood's command queues.
#define SIDE(name) name##BloodSide
#define DOOR(name) blood_commands_##name
#define PORTED
#define IRQ_SIGNAL(id) (Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(id)), 0)
#include "port_gpu.h"
#include "commands.cpp"
