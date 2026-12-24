// FLAGS OF video_core/renderer_vulkan/vk_instance.cpp
// The device's doors for gpu_tests/device.blood, and a driver that is not there: `ref_mock` puts it in the place of
// the real one for both sides, with GPUs, extensions, features and queues made from a number, and writes down what
// it is asked to make.
#include "video_core/renderer_vulkan/vk_common.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <vk_mem_alloc.h>
#define private public
#include "video_core/renderer_vulkan/vk_instance.h"
#undef private
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_checkpoints.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#define REF extern "C" __declspec(dllexport)
using namespace Vulkan;

// Numbers from the seed and a question: the same question has the same answer on both sides.
static u64 seed;
static u32 pick(u64 a, u64 b = 0) {
    u64 x = seed * 0x9e3779b97f4a7c15ull ^ a * 0xc2b2ae3d27d4eb4full ^ b * 0x165667b19e3779f9ull;
    x ^= x >> 31; x *= 0x9e3779b97f4a7c15ull; x ^= x >> 29; x *= 0xbf58476d1ce4e5b9ull; x ^= x >> 32;
    return u32(x);
}
static bool chance(u32 percent, u64 a, u64 b = 0) { return pick(a, b) % 100 < percent; }
static u64 text_number(const char *s) { u64 h = 5381; while (*s) h = h * 33 + u8(*s++); return h; }

static std::string made; // what the driver was asked to make
static std::mutex made_mutex;
void mock_note(const char *format, ...) {
    char line[1024]; va_list v; va_start(v, format); vsnprintf(line, sizeof(line), format, v); va_end(v);
    std::scoped_lock lk{made_mutex};
    made += line;
}
static std::string said; // by the thread that uses a scheduler, apart from what its recorder does meanwhile
void mock_say(const char *format, ...) {
    char line[1024]; va_list v; va_start(v, format); vsnprintf(line, sizeof(line), format, v); va_end(v); said += line;
}
#define note mock_note
void *mock_command(const char *name); // scheduler.cpp: the functions a scheduler calls

struct Kind { u32 type; u32 bytes; const char *name; };
#define KIND(T) {u32(vk::T::structureType), sizeof(vk::T), #T}
#define ODD(T) {u32(vk::T::structureType), sizeof(vk::T) - 4, #T} // an odd number of fields: the last word is padding
static const Kind kinds[] = {
    ODD(PhysicalDeviceFeatures2), KIND(PhysicalDeviceVulkan11Features), ODD(PhysicalDeviceVulkan12Features),
    ODD(PhysicalDeviceVulkan13Features), ODD(PhysicalDeviceRobustness2FeaturesEXT),
    ODD(PhysicalDeviceExtendedDynamicState3FeaturesEXT), KIND(PhysicalDevicePrimitiveTopologyListRestartFeaturesEXT),
    KIND(PhysicalDeviceShaderAtomicFloat2FeaturesEXT), KIND(PhysicalDeviceWorkgroupMemoryExplicitLayoutFeaturesKHR),
    KIND(PhysicalDeviceImage2DViewOf3DFeaturesEXT), KIND(PhysicalDeviceShaderClockFeaturesKHR),
    KIND(PhysicalDeviceComputeShaderDerivativesFeaturesKHR), KIND(PhysicalDeviceShaderMixedFloatDotProductFeaturesVALVE),
    ODD(PhysicalDeviceMutableDescriptorTypeFeaturesEXT), KIND(PhysicalDeviceDescriptorBufferFeaturesEXT),
    KIND(PhysicalDeviceCooperativeMatrixFeaturesKHR), KIND(PhysicalDeviceShaderFloat8FeaturesEXT),
    KIND(PhysicalDeviceFaultFeaturesEXT), ODD(PhysicalDevicePresentIdFeaturesKHR), ODD(PhysicalDeviceAntiLagFeaturesAMD),
    ODD(PhysicalDeviceFragmentShadingRateFeaturesKHR), KIND(PhysicalDeviceCustomBorderColorFeaturesEXT),
    ODD(PhysicalDeviceDepthClipControlFeaturesEXT), ODD(PhysicalDeviceDepthClipEnableFeaturesEXT),
    ODD(PhysicalDeviceVertexInputDynamicStateFeaturesEXT), ODD(PhysicalDeviceFragmentShaderBarycentricFeaturesKHR),
    KIND(PhysicalDeviceProvokingVertexFeaturesEXT), KIND(PhysicalDeviceVertexAttributeDivisorFeatures),
    ODD(PhysicalDeviceMaintenance5FeaturesKHR), ODD(PhysicalDeviceMaintenance6FeaturesKHR),
    ODD(PhysicalDeviceMaintenance8FeaturesKHR), ODD(PhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT),
    ODD(PhysicalDeviceAttachmentFeedbackLoopDynamicStateFeaturesEXT), ODD(PhysicalDeviceImageViewMinLodFeaturesEXT),
    KIND(PhysicalDeviceVulkan11Properties), KIND(PhysicalDeviceVulkan12Properties), KIND(PhysicalDeviceVulkan13Properties),
    KIND(PhysicalDevicePushDescriptorPropertiesKHR),
};
static const Kind *kind_of(u32 type) { for (const auto &k : kinds) if (k.type == type) return &k; return nullptr; }

