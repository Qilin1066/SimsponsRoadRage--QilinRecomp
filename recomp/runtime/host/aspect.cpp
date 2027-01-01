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
// Every aspect the game gives a camera is widened, whatever it is: the
// code's own (4/3 for one player at 0x45DE8 and in the camera's constructor
// 0xD3E44; 1.33333 for the start-up screens' camera, 0x91B81; 8/3 for two
// players one above the other, 0x45DCD and 0x69C05; 0.97 and 16/15 for two
// side by side, 0x45DBB and 0x69C7E) and the art's: Pure3D's camera chunk
// (read at 0xCEE40, a tVectorCamera) carries its own fov and aspect, which
// SetFOV is given from the file (the title screen's has 1.49995). The
// only aspects not widened are those widened here already: a camera set
// again from its own values is left as it is, and one given a new fov with
// the aspect read back from it (the camera animations', 0xC8B5C) has the
// fov widened against its own aspect. Another camera's widened aspect stops
// the runtime, named, rather than widen twice or not at all. The cameras widened are remembered, so a
// change of shape in the settings menu sets them again (rewiden_cameras,
// from Swap).
//
// SetFOV's cameras are the only 3D views: everything else the Pure3D
// context projects is 2D laid out for the 4:3 screen (docs/graphics.md,
// "The projections"). Projection type 2 is 640×480 pixels; type 1 (0x13A096)
// is the same screen normalised (x across 1, y across 1/aspect), which the
// game's GUI classes give an aspect of their own: its sprites (CGuiSprite),
// the race HUD's icons (CGuiHudIcon), the race map (CNavMap, 1 in its square
// viewport) and the start-up screens. Widening type 1 would move and cut
// their layout; it is left as the game builds it, and its draws, orthographic,
// are placed for the wider picture by the HUD setting with the rest of the
// 2D (d3d.cpp, flat draws). So is the 90° 4:3 perspective the GUI's text
// and signs are drawn through (0x102390, set on the context directly, not
// a camera). The console's own widescreen setting stays off:
// the game is given the 4:3 it was built for.
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "host.hpp"
#include "road_rage_e3_build.hpp"
#include "settings.hpp"

