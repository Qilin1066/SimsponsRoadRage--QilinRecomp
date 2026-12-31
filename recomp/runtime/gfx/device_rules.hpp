// The renderer's choices and checks that need no device: which of a
// surface's formats the window's images take, and whether a pipeline
// library's saved state is one a draw could have had, and whether a compute
// pass is within a device's limits.
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "volk.h"

namespace qilin::gfx {

// 8-bit UNORM first (the copy from the frame buffers then changes no value),
// then the other UNORM formats a screen may have alone (10 bits a channel,
// or a phone's 16-bit ones), then an sRGB one, whose encoding makes the
// picture lighter. Only in the sRGB colour space where there is one: a format
// offered for HDR10 alone shows the picture's values as light levels far off
// what they mean. `current`, the format in use, is kept while it's offered.
template <typename Blits>
std::optional<VkSurfaceFormatKHR> choose_surface_format(std::span<const VkSurfaceFormatKHR> offered, VkSurfaceFormatKHR current, Blits&& blits) {
    if (current.format != VK_FORMAT_UNDEFINED)
        for (const VkSurfaceFormatKHR& f : offered)
            if (f.format == current.format && f.colorSpace == current.colorSpace) return f;
    for (const VkFormat want : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_A8B8G8R8_UNORM_PACK32,
                                VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_FORMAT_R5G6B5_UNORM_PACK16,
                                VK_FORMAT_B5G6R5_UNORM_PACK16})
        for (const VkSurfaceFormatKHR& f : offered)
            if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && blits(want)) return f;
    for (const bool any_space : {false, true})
        for (const VkSurfaceFormatKHR& f : offered)
            if ((any_space || f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) && blits(f.format)) return f;
    return std::nullopt;
}

// The memory types nothing may be allocated in without a feature of their own
// turned on (AMD's coherent and uncached ones, for finding faults; protected
// ones), marked so that no search by a type's properties finds them.
inline void leave_out_memory(VkPhysicalDeviceMemoryProperties& memory) {
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if (memory.memoryTypes[i].propertyFlags &
            (VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD | VK_MEMORY_PROPERTY_PROTECTED_BIT))
            memory.memoryTypes[i].propertyFlags = VK_MEMORY_PROPERTY_PROTECTED_BIT;
}

// A device, as the choice of one sees it.
struct DeviceChoice {
    VkPhysicalDeviceType type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    bool usable = false;  // has what the renderer needs, and its driver hasn't refused to start
};
// The device to draw with: a discrete GPU, then an integrated one, a virtual
// one and anything else (a software renderer); the first of equals.
inline std::optional<uint32_t> best_device(std::span<const DeviceChoice> devices) {
    std::optional<uint32_t> best;
    int best_score = 0;
    for (uint32_t i = 0; i < devices.size(); ++i) {
        if (!devices[i].usable) continue;
        const VkPhysicalDeviceType t = devices[i].type;
        const int score = t == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 4
                          : t == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 3
                          : t == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 2
                                                                        : 1;
        if (score > best_score) best = i, best_score = score;
    }
    return best;
}

// How long something has gone on failing, counting only while it is tried: a
// break of two seconds or more (the window minimized, the PC asleep) starts
// the time anew. One refused try, a minute away from the game and one more
// refused ended the run as if it had been refused for a minute.
class FailingFor {
public:
    std::chrono::steady_clock::duration failed(std::chrono::steady_clock::time_point now) {
        if (!since_ || now - last_ > std::chrono::seconds(2)) since_ = now;
        last_ = now;
        return now - *since_;
    }
    void worked() { since_.reset(); }

private:
    std::optional<std::chrono::steady_clock::time_point> since_;
    std::chrono::steady_clock::time_point last_{};
};

