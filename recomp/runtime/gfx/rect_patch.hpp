// Tensor-product weights for rectangular Direct3D patches.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace qilin::gfx::rect_patch {

enum class Basis : uint32_t { Bezier = 0, BSpline = 1, CatmullRom = 2 };
inline constexpr std::size_t kMaxControls = 6;

struct AxisWeights {
    std::array<float, kMaxControls> value{};
    std::array<float, kMaxControls> derivative{};
    std::size_t count = 0;
};

constexpr bool supports(Basis basis, uint32_t degree) {
    switch (basis) {
        case Basis::Bezier:
        case Basis::BSpline: return degree == 1 || degree == 3 || degree == 5;
        case Basis::CatmullRom: return degree == 3;
    }
    return false;
}

// The number of spans in one direction, or zero for an invalid control grid.
// B-spline and Catmull–Rom spans start at consecutive controls.
constexpr uint32_t span_count(Basis basis, uint32_t degree, uint32_t control_count) {
    if (!supports(basis, degree) || control_count <= degree) return 0;
    if (basis == Basis::Bezier) return control_count == degree + 1 ? 1 : 0;
    return control_count - degree;
}

namespace detail {

// Bernstein or uniform-knot Cox–de Boor recurrence. Each row stores the
// active terms on the same interval. The lower row is offset by one control.
constexpr void raise_degree(std::array<float, kMaxControls>& row, uint32_t degree, float t, Basis basis) {
    const float d = float(degree);
    for (uint32_t i = degree; i > 0; --i) {
        if (basis == Basis::Bezier)
            row[i] = (1.0f - t) * row[i] + t * row[i - 1];
        else
            row[i] = ((float(i + 1) - t) * row[i] + (d - float(i) + t) * row[i - 1]) / d;
    }
    row[0] *= basis == Basis::Bezier ? 1.0f - t : (1.0f - t) / d;
}

}  // namespace detail

// One span at local t in [0, 1]. The derivative uses this same parameter.
constexpr std::optional<AxisWeights> weights(Basis basis, uint32_t degree, float t) {
    if (!supports(basis, degree) || !(0.0f <= t && t <= 1.0f)) return std::nullopt;
    AxisWeights out;
    out.count = degree + 1;
    if (basis == Basis::CatmullRom) {
        // The middle controls are the two endpoints. The outside controls
        // determine the finite-difference tangents there.
        const float t2 = t * t;
        const float one_minus_t = 1.0f - t;
        out.value = {-0.5f * t * one_minus_t * one_minus_t,
                     1.0f + t2 * (1.5f * t - 2.5f),
                     0.5f * t + t2 * (2.0f - 1.5f * t),
                     -0.5f * t2 * one_minus_t};
        out.derivative = {-0.5f + 2.0f * t - 1.5f * t2,
                          -5.0f * t + 4.5f * t2,
                          0.5f + 4.0f * t - 4.5f * t2,
                          -t + 1.5f * t2};
        return out;
    }

    out.value[0] = 1.0f;
    for (uint32_t d = 1; d < degree; ++d) detail::raise_degree(out.value, d, t, basis);
    const float factor = basis == Basis::Bezier ? float(degree) : 1.0f;
    float before = 0.0f;
    for (std::size_t i = 0; i < out.count; ++i) {
        const float after = out.value[i];
        out.derivative[i] = factor * (before - after);
        before = after;
    }
    detail::raise_degree(out.value, degree, t, basis);
    return out;
}

using Vec4 = std::array<float, 4>;

struct Sample {
    Vec4 value{};
    Vec4 du{};
    Vec4 dv{};
};

// Controls start at the first point of this span. Stride is measured in
// controls. Advance the input span to select another part of a larger grid.
constexpr std::optional<Sample> evaluate(std::span<const Vec4> control, std::size_t stride,
                                         const AxisWeights& u, const AxisWeights& v) {
    if (!u.count || !v.count || u.count > kMaxControls || v.count > kMaxControls ||
        stride < u.count || control.size() < u.count || v.count - 1 > (control.size() - u.count) / stride)
        return std::nullopt;

    Sample out;
    for (std::size_t y = 0; y < v.count; ++y) {
        for (std::size_t x = 0; x < u.count; ++x) {
            const Vec4& p = control[y * stride + x];
            const float value = u.value[x] * v.value[y];
            const float du = u.derivative[x] * v.value[y];
            const float dv = u.value[x] * v.derivative[y];
            for (std::size_t k = 0; k < p.size(); ++k) {
                out.value[k] += value * p[k];
                out.du[k] += du * p[k];
                out.dv[k] += dv * p[k];
            }
        }
    }
    return out;
}