namespace qilin::host {
namespace {

constexpr uint32_t kCameraFov = 0x50, kCameraAspect = 0x54;
// The camera classes' vtables, every one with SetFOV as slot 1: tCamera,
// tPointCamera, tVectorCamera. The game's state object holds the cheats in
// force (kCheatNight below).
struct Cameras {
    uint32_t set_fov;
    uint32_t vtables[3];
    uint32_t cheats;
};
constexpr Cameras kReleaseCameras{0xD39D0, {0x1C456C, 0x1C2534, 0x1C51E4}, 0x207B8C};
constexpr Cameras kE3Cameras{road_rage_e3::kCameraSetFov, {0x54494C, 0x546884, 0x5471B4}, 0};  // (the demo has no cheats)
const Cameras* g_release = &kReleaseCameras;
constexpr float k43 = 4.0f / 3.0f;
// The aspects the game's own code gives (the list above). One of them is the
// game's even where another camera's widened aspect is the same number, as on
// a 5:3 picture: 16/15 side by side widens to 4/3, one player's own.
constexpr uint32_t kGameAspects[] = {0x3FAAAAAB, 0x3FAAAA8F, 0x402AAAAB, 0x3F7851EC, 0x3F888889};

float g_aspect = k43;     // the shape being drawn for
// How wide a race's cameras see, of the game's own (Settings::field_of_view):
// the tangent of half the angle by this much. Theirs are the two calls that
// set the fov of a player's view: as a race begins (0x45DFF) and each frame
// after (0x4796F, from the chase camera's spring).
float g_zoom = 1;
constexpr uint32_t kRaceViewReturns[] = {0x45E02, 0x47972};
constexpr uint32_t kE3RaceViewReturn = 0x422FF4;  // (the demo sets it once, as the race is made)
bool g_setting = false;   // rewiden_cameras is calling SetFOV
// The aspects this file has given a camera (widened ones), each with the
// game's own it was made from: kept over a change of shape, as the game may
// hold one it read before.
std::map<uint32_t, uint32_t> g_given;
// The cameras widened: the game's own fov and aspect, and what they were
// given (to tell a camera still in use from memory reused).
struct Camera {
    uint32_t fov, aspect;          // the game's
    uint32_t set_fov, set_aspect;  // as widened
    bool race = false;             // a player's view of a race (g_zoom)
};
std::map<uint32_t, Camera> g_cameras;

// H&R restores logical camera values between calls. Keep its state separate
// from Road Rage, whose cameras retain widened values between calls.
struct HitAndRunCamera : Camera {
    float horizontal_cotangent;
};
std::map<uint32_t, HitAndRunCamera> g_hit_and_run_cameras;
uint32_t g_hit_and_run_active_camera = 0;
// Where the world layer's calls of the view and visibility functions return
// to, in the release that runs.
struct WorldViewCalls {
    uint32_t begin_return, end_return, visibility_return;
};
constexpr WorldViewCalls kPalWorldView{hit_and_run::kWorldViewBeginReturn, hit_and_run::kWorldViewEndReturn,
                                       hit_and_run::kWorldVisibilityReturn};
constexpr WorldViewCalls kUsaWorldView{hit_and_run_usa::kWorldViewBeginReturn, hit_and_run_usa::kWorldViewEndReturn,
                                       hit_and_run_usa::kWorldVisibilityReturn};
WorldViewCalls g_world_view = kPalWorldView;
struct SavedCamera {
    uint32_t address = 0, fov = 0, aspect = 0;
};
thread_local std::vector<SavedCamera> g_setting_cameras, g_applied_cameras;

struct SavedDistance {
    uint32_t address, original, scaled;
};
thread_local std::vector<SavedDistance> g_view_distances, g_visibility_distances, g_road_rage_distances;

void extend_distance(const rt::Mem& m, uint32_t address, uint32_t multiplier,
                     std::vector<SavedDistance>& pending) {
    const uint32_t original = rt::ld32(m, address, 0);
    const float distance = std::bit_cast<float>(original);
    const float scaled = distance * float(multiplier);
    pending.push_back({address, original, original});
    if (distance > 0 && std::isfinite(scaled) && scaled != distance) {
        pending.back().scaled = std::bit_cast<uint32_t>(scaled);
        rt::st32(m, address, pending.back().scaled, 0);
    }
}

void restore_distance(const rt::Mem& m, std::vector<SavedDistance>& pending) {
    if (pending.empty()) return;
    const SavedDistance saved = pending.back();
    pending.pop_back();
    if (saved.original != saved.scaled && rt::ld32(m, saved.address, 0) == saved.scaled)
        rt::st32(m, saved.address, saved.original, 0);
}

void restore_camera(rt::Context& c, std::vector<SavedCamera>& pending) {
    if (pending.empty()) return;
    const SavedCamera saved = pending.back();
    pending.pop_back();
    if (!saved.address) return;  // this invocation did not change the camera
    const rt::Mem m{c.mem, c.mem_size};
    rt::st32(m, saved.address + 0x10, saved.fov, 0);
    rt::st32(m, saved.address + 0x14, saved.aspect, 0);
}

// The game's (fov, aspect) at the current shape.
std::pair<uint32_t, uint32_t> widened(uint32_t fov, uint32_t aspect, bool race) {
    const bool wide = std::fabs(g_aspect - k43) > 1e-4f;
    const double zoom = race ? double(g_zoom) : 1.0;
    if (!wide && zoom == 1.0) return {fov, aspect};
    const double k = wide ? double(g_aspect) / double(k43) : 1.0;
    const double f = 2.0 * std::atan(std::tan(0.5 * double(std::bit_cast<float>(fov))) * k * zoom);
    return {std::bit_cast<uint32_t>(float(f)), wide ? std::bit_cast<uint32_t>(float(double(std::bit_cast<float>(aspect)) * k)) : aspect};
}

}  // namespace

bool is_road_rage_distance_hook(uint32_t address) {
    static const uint32_t point = find_build_address("camera point visibility");
    static const uint32_t bounds = find_build_address("camera bounds visibility");
    static const uint32_t apply = find_build_address("camera apply projection");
    return address && (address == point || address == bounds || address == apply);
}

// The game's cheats in force, bits of its state object (0x207918, +0x274): 8
// is night. It gives the race's camera a far plane of 400 instead of 20,000
// (0x45E02), past which its fog is black: further only brings back the
// clouds, which have no fog, white in a black sky.
constexpr uint32_t kCheatNight = 8;
bool night(const rt::Mem& m) { return g_release->cheats && (rt::ld32(m, g_release->cheats, 0) & kCheatNight); }

// Whether a point is in view (0xD3D10, which decides if a waiting passenger
// is drawn and animated) is told by two factors SetFOV keeps in the camera,
// across at +0x60 and up at +0x64: 90 degrees over the fov, which stands in
// for the cotangent of its half and is the smaller up to 90 degrees. The
// game's own cameras stay under that (70: a point counts to 11% past the
// picture's side), but at 21:9 the widened one is 101 degrees, and they
// vanished 8% inside the picture's sides and foot. The factors are the
// game's own, widened as the picture is.
constexpr uint32_t kCameraInView = 0x60;
void widen_point_test(const rt::Mem& m, uint32_t camera) {
    if (std::fabs(g_aspect - k43) <= 1e-4f && g_zoom == 1) return;
    const auto it = g_cameras.find(camera);
    if (it == g_cameras.end() || rt::ld32(m, camera + kCameraFov, 0) != it->second.set_fov) return;
    const uint32_t factor = std::bit_cast<uint32_t>(1.5707964f / std::bit_cast<float>(it->second.fov) * (k43 / g_aspect) / (it->second.race ? g_zoom : 1.0f));
    if (rt::ld32(m, camera + kCameraInView, 0) == factor) return;
    rt::st32(m, camera + kCameraInView, factor, 0);
    rt::st32(m, camera + kCameraInView + 4, factor, 0);
}

void road_rage_distance_begin(rt::Context& c) {
    widen_point_test({c.mem, c.mem_size}, c.ecx);
    const auto* settings = d3d_config().settings;
    if (!settings || settings->draw_distance == 1 || night(rt::Mem{c.mem, c.mem_size})) {
        if (!g_road_rage_distances.empty()) g_road_rage_distances.push_back({0, 0, 0});
        return;
    }

    // The point and bounds tests compare at +0x5C. Apply reads the same
    // field as the far plane passed to the context's projection builder.
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t address = c.ecx + 0x5C;
    for (const auto& pending : g_road_rage_distances) {
        if (pending.address == address && rt::ld32(m, address, 0) == pending.scaled) {
            g_road_rage_distances.push_back({address, pending.scaled, pending.scaled});
            return;
        }
    }
    extend_distance(m, address, settings->draw_distance, g_road_rage_distances);
}

void road_rage_distance_end(rt::Context& c) {
    restore_distance(rt::Mem{c.mem, c.mem_size}, g_road_rage_distances);
}

float game_aspect_ratio(float requested) {
    if (!(requested > 0)) return 16.0f / 9.0f;
    return std::clamp(requested, k43, kMaxGameAspect);
}

void road_rage_select_e3() { g_release = &kE3Cameras; }

void set_game_aspect(const rt::Mem&, float aspect, bool) {
    set_console_widescreen(false);
    g_aspect = game_aspect_ratio(aspect);
}

void hit_and_run_select_release(bool usa) { g_world_view = usa ? kUsaWorldView : kPalWorldView; }

// H&R's 0x153520 (the PAL release's addresses here and below) takes horizontal fov/aspect at [esp+4]/[esp+8].
// It stores both and derives the projection and frustum planes from them.
// Widen from the selected native console mode, preserving vertical FOV.
void hit_and_run_projection_built(rt::Context& c) {
    g_setting_cameras.emplace_back();
    const auto& cfg = d3d_config();
    if (!(cfg.native_aspect > 0)) {
        g_hit_and_run_cameras.erase(c.ecx);
        return;
    }
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t fov = rt::ld32(m, c.esp + 4, 0), aspect = rt::ld32(m, c.esp + 8, 0);
    // Logical readback is restored after every setter/apply. Each new call
    // therefore supplies native values, even if they coincide with a prior
    // widened pair (notably the game's 4:3 to 16:9 startup transition).
    const float original_fov = std::bit_cast<float>(fov), original_aspect = std::bit_cast<float>(aspect);
    if (!(original_fov > 0 && original_fov < 3.1415927f && original_aspect > 0) ||
        !std::isfinite(original_fov) || !std::isfinite(original_aspect)) {
        g_hit_and_run_cameras.erase(c.ecx);
        return;
    }
    const double scale = double(cfg.boot_aspect) / cfg.native_aspect;
    const float widened_fov = float(2 * std::atan(std::tan(0.5 * original_fov) * scale));
    const float widened_aspect = float(original_aspect * scale);
    const auto f = std::bit_cast<uint32_t>(widened_fov), a = std::bit_cast<uint32_t>(widened_aspect);
    g_hit_and_run_cameras[c.ecx] = {{fov, aspect, f, a}, 1.0f / std::tan(0.5f * widened_fov)};
    if (std::fabs(cfg.boot_aspect - cfg.native_aspect) <= 1e-4f) return;  // classification only at the native shape
    rt::st32(m, c.esp + 4, f, 0);
    rt::st32(m, c.esp + 8, a, 0);
    g_setting_cameras.back() = {c.ecx, fov, aspect};
}

// The engine reads FOV/aspect back for camera updates. Keep those
// logical values native after SetFOV; the derived frustum remains widened.
// 0x153520 uses its initial push ecx as a floating-point scratch slot;
// the final pop does not preserve the camera pointer. Save it at entry.
void hit_and_run_projection_finished(rt::Context& c) {
    restore_camera(c, g_setting_cameras);
}

// Apply reads +0x10/+0x14 into the render context's projection. Give that
// read the widened values temporarily, then restore the engine's originals.
// The stacks preserve each invocation's values across nested calls.
void hit_and_run_camera_apply(rt::Context& c) {
    g_applied_cameras.emplace_back();
    g_hit_and_run_active_camera = 0;
    const auto it = g_hit_and_run_cameras.find(c.ecx);
    if (it == g_hit_and_run_cameras.end()) return;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t fov = rt::ld32(m, c.ecx + 0x10, 0), aspect = rt::ld32(m, c.ecx + 0x14, 0);
    if (it->second.fov == fov && it->second.aspect == aspect) g_hit_and_run_active_camera = c.ecx;
    if (it->second.fov == fov && it->second.aspect == aspect &&
        (it->second.set_fov != fov || it->second.set_aspect != aspect)) {
        g_applied_cameras.back() = {c.ecx, fov, aspect};
        rt::st32(m, c.ecx + 0x10, it->second.set_fov, 0);
        rt::st32(m, c.ecx + 0x14, it->second.set_aspect, 0);
    }
}

void hit_and_run_camera_applied(rt::Context& c) {
    restore_camera(c, g_applied_cameras);
}

// The world layer opens one tView per player, renders the world, then
// closes it. Keep the far plane extended for that pass so the projection
// and frustum tests agree. Other tView callers keep their stock planes.
void hit_and_run_view_begin(rt::Context& c) {
    constexpr uint32_t kViewCamera = 0x18, kCameraFar = 0x1C;
    const auto* settings = d3d_config().settings;
    if (!settings || settings->draw_distance == 1) return;
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) != g_world_view.begin_return) return;
    const uint32_t camera = rt::ld32(m, c.ecx + kViewCamera, 0);
    extend_distance(m, camera + kCameraFar, settings->draw_distance, g_view_distances);
}