// The swapchain's images for a surface whose picture the system turns (Android
// in landscape on a phone): it gives the surface's size the screen's own way
// round, so with an identity pre-transform the images are the window's way
// round, or a portrait picture is squeezed into the landscape window. A system
// that gives the size turned already is left as it is.
inline VkExtent2D unturned_extent(VkExtent2D extent, uint32_t window_width, uint32_t window_height, VkSurfaceTransformFlagBitsKHR pre,
                                  VkSurfaceTransformFlagBitsKHR current, VkExtent2D most) {
    constexpr VkSurfaceTransformFlagsKHR kTurned = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR |
                                                   VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_90_BIT_KHR |
                                                   VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_ROTATE_270_BIT_KHR;
    if (pre == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR && (current & kTurned) && window_width && window_height &&
        (window_width > window_height) != (extent.width > extent.height) && extent.height <= most.width && extent.width <= most.height)
        return {extent.height, extent.width};
    return extent;
}

// Whether a format's writes encode to sRGB.
inline bool encodes_srgb(VkFormat f) {
    return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

// A pipeline library entry's state, as its bytes are in the file: primitive,
// blend, write mask, four blend factors, two blend operations, depth. A
// damaged file's values went to the driver as they were.
inline bool library_state_valid(std::span<const uint8_t, 10> b, uint32_t inputs, uint32_t constant_inputs) {
    bool ok = b[0] <= 4 && b[1] <= 1 && b[2] <= 0xF && b[9] <= 1 && inputs <= 0xFFFF && constant_inputs <= 0xFFFF;
    for (int k = 3; k < 7; ++k) ok = ok && b[k] <= VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    for (int k = 7; k < 9; ++k) ok = ok && b[k] <= VK_BLEND_OP_MAX;
    return ok;
}

// What a device lacks for a compute pass, or empty: the storage images its
// layout binds, the workgroup its SPIR-V declares, and subgroup arithmetic
// where the SPIR-V asks for it. FSR 3's passes bind up to 12 storage images
// and have groups of 256, where Vulkan promises 4 and 128 and no subgroup
// arithmetic; the descriptors of other kinds are within what it promises.
inline std::string compute_lacks(std::span<const uint32_t> code, uint32_t storage_images, const VkPhysicalDeviceLimits& limits,
                                 VkSubgroupFeatureFlags subgroup) {
    if (storage_images > limits.maxPerStageDescriptorStorageImages)
        return "only " + std::to_string(limits.maxPerStageDescriptorStorageImages) + " storage images a shader, not " + std::to_string(storage_images);
    constexpr uint32_t kCapability = 17, kArithmetic = 63, kExecutionMode = 16, kLocalSize = 17, kFunction = 54;
    for (size_t at = 5; at < code.size();) {
        const uint32_t words = code[at] >> 16, op = code[at] & 0xFFFF;
        if (!words || words > code.size() - at || op == kFunction) break;
        if (op == kCapability && words == 2 && code[at + 1] == kArithmetic && !(subgroup & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT))
            return "no subgroup arithmetic";
        if (op == kExecutionMode && words == 6 && code[at + 2] == kLocalSize) {
            const uint32_t *size = &code[at + 3], *most = limits.maxComputeWorkGroupSize;
            const uint64_t all = uint64_t(size[0]) * size[1] * size[2];
            if (size[0] > most[0] || size[1] > most[1] || size[2] > most[2] || all > limits.maxComputeWorkGroupInvocations)
                return "no compute workgroups of " + std::to_string(all);
        }
        at += words;
    }
    return {};
}
// compute_lacks' limits, from the device.
struct ComputeLimits {
    VkPhysicalDeviceLimits limits{};
    VkSubgroupFeatureFlags subgroup = 0;
};
inline ComputeLimits compute_limits(VkPhysicalDevice gpu) {
    VkPhysicalDeviceSubgroupProperties subgroup{};
    subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, props.pNext = &subgroup;
    vkGetPhysicalDeviceProperties2(gpu, &props);
    return {props.properties.limits, subgroup.supportedOperations};
}

}  // namespace qilin::gfx