namespace detail {

constexpr std::array<uint32_t, 4> position_key(const Vec4& point) {
    return std::bit_cast<std::array<uint32_t, 4>>(point);
}

struct GuardTerm {
    Vec4 point;
    double weight;
};

// Accumulate in a fixed order even when the adjoining span is transposed or
// its controls run backwards. Zero-weight controls are outside the curve.
constexpr Vec4 guard_sum(std::span<GuardTerm> terms) {
    std::ranges::sort(terms, {}, [](const GuardTerm& term) {
        return std::pair{position_key(term.point), term.weight};
    });
    std::array<double, 4> sum{};
    for (const auto& term : terms)
        for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += term.weight * term.point[i];
    return {float(sum[0]), float(sum[1]), float(sum[2]), float(sum[3])};
}

constexpr float guard_parameter(float t, float factor, bool fractional, bool reverse) {
    if (!fractional) {
        const auto count = uint32_t(factor);
        const auto sample = uint32_t(double(t) * count + 0.5);
        return float(reverse ? count - sample : sample) / float(count);
    }
    if (t == 0.5f) return t;
    if (t == 0.0f || t == 1.0f) return reverse ? 1.0f - t : t;
    const bool far_half = t > 0.5f;
    const double distance = far_half ? 1.0 - double(t) : double(t);
    const auto sample = uint32_t(distance * factor + 0.5);
    const float position = float(sample) * (1.0f / factor);
    return far_half != reverse ? 1.0f - position : position;
}

}  // namespace detail

// The host evaluates an independent position curve on each span boundary.
// This uses the same boundary data in either traversal direction, following
// Moreton's guard-curve and reversed-transition construction (sections 8.1–2).
struct PositionGuards {
    struct Curve {
        std::array<Vec4, kMaxControls> control{};
        bool reverse = false;
    };

    std::array<Curve, 4> curves{};
    std::array<Vec4, 4> corners{};
    Basis basis = Basis::Bezier;
    uint32_t degree = 0;

    constexpr std::optional<Vec4> sample(const std::array<float, 2>& uv, const std::array<float, 4>& factors,
                                         bool fractional) const {
        const auto [u, v] = uv;
        const bool on_u_edge = u == 0.0f || u == 1.0f;
        const bool on_v_edge = v == 0.0f || v == 1.0f;
        if (!on_u_edge && !on_v_edge) return std::nullopt;
        if (on_u_edge && on_v_edge) return corners[(v == 1.0f ? 2 : 0) + (u == 1.0f ? 1 : 0)];
        const std::size_t side = on_v_edge ? (v == 0.0f ? 0 : 2) : (u == 0.0f ? 3 : 1);
        const auto& curve = curves[side];
        // Recover the sample ordinal before reversing. Complementing a
        // rounded parameter can move it by one or more floating-point units.
        const float t = detail::guard_parameter(on_v_edge ? u : v, factors[side], fractional, curve.reverse);
        const auto w = *weights(basis, degree, t);
        std::array<double, 4> value{};
        for (std::size_t i = 0; i < w.count; ++i)
            for (std::size_t j = 0; j < value.size(); ++j)
                value[j] += double(w.value[i]) * curve.control[i][j];
        return Vec4{float(value[0]), float(value[1]), float(value[2]), float(value[3])};
    }
};

