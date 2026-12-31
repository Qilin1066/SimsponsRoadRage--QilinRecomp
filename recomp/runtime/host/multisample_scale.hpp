// Direct3D's scale for positions while a multisample mode is on. A title can
// draw a pass into a surface without multisampling at two or four samples a
// pixel (D3DRS_MULTISAMPLEMODE, D3DRS_MULTISAMPLERENDERTARGETMODE), to fill it
// faster: the GPU's pixels are then twice as wide, or as wide and high, half
// as many cover the surface, and Direct3D halves the positions to match. The
// surface is as large as before. The renderer draws at the surface's own size,
// where nothing is to be halved.
//
// Scarface draws its sky, its water and more so, at four samples, into the back
// buffer the scene is in: halved, the sky ended half way down to the horizon
// and the sea lay over the ground, the fences and the houses.
#pragma once

#include <array>
#include <cstdint>

namespace qilin::host::multisample {

constexpr uint32_t kHalved = 0x8000;  // the device's flag for positions halved so (0x32D740 in Scarface)

// The scale of the positions in the surface's own pixels, of the device's.
// `mode`: the render state for the kind of surface drawn into (1: two samples
// a pixel, side by side; 2: four).
constexpr std::array<float, 2> surface_scale(float x, float y, uint32_t device_flags, uint32_t mode) {
    if (!(device_flags & kHalved) || !mode) return {x, y};
    return {x * 2, mode == 2 ? y * 2 : y};
}

}  // namespace qilin::host::multisample