void hit_and_run_view_end(rt::Context& c) {
    if (g_view_distances.empty()) return;
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) == g_world_view.end_return) restore_distance(m, g_view_distances);
}

// WorldScene also builds a spatial search from a separate draw radius.
// Extend that query only while the world layer gathers its visible objects.
void hit_and_run_visibility_begin(rt::Context& c) {
    constexpr uint32_t kWorldSceneDrawRadius = 0x6C;
    const auto* settings = d3d_config().settings;
    if (!settings || settings->draw_distance == 1) return;
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, c.esp, 0) == g_world_view.visibility_return)
        extend_distance(m, c.ecx + kWorldSceneDrawRadius, settings->draw_distance, g_visibility_distances);
}

void hit_and_run_visibility_end(rt::Context& c) {
    if (c.ret_to == g_world_view.visibility_return)
        restore_distance(rt::Mem{c.mem, c.mem_size}, g_visibility_distances);
}

// GUI perspectives can have the same aspect as a map or startup camera.
// Match the FOV too, so those GUI draws keep their native proportions.
bool hit_and_run_camera_projection(float horizontal_cotangent, float aspect) {
    // A retired startup camera can share the GUI's 90-degree projection.
    // Only the camera currently applied to PDDI identifies world geometry.
    const auto it = g_hit_and_run_cameras.find(g_hit_and_run_active_camera);
    if (it == g_hit_and_run_cameras.end()) return false;
    const float shape = std::bit_cast<float>(it->second.set_aspect), cotangent = it->second.horizontal_cotangent;
    return std::fabs(shape - aspect) <= 1e-3f * aspect &&
           std::fabs(cotangent - horizontal_cotangent) <= 1e-3f * cotangent;
}