constexpr std::optional<PositionGuards> position_guards(std::span<const Vec4> points, std::size_t stride,
                                                        Basis basis, uint32_t degree) {
    if (!supports(basis, degree)) return std::nullopt;
    const std::size_t count = degree + 1;
    if (stride < count || points.size() < count || count - 1 > (points.size() - count) / stride)
        return std::nullopt;

    PositionGuards guards;
    guards.basis = basis;
    guards.degree = degree;
    const std::array end_weights{*weights(basis, degree, 0.0f), *weights(basis, degree, 1.0f)};
    for (std::size_t side = 0; side < 4; ++side) {
        const auto& end = end_weights[side == 1 || side == 2];
        const bool along_u = side % 2 == 0;
        auto& curve = guards.curves[side];
        for (std::size_t along = 0; along < count; ++along) {
            std::array<detail::GuardTerm, kMaxControls> terms{};
            std::size_t used = 0;
            for (std::size_t across = 0; across < count; ++across) {
                const float weight = end.value[across];
                if (weight == 0.0f) continue;
                const std::size_t index = along_u ? across * stride + along : along * stride + across;
                terms[used++] = {points[index], weight};
            }
            curve.control[along] = detail::guard_sum(std::span(terms).first(used));
        }
        auto controls = std::span(curve.control).first(count);
        const auto reversed = std::ranges::subrange(controls.rbegin(), controls.rend());
        curve.reverse = std::ranges::lexicographical_compare(reversed, controls, {}, detail::position_key, detail::position_key);
        if (curve.reverse) std::ranges::reverse(controls);
    }
    // Evaluate corners from the tensor coefficients in one pass, independent
    // of which of its two curves supplied a particular mesh vertex.
    for (std::size_t corner = 0; corner < 4; ++corner) {
        const auto& u = end_weights[corner % 2];
        const auto& v = end_weights[corner / 2];
        std::array<detail::GuardTerm, kMaxControls * kMaxControls> terms{};
        std::size_t used = 0;
        for (std::size_t y = 0; y < count; ++y)
            for (std::size_t x = 0; x < count; ++x) {
                const double weight = double(u.value[x]) * v.value[y];
                if (weight != 0.0) terms[used++] = {points[y * stride + x], weight};
            }
        guards.corners[corner] = detail::guard_sum(std::span(terms).first(used));
    }
    return guards;
}

struct Mesh {
    std::vector<std::array<float, 2>> params;
    std::vector<uint32_t> indices;
};

inline constexpr uint32_t kMaxSegments = 64;
using EdgeSamples = std::array<std::span<const float>, 4>;

namespace detail {

enum class Stitch { Integer, SampleOrder, Fractional };

struct PatchAxes {
    bool transpose = false;
    bool flip_u = false;
    bool flip_v = false;
};

constexpr Mesh mesh_from_edges(const EdgeSamples& samples, Stitch stitch,
                               const std::array<bool, 4>& reverse_edges = {}, PatchAxes axes = {}) {
    std::array<uint32_t, 4> edges{};
    for (std::size_t side = 0; side < edges.size(); ++side) edges[side] = uint32_t(samples[side].size() - 1);
    const bool regular = std::ranges::equal(samples[0], samples[2]) && std::ranges::equal(samples[1], samples[3]);
    const uint32_t max_x = std::max(edges[0], edges[2]), max_y = std::max(edges[1], edges[3]);
    const uint32_t nx = regular ? max_x : std::max(max_x, 3u) - 2;
    const uint32_t ny = regular ? max_y : std::max(max_y, 3u) - 2;
    const float inset_x = regular ? 0.0f : 1.0f / float(nx + 2);
    const float inset_y = regular ? 0.0f : 1.0f / float(ny + 2);
    const uint32_t boundary = regular ? 0 : edges[0] + edges[1] + edges[2] + edges[3];
    const uint32_t stride = nx + 1;
    Mesh mesh;
    mesh.params.reserve(stride * (ny + 1) + boundary);
    mesh.indices.reserve(3 * (2 * nx * ny + (regular ? 0 : boundary + 2 * (nx + ny))));
    const auto vertex = [&](double u, double v) {
        if (axes.flip_u) u = 1.0 - u;
        if (axes.flip_v) v = 1.0 - v;
        if (axes.transpose) std::swap(u, v);
        mesh.params.push_back({float(u), float(v)});
    };
    const bool reverse_winding = axes.transpose ^ axes.flip_u ^ axes.flip_v;
    const auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
        if (reverse_winding) std::swap(b, c);
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    };
    const auto grid_position = [&](uint32_t i, uint32_t count, float inset, std::span<const float> edge) -> double {
        if (stitch == Stitch::Integer) {
            if (regular) return double(i) / count;
            return double(i + 1) / (count + 2);
        }
        if (regular) return edge[i];
        return inset + (1.0f - 2.0f * inset) * (float(i) / float(count));
    };
    for (uint32_t y = 0; y <= ny; ++y) {
        const double v = grid_position(y, ny, inset_y, samples[1]);
        for (uint32_t x = 0; x <= nx; ++x) {
            const double u = grid_position(x, nx, inset_x, samples[0]);
            vertex(u, v);
            if (x && y) {
                const uint32_t bottom_right = y * stride + x, top_right = bottom_right - stride;
                triangle(top_right - 1, top_right, bottom_right);
                triangle(top_right - 1, bottom_right, bottom_right - 1);
            }
        }
    }
    if (regular) return mesh;

