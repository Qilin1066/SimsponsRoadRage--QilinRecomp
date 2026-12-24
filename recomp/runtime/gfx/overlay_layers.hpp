// Other programs' implicit Vulkan layers (overlays, recorders, shader caches),
// which the loader puts into every Vulkan program unasked. One that misbehaves
// can keep a game's window black with nothing said.
#pragma once

#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace qilin::gfx {

// By their names' starts, in any case.
inline constexpr const char* kOverlayLayers[] = {
    "VK_LAYER_VALVE_steam_overlay", "VK_LAYER_VALVE_steam_fossilize", "VK_LAYER_OBS_HOOK",        "VK_LAYER_RTSS",
    "VK_LAYER_OW_OVERLAY",          "VK_LAYER_OW_OBS_HOOK",           "VK_LAYER_bandicam_helper", "VK_LAYER_reshade",
    "VK_LAYER_EOS_Overlay",         "VK_LAYER_MANGOHUD_overlay",
};
// The switches their makers give to keep them out of one program (older
// loaders don't know VK_LOADER_LAYERS_DISABLE).
inline constexpr const char* kOverlaySwitches[] = {
    "DISABLE_VK_LAYER_VALVE_steam_overlay_1", "DISABLE_VK_LAYER_VALVE_steam_fossilize_1", "DISABLE_VULKAN_OBS_CAPTURE",
    "DISABLE_RTSS_LAYER", "DISABLE_MANGOHUD",
};

inline bool overlay_layer(std::string_view name) {
    for (const char* start : kOverlayLayers) {
        const size_t n = std::strlen(start);
        if (name.size() < n) continue;
        bool same = true;
        for (size_t i = 0; i < n && same; ++i)
            same = std::tolower(static_cast<unsigned char>(name[i])) == std::tolower(static_cast<unsigned char>(start[i]));
        if (same) return true;
    }
    return false;
}

// Leaves them out of this program: before the Vulkan loader is loaded, and
// before there are threads that read the environment.
inline void leave_out_overlays() {
    const auto set = [](const char* name, const char* value) {
#if defined(_WIN32)
        _putenv_s(name, value);  // (the C library's copy and the process's, which the loader reads)
#else
        setenv(name, value, 1);
#endif
    };
    // The loader's filter (1.3.234 and later): each name's start with a star
    // after it, added to what is set already.
    std::string filter;
    if (const char* there = std::getenv("VK_LOADER_LAYERS_DISABLE"); there && *there) filter = there;
    for (const char* start : kOverlayLayers) filter += (filter.empty() ? "" : ",") + std::string(start) + "*";
    set("VK_LOADER_LAYERS_DISABLE", filter.c_str());
    for (const char* name : kOverlaySwitches) set(name, "1");
}

}  // namespace qilin::gfx
