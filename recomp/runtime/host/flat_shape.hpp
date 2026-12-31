// What a draw's matrix is, told from its numbers alone: a flat (orthographic)
// layout, a perspective with its shape, or neither. Ours, for placing 2D on
// wide pictures (d3d.cpp, flat_layer); the console asks nothing of the kind,
// so a matrix of no known form is an answer here and never an error.
#pragma once

#include <cmath>

namespace qilin::host {

struct FlatShape {
    enum class Form { Flat, Perspective, Other } form = Form::Other;
    float aspect = 0, horizontal_cotangent = 0;  // a perspective's
};

inline FlatShape perspective_shape(float aspect, float horizontal_cotangent) {
    if (!std::isfinite(aspect) || !std::isfinite(horizontal_cotangent) || !(aspect > 0) || !(horizontal_cotangent > 0)) return {};
    return {FlatShape::Form::Perspective, aspect, horizontal_cotangent};
}

// D3DTS_PROJECTION, rows: w = x·_14 + y·_24 + z·_34 + _44. An upright
// orthographic projection or a perspective along z; its aspect is _22/_11.
inline FlatShape projection_shape(const float (&p)[16]) {
    const bool ortho = p[3] == 0 && p[7] == 0 && p[11] == 0 && p[15] != 0;
    const bool perspective = p[3] == 0 && p[7] == 0 && p[11] != 0 && p[15] == 0;
    if ((!ortho && !perspective) || p[1] != 0 || p[4] != 0 || p[0] == 0 || p[5] == 0) return {};
    if (!std::isfinite(p[0]) || !std::isfinite(p[5])) return {};
    if (ortho) return {FlatShape::Form::Flat};
    return perspective_shape(std::fabs(p[5] / p[0]), std::fabs(p[0]));
}

// A vertex program's position matrix, the x row at m[0], y at m[4], w at
// m[12]: the aspect is its y row's length over its x row's, each without its
// part along the w row.
inline FlatShape program_shape(const float* m) {
    const float* w = m + 12;
    const float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
    if (ww == 0) return w[3] == 0 || !std::isfinite(w[3]) ? FlatShape{} : FlatShape{FlatShape::Form::Flat};
    const auto length_off_w = [&](const float* r) {
        const float k = (r[0] * w[0] + r[1] * w[1] + r[2] * w[2]) / ww;
        const float x = r[0] - k * w[0], y = r[1] - k * w[1], z = r[2] - k * w[2];
        return std::sqrt(x * x + y * y + z * z);
    };
    const float across = length_off_w(m), down = length_off_w(m + 4);
    return perspective_shape(down / across, across / std::sqrt(ww));
}

}  // namespace qilin::host
