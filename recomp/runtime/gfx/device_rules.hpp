// The renderer's choices and checks that need no device: which of a
// surface's formats the window's images take, and whether a pipeline
// library's saved state is one a draw could have had.
#pragma once

#include <cstdint>
#include <optional>
#include <span>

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

}  // namespace qilin::gfx