    // Each side omits its last corner, which is the next side's first vertex.
    std::array<uint32_t, 4> start{};
    for (uint32_t side = 0; side < 4; ++side) {
        start[side] = uint32_t(mesh.params.size());
        const uint32_t count = edges[side];
        for (uint32_t k = 0; k < count; ++k) {
            const double forward = stitch == Stitch::Integer ? double(k) / count : samples[side][k];
            const double reverse = stitch == Stitch::Integer ? double(count - k) / count : samples[side][count - k];
            switch (side) {
                case 0: vertex(forward, 0.0); break;
                case 1: vertex(1.0, forward); break;
                case 2: vertex(reverse, 1.0); break;
                case 3: vertex(0.0, reverse); break;
            }
        }
    }

    for (uint32_t side = 0; side < 4; ++side) {
        const uint32_t outer = edges[side], inner = side % 2 ? ny : nx;
        const bool reverse = reverse_edges[side];
        const auto outer_index = [&](uint32_t k) {
            if (reverse) k = outer - k;
            return k < outer ? start[side] + k : start[(side + 1) % 4];
        };
        const auto inner_index = [&](uint32_t k) {
            if (reverse) k = inner - k;
            switch (side) {
                case 0: return k;
                case 1: return k * stride + nx;
                case 2: return ny * stride + nx - k;
                default: return (ny - k) * stride;
            }
        };
        const auto stitch_triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
            if (reverse) std::swap(b, c);
            triangle(a, b, c);
        };
        // Henry Moreton, Watertight Tessellation using Forward Differencing,
        // Figure 8. The accumulator compares the two next segment midpoints.
        int32_t q = int32_t(inner) - int32_t(outer);
        const auto outer_first = [&](uint32_t o, uint32_t i) {
            switch (stitch) {
                case Stitch::Integer: return q < 0;
                // US6504537B1, Figures 3E–G. Start on the inside and
                // alternate while both chains have a remaining segment.
                case Stitch::Fractional: return o < i;
                case Stitch::SampleOrder:
                    const float next = side < 2 ? samples[side][o + 1] : 1.0f - samples[side][outer - o - 1];
                    return next <= float(i + 1) / float(inner);
            }
            return false;
        };
        uint32_t o = 0, i = 0;
        while (o < outer || i < inner) {
            if (o < outer && (i == inner || outer_first(o, i))) {
                stitch_triangle(outer_index(o), outer_index(o + 1), inner_index(i));
                ++o;
                q += 2 * int32_t(inner);
            } else {
                stitch_triangle(outer_index(o), inner_index(i + 1), inner_index(i));
                ++i;
                q -= 2 * int32_t(outer);
            }
        }
    }
    return mesh;
}

}  // namespace detail

// Edge order is top, right, bottom, left, each with increasing U or V and
// exact endpoints 0 and 1. Triangles wind positively in (u,v).
constexpr std::optional<Mesh> tessellate_edges(const EdgeSamples& samples) {
    for (const auto edge : samples) {
        if (edge.size() < 2 || edge.size() > kMaxSegments + 1 || edge.front() != 0.0f || edge.back() != 1.0f)
            return std::nullopt;
        for (std::size_t i = 1; i < edge.size(); ++i)
            if (!(edge[i] > edge[i - 1])) return std::nullopt;
    }
    return detail::mesh_from_edges(samples, detail::Stitch::SampleOrder);
}

constexpr std::optional<Mesh> tessellate(const std::array<uint32_t, 4>& counts) {
    for (uint32_t count : counts)
        if (!count || count > kMaxSegments) return std::nullopt;

    // The retail evaluator makes U the longer strip axis, then puts each
    // larger opposing edge on the low side (Dark Summit 0x16B491–0x16B5E9).
    std::array<uint32_t, 4> canonical = counts;
    detail::PatchAxes axes;
    axes.transpose = std::max(counts[1], counts[3]) > std::max(counts[0], counts[2]);
    if (axes.transpose) canonical = {counts[3], counts[2], counts[1], counts[0]};
    axes.flip_u = canonical[3] < canonical[1];
    axes.flip_v = canonical[0] < canonical[2];
    if (axes.flip_u) std::swap(canonical[1], canonical[3]);
    if (axes.flip_v) std::swap(canonical[0], canonical[2]);

    std::array<std::array<float, kMaxSegments + 1>, 4> positions{};
    EdgeSamples samples{};
    for (std::size_t side = 0; side < canonical.size(); ++side) {
        const uint32_t count = canonical[side];
        for (uint32_t i = 0; i <= count; ++i) positions[side][i] = float(i) / float(count);
        samples[side] = std::span(positions[side]).first(count + 1);
    }
    return detail::mesh_from_edges(samples, detail::Stitch::Integer, {}, axes);
}