static const char *const device_extensions[] = {
    "VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_EXT_vertex_attribute_divisor", "VK_EXT_robustness2", // needed
    "VK_KHR_maintenance5", "VK_KHR_maintenance6", "VK_EXT_device_fault", "VK_KHR_maintenance8",
    "VK_EXT_attachment_feedback_loop_layout", "VK_EXT_attachment_feedback_loop_dynamic_state", "VK_EXT_depth_range_unrestricted",
    "VK_EXT_extended_dynamic_state3", "VK_EXT_custom_border_color", "VK_EXT_depth_clip_control", "VK_EXT_depth_clip_enable",
    "VK_EXT_vertex_input_dynamic_state", "VK_EXT_primitive_topology_list_restart", "VK_AMD_shader_explicit_vertex_parameter",
    "VK_KHR_fragment_shader_barycentric", "VK_EXT_provoking_vertex", "VK_EXT_shader_stencil_export",
    "VK_AMD_shader_image_load_store_lod", "VK_AMD_gcn_shader", "VK_AMD_shader_trinary_minmax", "VK_NV_framebuffer_mixed_samples",
    "VK_AMD_mixed_attachment_samples", "VK_EXT_shader_atomic_float", "VK_EXT_shader_atomic_float2",
    "VK_KHR_workgroup_memory_explicit_layout", "VK_EXT_image_2d_view_of_3d", "VK_EXT_image_view_min_lod", "VK_EXT_memory_budget",
    "VK_KHR_compute_shader_derivatives", "VK_VALVE_shader_mixed_float_dot_product", "VK_KHR_external_memory_win32",
    "VK_KHR_external_semaphore_win32", "VK_KHR_fragment_shading_rate", "VK_KHR_shader_clock", "VK_KHR_present_id",
    "VK_NV_low_latency2", "VK_AMD_anti_lag", "VK_NV_device_diagnostic_checkpoints", "VK_AMD_buffer_marker",
    "VK_KHR_cooperative_matrix", "VK_EXT_shader_float8", "VK_EXT_mutable_descriptor_type", "VK_EXT_descriptor_buffer",
    "VK_KHR_something_else",
};

