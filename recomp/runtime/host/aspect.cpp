// The game's picture shape. The game draws for a 4:3 screen into its 640×480
// frame; a wider picture is the same frame shown wider, with the 3D
// cameras' view widened to match (Hor+: the same vertical view, more at the
// sides).
//
// The game's cameras take a horizontal field of view and an aspect ratio
// (docs/graphics.md, "The cameras"): SetFOV (0xD39D0, thiscall, the camera's
// slot 1; fov in radians, aspect) keeps them at +0x50 and +0x54 and builds
// the camera's culling planes from them (half the fov across, the vertical
// angle from it and the aspect). Each frame the camera gives them to the
// renderer (0x13DDC0), whose projection (0x139F50) has the half-width
// tan(fov/2)·near and the half-height that over the aspect. So widening
// both at SetFOV's entry, the fov to 2·atan(tan(fov/2)·k) and the aspect by
// k (k = A / (4/3)), keeps the vertical view and widens the projection, the
// culling and everything that reads them back alike. projection_built does
// that, before_entry at 0xD39D0 (game.hpp's conventions).
//
// Only the shapes the game itself passes are widened: 4/3 (one player),
// 8/3 (two players, side by side) and 0.97 (two players, one above the
// other). A camera set again from its own (already widened) values is left
// as it is. The cameras widened are remembered, so a change of shape in the
// settings menu sets them again (rewiden_cameras, from Swap).
//
// The 2D (the HUD and menus) is drawn in 640×480 through an orthographic
// projection and placed for the wider picture by the HUD setting (d3d.cpp,
// flat draws). The console's own widescreen setting stays off: the game is
// given the 4:3 it was built for.
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <utility>

#include "host.hpp"

namespace qilin::host {
namespace {

constexpr uint32_t kSetFov = 0xD39D0;
constexpr uint32_t kCameraFov = 0x50, kCameraAspect = 0x54;
// The camera classes' vtables (each has SetFOV as slot 1).
constexpr uint32_t kCameraVtables[] = {0x1C456C, 0x1C2534, 0x1C51E8};
// The shapes the game passes (0x45DE8 and the camera's constructor, 0xD3E44).
constexpr uint32_t kGameAspects[] = {0x3FAAAAABu /* 4/3 */, 0x402AAAABu /* 8/3 */, 0x3F7851ECu /* 0.97 */};
constexpr float k43 = 4.0f / 3.0f;

float g_aspect = k43;     // the shape being drawn for
bool g_setting = false;   // rewiden_cameras is calling SetFOV
// The cameras widened: the game's own fov and aspect, and what they were
// given (to tell a camera still in use from memory reused).
struct Camera {
    uint32_t fov, aspect;          // the game's
    uint32_t set_fov, set_aspect;  // as widened
};
std::map<uint32_t, Camera> g_cameras;

// The game's (fov, aspect) at the current shape.
std::pair<uint32_t, uint32_t> widened(uint32_t fov, uint32_t aspect) {
    if (std::fabs(g_aspect - k43) <= 1e-4f) return {fov, aspect};
    const double k = double(g_aspect) / double(k43);
    const double f = 2.0 * std::atan(std::tan(0.5 * double(std::bit_cast<float>(fov))) * k);
    return {std::bit_cast<uint32_t>(float(f)), std::bit_cast<uint32_t>(float(double(std::bit_cast<float>(aspect)) * k))};
}

}  // namespace

float game_aspect_ratio(float requested) {
    if (!(requested > 0)) return 16.0f / 9.0f;
    return std::clamp(requested, k43, kMaxGameAspect);
}

void set_game_aspect(const rt::Mem&, float aspect, bool) {
    set_console_widescreen(false);
    g_aspect = game_aspect_ratio(aspect);
}

// Before SetFOV (0xD39D0): ecx the camera, [esp+4] the fov, [esp+8] the aspect.
void projection_built(rt::Context& c) {
    if (g_setting) return;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t camera = c.ecx, fov = rt::ld32(m, c.esp + 4, 0), aspect = rt::ld32(m, c.esp + 8, 0);
    if (!std::ranges::contains(kGameAspects, aspect)) return;
    const auto [f, a] = widened(fov, aspect);
    rt::st32(m, c.esp + 4, f, 0);
    rt::st32(m, c.esp + 8, a, 0);
    g_cameras[camera] = {fov, aspect, f, a};
}

// After a change of shape: each camera widened before, still holding what it
// was given (and still a camera), set again from the game's values.
void rewiden_cameras(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    for (auto it = g_cameras.begin(); it != g_cameras.end();) {
        const uint32_t camera = it->first;
        Camera& cam = it->second;
        if (!std::ranges::contains(kCameraVtables, rt::ld32(m, camera, 0)) || rt::ld32(m, camera + kCameraFov, 0) != cam.set_fov ||
            rt::ld32(m, camera + kCameraAspect, 0) != cam.set_aspect) {
            it = g_cameras.erase(it);
            continue;
        }
        const auto [f, a] = widened(cam.fov, cam.aspect);
        if (f != cam.set_fov || a != cam.set_aspect) {
            const uint32_t ecx = c.ecx;
            g_setting = true;
            c.ecx = camera;
            call_guest(c, kSetFov, {f, a});
            c.ecx = ecx;
            g_setting = false;
            cam.set_fov = f, cam.set_aspect = a;
        }
        ++it;
    }
}

}  // namespace qilin::host