// The console's flat projection keeps the shape of the camera applied last.
// How much wider than the game's `aspect` is, if it's that camera's; or 1.
float hit_and_run_shape_widened(float aspect) {
    const auto it = g_hit_and_run_cameras.find(g_hit_and_run_active_camera);
    if (it == g_hit_and_run_cameras.end()) return 1;
    const float shape = std::bit_cast<float>(it->second.set_aspect), own = std::bit_cast<float>(it->second.aspect);
    return std::fabs(shape - aspect) <= 1e-3f * aspect ? shape / own : 1;
}

// Before SetFOV (0xD39D0): ecx the camera, [esp+4] the fov, [esp+8] the aspect.
void projection_built(rt::Context& c) {
    if (g_setting) return;
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t camera = c.ecx, aspect = rt::ld32(m, c.esp + 8, 0);
    uint32_t fov = rt::ld32(m, c.esp + 4, 0);
    uint32_t own = aspect;  // the game's aspect for this camera
    if (const auto it = g_cameras.find(camera); it != g_cameras.end() && aspect == it->second.set_aspect && aspect != it->second.aspect) {
        if (fov == it->second.set_fov) return;  // set again from its own widened values
        own = it->second.aspect;  // a new fov with the aspect read back (a camera animation's, 0xC8B5C)
    } else if (const auto given = g_given.find(aspect); given != g_given.end() && !std::ranges::contains(kGameAspects, aspect)) {
        // Another camera's, read back and given to this one: the aspect that
        // one was made from, and its fov too if both are copied. (Widened
        // twice otherwise; it ended the game.)
        own = given->second;
        for (const auto& [other, cam] : g_cameras)
            if (cam.set_aspect == aspect && cam.set_fov == fov) {
                fov = cam.fov;
                break;
            }
    }
    const uint32_t from = rt::ld32(m, c.esp, 0);
    const bool race = g_release == &kE3Cameras ? from == kE3RaceViewReturn : g_release == &kReleaseCameras && std::ranges::contains(kRaceViewReturns, from);
    const auto [f, a] = widened(fov, own, race);
    if (a != own) g_given[a] = own;
    rt::st32(m, c.esp + 4, f, 0);
    rt::st32(m, c.esp + 8, a, 0);
    g_cameras[camera] = {fov, own, f, a, race};
}