template <class T, class F> static VkResult list(u32 *count, T *out, u32 n, F &&one) {
    if (!out) { *count = n; return VK_SUCCESS; }
    const u32 room = std::min(*count, n);
    for (u32 i = 0; i < room; ++i) one(i, out[i]);
    *count = room;
    return room < n ? VK_INCOMPLETE : VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_version(u32 *v) { *v = chance(50, 1) ? VK_API_VERSION_1_4 : VK_MAKE_API_VERSION(0, 1, 3, 280); return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL m_instance_extensions(const char *layer, u32 *count, VkExtensionProperties *out) {
    static const char *const names[] = {"VK_KHR_surface", "VK_KHR_win32_surface", "VK_EXT_debug_utils", "VK_EXT_swapchain_colorspace", "VK_EXT_other"};
    if (layer) {
        const u32 n = chance(70, 2, text_number(layer)) ? 2 : 1;
        return list(count, out, n, [](u32 i, VkExtensionProperties &p) { strcpy(p.extensionName, i ? "VK_EXT_layer_settings" : "VK_EXT_validation_features"); });
    }
    if (chance(5, 3)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    std::vector<const char *> have;
    for (auto n : names) if (chance(85, 4, text_number(n))) have.push_back(n);
    return list(count, out, u32(have.size()), [&](u32 i, VkExtensionProperties &p) { strcpy(p.extensionName, have[i]); });
}
static VKAPI_ATTR VkResult VKAPI_CALL m_layers(u32 *count, VkLayerProperties *out) {
    std::vector<const char *> have{"VK_LAYER_other"};
    if (chance(70, 5)) have.push_back("VK_LAYER_KHRONOS_validation");
    if (chance(70, 6)) have.push_back("VK_LAYER_LUNARG_crash_diagnostic");
    if (chance(5, 7)) have.clear();
    return list(count, out, u32(have.size()), [&](u32 i, VkLayerProperties &p) { strcpy(p.layerName, have[i]); });
}
static VKAPI_ATTR VkResult VKAPI_CALL m_create_instance(const VkInstanceCreateInfo *c, const VkAllocationCallbacks *, VkInstance *out) {
    const auto &a = *c->pApplicationInfo;
    note("instance %s %x %s %x api %x flags %x\n", a.pApplicationName, a.applicationVersion, a.pEngineName, a.engineVersion, a.apiVersion, c->flags);
    for (u32 i = 0; i < c->enabledLayerCount; ++i) note(" layer %s\n", c->ppEnabledLayerNames[i]);
    for (u32 i = 0; i < c->enabledExtensionCount; ++i) note(" extension %s\n", c->ppEnabledExtensionNames[i]);
    const auto *s = static_cast<const VkLayerSettingsCreateInfoEXT *>(c->pNext);
    note(" settings type %d, %u\n", s->sType, s->settingCount);
    for (u32 i = 0; i < s->settingCount; ++i) {
        const auto &x = s->pSettings[i];
        note(" %s.%s %d x%u ", x.pLayerName, x.pSettingName, x.type, x.valueCount);
        if (x.type == VK_LAYER_SETTING_TYPE_STRING_EXT) note("%s\n", *static_cast<const char *const *>(x.pValues));
        else note("%u\n", *static_cast<const u32 *>(x.pValues));
    }
    *out = VkInstance(0x1111000);
    return VK_SUCCESS;
}
static u32 gpus() { return 1 + pick(8) % 4; }
static u32 index_of(VkPhysicalDevice p) { return u32(u64(p) - 0x2222000) / 16; }
static VKAPI_ATTR VkResult VKAPI_CALL m_physical(VkInstance, u32 *count, VkPhysicalDevice *out) {
    return list(count, out, gpus(), [](u32 i, VkPhysicalDevice &p) { p = VkPhysicalDevice(0x2222000 + u64(i) * 16); });
}
static VKAPI_ATTR void VKAPI_CALL m_properties(VkPhysicalDevice g, VkPhysicalDeviceProperties *p) {
    const u32 i = index_of(g);
    auto *w = reinterpret_cast<u32 *>(p);
    for (u32 k = 0; k < sizeof(*p) / 4; ++k) w[k] = pick(100 + i, k);
    static const u32 vendors[] = {0x1002, 0x10de, 0x8086, 0x1002};
    static const char *const names[] = {"AMD Radeon RX 9070 XT", "NVIDIA GeForce RTX 4070", "Intel(R) Arc(TM) B580", "AMD Radeon RX 6600"};
    const u32 which = pick(9, i) % 4;
    p->apiVersion = chance(90, 10, i) || i == 0 ? VK_MAKE_API_VERSION(0, 1, 3, pick(11, i) % 300) : VK_MAKE_API_VERSION(0, 1, 2, 5);
    p->vendorID = vendors[which];
    p->deviceType = VkPhysicalDeviceType(pick(12, i) % 5);
    strcpy(p->deviceName, names[which]);
    p->limits.maxSamplerAnisotropy = 16.0f;
    for (float *f : {&p->limits.maxSamplerLodBias, &p->limits.timestampPeriod, &p->limits.minInterpolationOffset, &p->limits.maxInterpolationOffset,
                     &p->limits.pointSizeGranularity, &p->limits.lineWidthGranularity, &p->limits.viewportBoundsRange[0], &p->limits.viewportBoundsRange[1],
                     &p->limits.pointSizeRange[0], &p->limits.pointSizeRange[1], &p->limits.lineWidthRange[0], &p->limits.lineWidthRange[1]}) *f = 1.5f;
    p->limits.bufferImageGranularity = 1024; p->limits.nonCoherentAtomSize = 64;
}
static void fill(void *next, u64 who, bool features) {
    for (auto *s = static_cast<VkBaseOutStructure *>(next); s; s = s->pNext) {
        if (u32(s->sType) == u32(vk::PhysicalDeviceDriverProperties::structureType)) {
            auto *d = reinterpret_cast<VkPhysicalDeviceDriverProperties *>(s);
            static const VkDriverId ids[] = {VK_DRIVER_ID_AMD_PROPRIETARY, VK_DRIVER_ID_NVIDIA_PROPRIETARY, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, VK_DRIVER_ID_MESA_RADV};
            d->driverID = ids[pick(13, who) % 4];
            sprintf(d->driverName, "driver %u", pick(14, who) % 100);
            sprintf(d->driverInfo, "info %u", pick(15, who) % 100);
            continue;
        }
        if (u32(s->sType) == u32(vk::PhysicalDeviceIDProperties::structureType)) {
            auto *d = reinterpret_cast<VkPhysicalDeviceIDProperties *>(s);
            for (u32 i = 0; i < 8; ++i) d->deviceLUID[i] = u8(pick(16, i));
            d->deviceLUIDValid = 1;
            continue;
        }
        if (const Kind *k = kind_of(u32(s->sType))) {
            auto *w = reinterpret_cast<u32 *>(s);
            const bool robust = u32(s->sType) == u32(vk::PhysicalDeviceRobustness2FeaturesEXT::structureType);
            for (u32 i = 4; i < k->bytes / 4; ++i) w[i] = features ? robust || chance(85, k->type, i) : pick(k->type, i + 1000 * who) % 5000;
        }
    }
}
static VKAPI_ATTR void VKAPI_CALL m_properties2(VkPhysicalDevice g, VkPhysicalDeviceProperties2 *p) { m_properties(g, &p->properties); fill(p->pNext, index_of(g), false); }
static VKAPI_ATTR void VKAPI_CALL m_features2(VkPhysicalDevice, VkPhysicalDeviceFeatures2 *p) {
    auto *w = reinterpret_cast<u32 *>(&p->features);
    for (u32 i = 0; i < sizeof(p->features) / 4; ++i) w[i] = chance(90, 17, i);
    fill(p->pNext, 0, true);
}
static VKAPI_ATTR void VKAPI_CALL m_memory(VkPhysicalDevice g, VkPhysicalDeviceMemoryProperties *p) {
    const u32 who = index_of(g);
    *p = {};
    p->memoryTypeCount = 2; // one of the card's, one the CPU sees
    p->memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
    p->memoryTypes[1] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 1};
    p->memoryHeapCount = 2 + pick(18, who) % 3;
    for (u32 i = 0; i < p->memoryHeapCount; ++i) {
        p->memoryHeaps[i].size = u64(1 + pick(19, who * 16 + i) % 6) << 32;
        p->memoryHeaps[i].flags = i == 0 || (i > 1 && chance(50, 20, who * 16 + i)) ? VK_MEMORY_HEAP_DEVICE_LOCAL_BIT : 0;
    }
}
static VKAPI_ATTR void VKAPI_CALL m_memory2(VkPhysicalDevice g, VkPhysicalDeviceMemoryProperties2 *p) {
    m_memory(g, &p->memoryProperties);
    for (auto *s = static_cast<VkBaseOutStructure *>(p->pNext); s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT) {
            auto *b = reinterpret_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT *>(s);
            for (u32 i = 0; i < p->memoryProperties.memoryHeapCount; ++i) {
                b->heapBudget[i] = p->memoryProperties.memoryHeaps[i].size / 100 * (50 + pick(21, i) % 50);
                b->heapUsage[i] = u64(pick(22, i)) % 0x40000000;
            }
        }
}
static VKAPI_ATTR VkResult VKAPI_CALL m_device_extensions(VkPhysicalDevice, const char *, u32 *count, VkExtensionProperties *out) {
    if (seed % 97 == 0) return VK_ERROR_OUT_OF_HOST_MEMORY;
    std::vector<const char *> have;
    u32 i = 0;
    for (auto n : device_extensions) if (i++ < 4 || chance(85, 23, text_number(n))) have.push_back(n);
    return list(count, out, u32(have.size()), [&](u32 i, VkExtensionProperties &p) { strcpy(p.extensionName, have[i]); });
}
static VKAPI_ATTR void VKAPI_CALL m_queues(VkPhysicalDevice, u32 *count, VkQueueFamilyProperties *out) {
    if (seed % 89 == 0) { *count = 0; return; }
    list(count, out, 1 + pick(24) % 4, [](u32 i, VkQueueFamilyProperties &p) {
        p = {VkQueueFlags((chance(60, 25, i) && seed % 83 ? VK_QUEUE_GRAPHICS_BIT : 0) | (seed % 83 && i == 0 ? VK_QUEUE_GRAPHICS_BIT : 0) | VK_QUEUE_COMPUTE_BIT), 1 + pick(26, i) % 4, 64, {1, 1, 1}};
    });
}
static VKAPI_ATTR void VKAPI_CALL m_format(VkPhysicalDevice, VkFormat f, VkFormatProperties2 *p) {
    p->formatProperties = {};
    for (auto *s = static_cast<VkBaseOutStructure *>(p->pNext); s; s = s->pNext)
        if (s->sType == VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3) {
            auto *x = reinterpret_cast<VkFormatProperties3 *>(s);
            const u64 all = 0x7ffffffffffull;
            x->linearTilingFeatures = all;
            x->optimalTilingFeatures = chance(90, 27, f) ? all : (u64(pick(28, f)) << 16 | pick(29, f)) & all;
            x->bufferFeatures = chance(50, 30, f) ? pick(31, f) & all : 0;
        }
}
static VKAPI_ATTR VkResult VKAPI_CALL m_image_format(VkPhysicalDevice, const VkPhysicalDeviceImageFormatInfo2 *i, VkImageFormatProperties2 *) {
    note("image format %d %d %d %x %x\n", i->format, i->type, i->tiling, i->usage, i->flags);
    return chance(70, 32) ? VK_SUCCESS : VK_ERROR_FORMAT_NOT_SUPPORTED;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_tools(VkPhysicalDevice, u32 *count, VkPhysicalDeviceToolProperties *out) {
    if (chance(20, 33)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return list(count, out, pick(34) % 3, [](u32 i, VkPhysicalDeviceToolProperties &p) { sprintf(p.name, "tool %u", i); });
}
static VKAPI_ATTR void VKAPI_CALL m_fences(VkPhysicalDevice, const VkPhysicalDeviceExternalSemaphoreInfo *, VkExternalSemaphoreProperties *p) {
    p->externalSemaphoreFeatures = chance(80, 35) ? VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT : 0;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_create_device(VkPhysicalDevice g, const VkDeviceCreateInfo *c, const VkAllocationCallbacks *, VkDevice *out) {
    note("device on %u flags %x\n", index_of(g), c->flags);
    for (u32 i = 0; i < c->enabledExtensionCount; ++i) note(" extension %s\n", c->ppEnabledExtensionNames[i]);
    for (u32 i = 0; i < c->queueCreateInfoCount; ++i) {
        const auto &q = c->pQueueCreateInfos[i];
        note(" queues %u of family %u:", q.queueCount, q.queueFamilyIndex);
        for (u32 k = 0; k < q.queueCount; ++k) note(" %g", q.pQueuePriorities[k]);
        note("\n");
    }
    std::map<u32, std::string> features;
    for (auto *s = static_cast<const VkBaseInStructure *>(c->pNext); s; s = s->pNext) {
        const Kind *k = kind_of(u32(s->sType));
        std::string t = k ? k->name : "unknown " + std::to_string(s->sType);
        if (k) for (u32 i = 4; i < (k->bytes + 3) / 4 && (i + 1) * 4 <= k->bytes; ++i) t += reinterpret_cast<const u32 *>(s)[i] ? '1' : '0';
        features[u32(s->sType)] += t;
    }
    for (const auto &[type, t] : features) note(" %s\n", t.c_str());
    if (seed % 79 == 0) return VK_ERROR_INITIALIZATION_FAILED;
    *out = VkDevice(0x3333000);
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL m_queue(VkDevice, u32 family, u32 index, VkQueue *q) { note("queue %u %u\n", family, index); *q = VkQueue(0x4444000 + u64(family) * 256 + index * 16); }
static VKAPI_ATTR VkResult VKAPI_CALL m_messenger(VkInstance, const VkDebugUtilsMessengerCreateInfoEXT *c, const VkAllocationCallbacks *, VkDebugUtilsMessengerEXT *out) {
    note("messenger %x %x %d\n", c->messageSeverity, c->messageType, c->pUserData != nullptr);
    VkDebugUtilsMessengerCallbackDataEXT d{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT};
    for (u32 severity : {1u, 16u, 256u, 4096u, 2u}) {
        d.pMessageIdName = severity == 16 ? nullptr : "ID"; d.pMessage = severity == 1 ? nullptr : "some message";
        note(" callback %u\n", c->pfnUserCallback(VkDebugUtilsMessageSeverityFlagBitsEXT(severity), 1, &d, nullptr));
    }
    *out = VkDebugUtilsMessengerEXT(0x5555000);
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_shader(VkDevice, const VkShaderModuleCreateInfo *c, const VkAllocationCallbacks *, VkShaderModule *out) {
    note("shader %llu bytes %x flags %x\n", (unsigned long long)c->codeSize, *c->pCode, c->flags); *out = VkShaderModule(0x6666000); return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_fault(VkDevice, VkDeviceFaultCountsEXT *n, VkDeviceFaultInfoEXT *info) {
    if (!info) { n->addressInfoCount = 3; n->vendorInfoCount = 2; n->vendorBinarySize = 100; return VK_SUCCESS; }
    note("fault %u %u %llu\n", n->addressInfoCount, n->vendorInfoCount, (unsigned long long)n->vendorBinarySize);
    strcpy(info->description, "page fault");
    for (u32 i = 0; i < 3; ++i) info->pAddressInfos[i] = {VkDeviceFaultAddressTypeEXT(i), i * 0x123456789ull, i ? 4096u : 0u};
    for (u32 i = 0; i < 2; ++i) { sprintf(info->pVendorInfos[i].description, "vendor %u", i); info->pVendorInfos[i].vendorFaultCode = i * 77; info->pVendorInfos[i].vendorFaultData = 0xabc; }
    return VK_SUCCESS;
}
// NVIDIA's checkpoints: the last ones, as if the GPU stopped a few before the end.
static std::vector<u64> marks;
static VKAPI_ATTR void VKAPI_CALL m_checkpoint(VkCommandBuffer, const void *m) { note("checkpoint %llx\n", (unsigned long long)m); marks.push_back(u64(m)); }
static VKAPI_ATTR void VKAPI_CALL m_checkpoints(VkQueue, u32 *n, VkCheckpointDataNV *out) {
    const u32 have = std::min<u32>(3, u32(marks.size()));
    if (!out) { *n = have; return; }
    for (u32 i = 0; i < *n; ++i) { out[i].stage = i & 1 ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; out[i].pCheckpointMarker = (void *)marks[marks.size() - 1 - i * 2 % marks.size()]; }
}
static u32 mapped[1 << 18];
static VKAPI_ATTR void VKAPI_CALL m_marker(VkCommandBuffer, VkPipelineStageFlagBits stage, VkBuffer b, VkDeviceSize offset, u32 v) {
    note("marker %x %llx+%llu %u\n", stage, (unsigned long long)b, (unsigned long long)offset, v); mapped[offset / 4] = v;
}
// Enough of memory for the allocator to make the markers' buffer.
static VKAPI_ATTR VkResult VKAPI_CALL m_buffer(VkDevice, const VkBufferCreateInfo *c, const VkAllocationCallbacks *, VkBuffer *out) { note("buffer %llu %x\n", (unsigned long long)c->size, c->usage); *out = VkBuffer(0x7777000); return VK_SUCCESS; }
static VKAPI_ATTR void VKAPI_CALL m_requirements(VkDevice, VkBuffer, VkMemoryRequirements *r) { *r = {64, 64, 3}; }
static VKAPI_ATTR void VKAPI_CALL m_requirements2(VkDevice, const VkBufferMemoryRequirementsInfo2 *, VkMemoryRequirements2 *r) { r->memoryRequirements = {64, 64, 3}; }
static VKAPI_ATTR VkResult VKAPI_CALL m_allocate(VkDevice, const VkMemoryAllocateInfo *c, const VkAllocationCallbacks *, VkDeviceMemory *out) {
    note("memory type %u\n", c->memoryTypeIndex); if (c->allocationSize > sizeof(mapped)) return VK_ERROR_OUT_OF_DEVICE_MEMORY; *out = VkDeviceMemory(0x8888000); return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL m_map(VkDevice, VkDeviceMemory, VkDeviceSize o, VkDeviceSize, VkFlags, void **p) { *p = (char *)mapped + o; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL m_bind(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL m_nothing() { return VK_SUCCESS; }
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL m_get(void *, const char *name);

static const std::pair<const char *, void *> mocked[] = {
    {"vkGetInstanceProcAddr", (void *)m_get}, {"vkGetDeviceProcAddr", (void *)m_get}, {"vkEnumerateInstanceVersion", (void *)m_version},
    {"vkEnumerateInstanceExtensionProperties", (void *)m_instance_extensions}, {"vkEnumerateInstanceLayerProperties", (void *)m_layers},
    {"vkCreateInstance", (void *)m_create_instance}, {"vkEnumeratePhysicalDevices", (void *)m_physical}, {"vkGetPhysicalDeviceProperties", (void *)m_properties},
    {"vkGetPhysicalDeviceProperties2", (void *)m_properties2}, {"vkGetPhysicalDeviceProperties2KHR", (void *)m_properties2}, {"vkGetPhysicalDeviceFeatures2", (void *)m_features2},
    {"vkGetPhysicalDeviceMemoryProperties", (void *)m_memory}, {"vkGetPhysicalDeviceMemoryProperties2", (void *)m_memory2}, {"vkGetPhysicalDeviceMemoryProperties2KHR", (void *)m_memory2},
    {"vkEnumerateDeviceExtensionProperties", (void *)m_device_extensions}, {"vkGetPhysicalDeviceQueueFamilyProperties", (void *)m_queues},
    {"vkGetPhysicalDeviceFormatProperties2", (void *)m_format}, {"vkGetPhysicalDeviceImageFormatProperties2", (void *)m_image_format},
    {"vkGetPhysicalDeviceExternalSemaphoreProperties", (void *)m_fences}, {"vkGetPhysicalDeviceToolProperties", (void *)m_tools}, {"vkCreateDevice", (void *)m_create_device}, {"vkGetDeviceQueue", (void *)m_queue},
    {"vkCreateDebugUtilsMessengerEXT", (void *)m_messenger}, {"vkCreateShaderModule", (void *)m_shader}, {"vkGetDeviceFaultInfoEXT", (void *)m_fault},
    {"vkCmdSetCheckpointNV", (void *)m_checkpoint}, {"vkGetQueueCheckpointDataNV", (void *)m_checkpoints}, {"vkCmdWriteBufferMarkerAMD", (void *)m_marker},
    {"vkCreateBuffer", (void *)m_buffer}, {"vkGetBufferMemoryRequirements", (void *)m_requirements}, {"vkGetBufferMemoryRequirements2", (void *)m_requirements2},
    {"vkGetBufferMemoryRequirements2KHR", (void *)m_requirements2}, {"vkAllocateMemory", (void *)m_allocate}, {"vkMapMemory", (void *)m_map}, {"vkBindBufferMemory", (void *)m_bind},
};
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL m_get(void *, const char *name) {
    for (const auto &[n, f] : mocked) if (!strcmp(n, name)) return PFN_vkVoidFunction(f);
    if (void *f = mock_command(name)) return PFN_vkVoidFunction(f);
    return PFN_vkVoidFunction(m_nothing);
}

// Jumps at the loader's own entries, so that whoever finds or calls them gets this driver. 0 takes them away again.
REF void ref_mock(u64 number) {
    static u8 before[std::size(mocked)][12];
    static bool there;
    seed = number; made.clear(); marks.clear(); memset(mapped, 0, sizeof(mapped));
    if (there == (number != 0)) return;
    there = number != 0;
    const HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
    for (size_t i = 0; i < std::size(mocked); ++i) {
        auto *at = (u8 *)GetProcAddress(loader, mocked[i].first);
        if (!at) continue;
        DWORD old;
        VirtualProtect(at, 12, PAGE_EXECUTE_READWRITE, &old);
        if (there) {
            memcpy(before[i], at, 12);
            at[0] = 0x48; at[1] = 0xb8; memcpy(at + 2, &mocked[i].second, 8); at[10] = 0xff; at[11] = 0xe0;
        } else memcpy(at, before[i], 12);
        VirtualProtect(at, 12, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 12);
    }
}
REF u64 ref_made(char *out, u64 room) { made += said; said.clear(); const u64 n = std::min<u64>(made.size(), room); memcpy(out, made.data(), n); made.clear(); return n; }

// Everything written to stdout and stderr goes to a file until the next call without one.
REF void ref_device_capture(const char *path) {
    static int one = -1, two = -1;
    fflush(stdout); fflush(stderr);
    if (one < 0) { one = _dup(1); two = _dup(2); }
    if (path) {
        const int f = _open(path, _O_CREAT | _O_TRUNC | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
        _dup2(f, 1); _dup2(f, 2); _close(f);
    } else { _dup2(one, 1); _dup2(two, 2); }
    SetStdHandle(STD_OUTPUT_HANDLE, HANDLE(_get_osfhandle(1))); SetStdHandle(STD_ERROR_HANDLE, HANDLE(_get_osfhandle(2)));
}
REF void ref_setting(const char *pair) { _putenv(pair); }

static bool is_mock() { return seed != 0; }
REF Instance *ref_device_new(u32 window, s32 index, u32 validation, u32 crash_diagnostic) {
    Frontend::WindowSystemInfo info;
    info.type = Frontend::WindowSystemType(window);
    return new Instance(info, index, validation, crash_diagnostic);
}
REF void ref_device_delete(Instance *i) {
    // The mock's handles are left alone.
    if (is_mock()) { (void)i->device.release(); (void)i->instance.release(); (void)i->debug_callback.release(); return; }
    delete i;
}
// Compares two objects member by member; writes the names of those that differ.
REF u32 ref_device_compare(const Instance *a, const Instance *b, u32 real, char *out) {
    std::string bad;
    const auto same = [&](const char *name, const auto &x, const auto &y) { if (!(x == y)) bad += std::string(name) + " "; };
    const auto raw = [&](const char *name, const auto &x, const auto &y) { if (!(x == y)) bad += std::string(name) + " "; };
    const auto chain = [&](const char *name, auto x, auto y) { x.pNext = nullptr; y.pNext = nullptr; if (!(x == y)) bad += std::string(name) + " "; };
#define SAME(m) same(#m, a->m, b->m);
#define RAW(m) raw(#m, a->m, b->m);
#define CHAIN(m) chain(#m, a->m, b->m);
    if (!real) { SAME(physical_device) SAME(physical_devices) SAME(present_queue) SAME(graphics_queue) SAME(readback_queue) same("device", *a->device, *b->device); }
    RAW(properties) RAW(memory_properties) CHAIN(vk11_props) CHAIN(vk12_props) CHAIN(vk13_props) CHAIN(push_descriptor_props)
    RAW(features) CHAIN(vk12_features) CHAIN(vk13_features)
    if (a->dynamic_state_3) CHAIN(dynamic_state_3_features)
    if (a->shader_atomic_float2) CHAIN(shader_atomic_float2_features)
    if (a->workgroup_memory_explicit_layout) CHAIN(workgroup_memory_explicit_layout_features)
    if (a->image_2d_view_of_3d) CHAIN(image_2d_view_of_3d_features)
    if (a->list_restart) CHAIN(list_restart_features)
    if (a->shader_clock) CHAIN(shader_clock_features)
    if (a->compute_shader_derivatives) CHAIN(compute_shader_derivatives_features)
    SAME(driver_id) SAME(vendor_name) SAME(readback_queue_index) SAME(available_extensions) SAME(queue_family_index)
    SAME(custom_border_color) SAME(fragment_shader_barycentric) SAME(amd_shader_explicit_vertex_parameter) SAME(depth_clip_control)
    SAME(depth_clip_enable) SAME(dynamic_state_3) SAME(depth_range_unrestricted) SAME(vertex_input_dynamic_state) SAME(list_restart)
    SAME(provoking_vertex) SAME(shader_stencil_export) SAME(image_load_store_lod) SAME(amd_gcn_shader) SAME(amd_shader_trinary_minmax)
    SAME(nv_framebuffer_mixed_samples) SAME(amd_mixed_attachment_samples) SAME(shader_atomic_float) SAME(shader_atomic_float2)
    SAME(workgroup_memory_explicit_layout) SAME(maintenance_5) SAME(maintenance_6) SAME(device_fault) SAME(maintenance_8)
    SAME(attachment_feedback_loop) SAME(image_2d_view_of_3d) SAME(image_view_min_lod) SAME(shader_clock) SAME(pipeline_shading_rate)
    SAME(present_id) SAME(nv_low_latency) SAME(amd_anti_lag) SAME(nv_checkpoints) SAME(amd_buffer_marker) SAME(compute_shader_derivatives)
    SAME(mixed_float_dot_product) SAME(fsr4vk) SAME(fsr411_problem) SAME(native_fsr411_problem) SAME(fg401_interop) SAME(native_fsr411_async)
    SAME(native_fsr411) SAME(native_fsr411_status) SAME(fsr_dx12_interop_status) SAME(fsr4vk_status) SAME(fsr412_vulkan_device_ready)
    SAME(supports_memory_budget) SAME(supports_block_texel_view) SAME(valid_heaps)
    if (!real) SAME(total_memory_budget) // the budget changes by itself
    strcpy(out, bad.substr(0, 1000).c_str());
    return u32(bad.size());
}
REF u32 ref_device_supports(const Instance *i, u32 format, u64 flags) { return i->IsFormatSupported(vk::Format(format), vk::FormatFeatureFlags2(flags)); }
REF u32 ref_device_format(const Instance *i, u32 format, u64 flags) { return u32(i->GetSupportedFormat(vk::Format(format), vk::FormatFeatureFlags2(flags))); }
REF u32 ref_device_formats(const Instance *i, u32 *out) { u32 n = 0; for (const auto &[f, p] : i->format_properties) out[n++] = u32(f); return n; }
REF void ref_device_memory(const Instance *i, u64 *usage, u64 *budget) { i->GetDeviceMemoryStats(*usage, *budget); }
REF void ref_device_lost(const Instance *i, const char *where) { i->ReportDeviceLost(where); }
REF u64 ref_device_shader(const u32 *code, u64 words) { return u64(VkShaderModule(CompileSPV({code, words}, VkDevice(0x3333000)))); }
REF void ref_over_budget(const char *what) { NoteOverBudget(what); }
REF u32 ref_checks_note(const char *what, u64 a, u64 b, u64 c) { return Checkpoints::Note(what, a, b, c); }
REF void ref_checks_mark(u32 id, u32 after) { after ? Checkpoints::Finish(VkCommandBuffer(1), id) : Checkpoints::Start(VkCommandBuffer(1), id); }
REF void ref_checks_frame() { Checkpoints::NextFrame(); }
REF void ref_checks_dump() { Checkpoints::Dump(VkQueue(1)); }
// The time of `n` questions about a format, in ns.
REF u64 ref_device_supports_time(const Instance *i, u32 n, const u32 *formats) {
    const auto start = std::chrono::steady_clock::now();
    u32 yes = 0;
    for (u32 k = 0; k < n; ++k) yes += i->IsFormatSupported(vk::Format(formats[k % 64]), vk::FormatFeatureFlags2(1));
    const auto took = std::chrono::steady_clock::now() - start;
    return std::chrono::duration_cast<std::chrono::nanoseconds>(took).count() + (yes == 0x7fffffff);
}
