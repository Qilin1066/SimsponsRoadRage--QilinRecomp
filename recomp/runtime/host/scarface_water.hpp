// Scarface's sea. The game draws the scene for the water's reflection into
// the back buffer at a part of its size (Direct3D's back-buffer scale), and
// that scale can still stand as the water itself is drawn, over the scene at
// full size. Followed there, it put the sea at half its place and size,
// against a depth it doesn't belong to: over the ground and the houses. The
// water is told by its shader's texture modes, as the reflection's own draws
// need the scale; its shader looks the reflection up by a transform apart
// from its position, which stays as it is.
#pragma once

#include <cstdint>

namespace qilin::host::scarface_water {

constexpr uint32_t kTextureModes = 1u | (6u << 5) | (6u << 10) | (1u << 15);

// Whether a draw into the back buffer (`width` × `height`) is the water over the full-size scene.
template <typename Rect>
constexpr bool over_scene(uint32_t texture_modes, bool depth_test, bool depth_write, const Rect& scissor, uint32_t width, uint32_t height) {
    return depth_test && depth_write && texture_modes == kTextureModes && scissor.x == 0 && scissor.y == 0 &&
           uint32_t(scissor.w) == width && uint32_t(scissor.h) == height;
}
// The scale its vertices are placed at, of the console's.
constexpr float scene_scale(float guest) { return guest > 0 && guest < 1 ? 1.0f : guest; }

}  // namespace qilin::host::scarface_water