struct FractionalEdge {
    // The SDK adds one half to the per-span factor before the fractional
    // evaluator. A factor of 64.5 can therefore produce 66 intervals.
    std::array<float, kMaxSegments + 3> positions{};
    uint32_t segments = 0;

    constexpr std::span<const float> samples() const { return {positions.data(), segments + 1}; }
};

// The Xbox splits the edge in half. Samples advance by 1/f from each
// endpoint, and both halves end at the exact midpoint.
constexpr std::optional<FractionalEdge> fractional_edge(float factor) {
    if (!(factor >= 1.0f && factor <= float(kMaxSegments) + 0.5f)) return std::nullopt;
    // The x87 evaluator truncates this expression before rounding to float.
    const uint32_t half = uint32_t(double(factor) * 0.5 + double(0.999f));
    const float step = 1.0f / factor;
    FractionalEdge out;
    out.segments = 2 * half;
    out.positions[half] = 0.5f;
    out.positions[out.segments] = 1.0f;
    for (uint32_t k = 1; k < half; ++k) {
        const float position = float(k) * step;
        out.positions[k] = position;
        out.positions[out.segments - k] = 1.0f - position;
    }
    return out;
}

// Four fractional quadrants with the seam factor averaged from opposite
// outer edges. Each transition begins away from the fractional segment.
constexpr std::optional<Mesh> tessellate_fractional(const std::array<float, 4>& factors) {
    const std::array<float, 6> rates{factors[0], factors[1], factors[2], factors[3],
                                     0.5f * (factors[0] + factors[2]), 0.5f * (factors[1] + factors[3])};
    std::array<std::array<FractionalEdge, 2>, 6> halves{};
    for (std::size_t side = 0; side < rates.size(); ++side) {
        const auto edge = fractional_edge(rates[side]);
        if (!edge) return std::nullopt;
        const uint32_t half = edge->segments / 2;
        halves[side][0].segments = halves[side][1].segments = half;
        for (uint32_t k = 0; k <= half; ++k) {
            halves[side][0].positions[k] = 2.0f * edge->positions[k];
            halves[side][1].positions[k] = 2.0f * (edge->positions[half + k] - 0.5f);
        }
    }

    constexpr std::size_t u_seam = 4, v_seam = 5;
    Mesh result;
    // Merge nodes on the two internal axes so triangles from neighboring
    // quarters share their seam and center indices.
    using SeamVertex = std::pair<std::array<float, 2>, uint32_t>;
    std::vector<SeamVertex> shared;
    for (std::size_t y = 0; y < 2; ++y) {
        for (std::size_t x = 0; x < 2; ++x) {
            const EdgeSamples edges{halves[y ? u_seam : 0][x].samples(), halves[x ? 1 : v_seam][y].samples(),
                                    halves[y ? 2 : u_seam][x].samples(), halves[x ? v_seam : 3][y].samples()};
            // Horizontal edges march toward u=0.5 and vertical edges toward
            // v=0.5, including the edges along the two internal seams.
            const std::array<bool, 4> reverse{x != 0, y != 0, x == 0, y == 0};
            const Mesh quarter = detail::mesh_from_edges(edges, detail::Stitch::Fractional, reverse);
            std::vector<uint32_t> vertices;
            vertices.reserve(quarter.params.size());
            for (auto uv : quarter.params) {
                uv = {0.5f * (uv[0] + float(x)), 0.5f * (uv[1] + float(y))};
                uint32_t index = uint32_t(result.params.size());
                if (uv[0] == 0.5f || uv[1] == 0.5f) {
                    const auto match = std::ranges::find(shared, uv, &SeamVertex::first);
                    if (match == shared.end()) shared.emplace_back(uv, index);
                    else index = match->second;
                }
                if (index == result.params.size()) result.params.push_back(uv);
                vertices.push_back(index);
            }
            for (uint32_t index : quarter.indices) result.indices.push_back(vertices[index]);
        }
    }
    return result;
}

}  // namespace qilin::gfx::rect_patch