// Whether a camera was given this aspect here (widened, or at 4:3 the
// game's own), within the rounding of a projection built from it: what
// tells a draw through a camera from 2D laid out for the 4:3 screen (d3d.cpp).
bool camera_aspect(float aspect) {
    return std::ranges::any_of(g_cameras, [aspect](const auto& e) {
        return std::fabs(std::bit_cast<float>(e.second.set_aspect) - aspect) <= 1e-3f * aspect;
    });
}

bool set_field_of_view(uint32_t percent) {
    const float zoom = float(std::clamp(percent, 50u, 200u)) / 100.0f;
    return std::exchange(g_zoom, zoom) != zoom;
}

// After a change of shape: each camera widened before, still holding what it
// was given (and still a camera), set again from the game's values.
void rewiden_cameras(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    for (auto it = g_cameras.begin(); it != g_cameras.end();) {
        const uint32_t camera = it->first;
        Camera& cam = it->second;
        if (!std::ranges::contains(g_release->vtables, rt::ld32(m, camera, 0)) || rt::ld32(m, camera + kCameraFov, 0) != cam.set_fov ||
            rt::ld32(m, camera + kCameraAspect, 0) != cam.set_aspect) {
            it = g_cameras.erase(it);
            continue;
        }
        const auto [f, a] = widened(cam.fov, cam.aspect, cam.race);
        if (f != cam.set_fov || a != cam.set_aspect) {
            if (a != cam.aspect) g_given[a] = cam.aspect;
            const uint32_t ecx = c.ecx;
            g_setting = true;
            c.ecx = camera;
            call_guest(c, g_release->set_fov, {f, a});
            c.ecx = ecx;
            g_setting = false;
            cam.set_fov = f, cam.set_aspect = a;
        }
        ++it;
    }
}

}  // namespace qilin::host
