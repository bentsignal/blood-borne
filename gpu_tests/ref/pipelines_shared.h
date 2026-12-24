// What ref/pipelines.cpp lends to ref/shader_hle.cpp.
#pragma once
#include <string>
#include "common/types.h"
namespace Vulkan { class Scheduler; }
struct PipelinesShared {
    std::string &seen;  // what the recorders wrote
    bool &quiet;        // they write nothing, for the times
    u64 &next_handle;
    u64 &checks, &bad;
    Vulkan::Scheduler &scheduler;
    u64 device;
    void (*same)(const std::string &what, const std::string &ours, const std::string &theirs);
    std::string (*said)(); // what was logged since the last time
    int &make_fails;    // the VkResult of making a pipeline
};
PipelinesShared SharePipelines();
