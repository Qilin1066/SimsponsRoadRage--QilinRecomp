// A texture pack's DDS picture as RGBA8 (bytes R, G, B, A): DXT1, DXT3 and
// DXT5 blocks (BC1 to BC3, by either header), BC7's and 32-bit pixels by their masks.
// The largest level only: the levels below are made as a PNG's are.
#pragma once

#include "../gfx/bc7.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace qilin::host {

inline bool dds_pixels(std::span<const uint8_t> file, uint32_t& width, uint32_t& height, std::vector<uint32_t>& rgba, std::string& error) {
    const auto u32 = [&](size_t at) {
        return uint32_t(file[at]) | uint32_t(file[at + 1]) << 8 | uint32_t(file[at + 2]) << 16 | uint32_t(file[at + 3]) << 24;
    };
    constexpr auto code = [](char a, char b, char c, char d) {
        return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
    };
    if (file.size() < 128 || u32(0) != code('D', 'D', 'S', ' ') || u32(4) != 124) return error = "it isn't a DDS file (another kind of picture with a .dds name?)", false;
    const uint32_t h = u32(12), w = u32(16);
    if (!w || !h || w > 16384 || h > 16384)
        return error = "the picture is " + std::to_string(w) + "x" + std::to_string(h) + " (each side must be 1 to 16384 pixels)", false;
    size_t at = 128;
    int blocks = 0;  // BC1, 2, 3, 7; 0: pixels
    std::array<uint32_t, 4> masks = {u32(92), u32(96), u32(100), (u32(80) & 1) ? u32(104) : 0};
    if (u32(80) & 4) {  // a four-character code
        const uint32_t kind = u32(84);
        if (kind == code('D', 'X', 'T', '1')) blocks = 1;
        else if (kind == code('D', 'X', 'T', '3')) blocks = 2;
        else if (kind == code('D', 'X', 'T', '5')) blocks = 3;
        else if (kind == code('D', 'X', '1', '0') && file.size() >= 148) {
            at = 148;
            switch (u32(128)) {  // DXGI_FORMAT
                case 28: case 29: masks = {0xFF, 0xFF00, 0xFF0000, 0xFF000000}; break;
                case 87: case 91: masks = {0xFF0000, 0xFF00, 0xFF, 0xFF000000}; break;
                case 71: case 72: blocks = 1; break;
                case 74: case 75: blocks = 2; break;
                case 77: case 78: blocks = 3; break;
                case 98: case 99: blocks = 7; break;
                default: return error = "its format (DXGI " + std::to_string(u32(128)) + ") can't be read: save it as DXT1, DXT5, BC7 or a PNG", false;
            }
        } else {
            return error = "its format can't be read: save it as DXT1, DXT5, BC7 or a PNG", false;
        }
    } else if (u32(88) != 32) {
        return error = "its pixels have " + std::to_string(u32(88)) + " bits: save it with 32, or as DXT1 or DXT5", false;
    }
    if (!blocks)
        for (const uint32_t m : masks)
            if (m && (std::popcount(m) != 8 || std::countr_zero(m) % 8)) return error = "its pixels aren't 8 bits a colour: save it as a PNG", false;
    const size_t across = (size_t(w) + 3) / 4, down = (size_t(h) + 3) / 4;
    const size_t need = blocks ? across * down * (blocks == 1 ? 8 : 16) : size_t(w) * h * 4;
    if (file.size() - at < need) return error = "it is cut short", false;
    rgba.resize(size_t(w) * h);
    if (!blocks) {
        for (size_t k = 0; k < rgba.size(); ++k) {
            const uint32_t v = u32(at + 4 * k);
            uint32_t out = masks[3] ? 0 : 0xFF000000u;
            for (int i = 0; i < 4; ++i)
                if (masks[size_t(i)]) out |= ((v & masks[size_t(i)]) >> std::countr_zero(masks[size_t(i)])) << (8 * i);
            rgba[k] = out;
        }
    } else if (blocks == 7) {
        for (size_t by = 0; by < down; ++by)
            for (size_t bx = 0; bx < across; ++bx, at += 16) {
                uint8_t px[16][4];
                gfx::bc7::decode(&file[at], px);
                for (size_t y = 0; y < 4 && by * 4 + y < h; ++y)
                    for (size_t x = 0; x < 4 && bx * 4 + x < w; ++x) std::memcpy(&rgba[(by * 4 + y) * w + bx * 4 + x], px[y * 4 + x], 4);
            }
    } else {
        for (size_t by = 0; by < down; ++by)
            for (size_t bx = 0; bx < across; ++bx, at += blocks == 1 ? 8 : 16) {
                const size_t c = blocks == 1 ? at : at + 8;
                const uint32_t c0 = uint32_t(file[c]) | uint32_t(file[c + 1]) << 8, c1 = uint32_t(file[c + 2]) | uint32_t(file[c + 3]) << 8, picks = u32(c + 4);
                const auto wide = [](uint32_t v) {  // 5:6:5 to three bytes
                    const uint32_t r = v >> 11, g = v >> 5 & 63, b = v & 31;
                    return std::array<uint32_t, 3>{r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2};
                };
                const auto e0 = wide(c0), e1 = wide(c1);
                std::array<uint32_t, 4> colour{};
                const bool four = blocks != 1 || c0 > c1;
                for (size_t n = 0; n < 4; ++n) {
                    uint32_t out = 0xFF000000u;
                    if (n == 3 && !four) out = 0;
                    else
                        for (size_t i = 0; i < 3; ++i) {
                            const uint32_t v = n == 0 ? e0[i] : n == 1 ? e1[i] : !four ? (e0[i] + e1[i]) / 2 : n == 2 ? (2 * e0[i] + e1[i]) / 3 : (e0[i] + 2 * e1[i]) / 3;
                            out |= v << (8 * i);
                        }
                    colour[n] = out;
                }
                std::array<uint32_t, 8> level{};
                uint64_t alpha = 0;
                if (blocks == 2) alpha = u32(at) | uint64_t(u32(at + 4)) << 32;
                if (blocks == 3) {
                    const uint32_t a0 = level[0] = file[at], a1 = level[1] = file[at + 1];
                    for (uint32_t n = 2; n < 8; ++n)
                        level[n] = a0 > a1 ? ((8 - n) * a0 + (n - 1) * a1) / 7 : n < 6 ? ((6 - n) * a0 + (n - 1) * a1) / 5 : n == 6 ? 0 : 255;
                    for (size_t k = 0; k < 6; ++k) alpha |= uint64_t(file[at + 2 + k]) << (8 * k);
                }
                for (size_t y = 0; y < 4 && by * 4 + y < h; ++y)
                    for (size_t x = 0; x < 4 && bx * 4 + x < w; ++x) {
                        const size_t k = y * 4 + x;
                        uint32_t v = colour[picks >> (2 * k) & 3];
                        if (blocks == 2) v = (v & 0xFFFFFFu) | uint32_t(alpha >> (4 * k) & 15) * 17u << 24;
                        if (blocks == 3) v = (v & 0xFFFFFFu) | level[size_t(alpha >> (3 * k) & 7)] << 24;
                        rgba[(by * 4 + y) * w + bx * 4 + x] = v;
                    }
            }
    }
    width = w, height = h;
    return true;
}

}  // namespace qilin::host
