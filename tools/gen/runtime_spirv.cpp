// Rebuild the qilin_generate_runtime_spirv target after changing these
// fixed shaders and redirect its stdout to recomp/runtime/gfx/runtime_spirv.inc.
// The player build uses the checked-in output.
#include <cinttypes>
#include <cstdio>
#include <vector>

#include "spirv.hpp"

namespace {
namespace spv = qilin::gfx::spv;

constexpr uint32_t kDepthUnpackGroupSize = 8;

std::vector<uint32_t> quincunx_shader() {
    using namespace spv;
    Builder b(Stage::Fragment);
    const Id u = b.t_uint(), f = b.t_float(), rgba = b.t_vec(4);
    const Id input = b.builtin_var(Storage::Input, rgba, builtin::FragCoord);
    const Id output = b.output(rgba, 0);
    const Id sampled = b.t_sampler2d();
    const Id image = b.op(op::Image, b.t_image2d(), {b.load(sampled, b.sampler(sampled, 0, 0))});
    const Id block = b.t_struct({u, u, u, u});
    b.decorate(block, deco::Block);
    for (uint32_t i = 0; i < 4; ++i) b.member_offset(block, i, 4 * i);
    const Id params = b.var(Storage::PushConstant, block);
    const auto param = [&](uint32_t i) {
        return b.load(u, b.op(op::AccessChain, b.t_ptr(Storage::PushConstant, u), {params, b.c_uint(i)}));
    };
    const Id width = param(0), height = param(1), scale_x = param(2), scale_y = param(3);
    const Id position = b.load(rgba, input);
    const Id x = b.op(op::ConvertFToU, u, {b.extract(f, position, 0)});
    const Id y = b.op(op::ConvertFToU, u, {b.extract(f, position, 1)});
    const auto add = [&](Id a, Id d) { return b.op(op::IAdd, u, {a, d}); };
    const auto next = [&](Id coord, Id stride, Id extent) {
        const Id other = add(coord, stride);
        const Id in_range = b.op(op::ULessThan, b.t_bool(), {other, extent});
        return b.op(op::Select, u, {in_range, other, coord});
    };
    const auto read = [&](Id sx, Id sy) {
        const Id at = b.op(op::CompositeConstruct, b.t_uvec(2), {sx, sy});
        const Id color = b.op(op::ImageFetch, rgba, {image, at, 2, b.c_int(0)});  // Lod 0
        return b.ext(glsl::RoundEven, rgba, {b.op(op::VectorTimesScalar, rgba, {color, b.c_float(255.0f)})});
    };
    // An Xbox 1.0 capture measures raw taps (-1, 0), (+1, 0), (-1, +1), (+1, +1).
    // The stock 2x resolve samples at U = 2x + 1.5, selecting the odd texel.
    // Clamp in packed memory, preserving the subpixel within each phase upscaled.
    const Id guest_x = b.op(op::UDiv, u, {x, scale_x});
    const Id base = add(x, b.op(op::IMul, u, {guest_x, scale_x}));
    const Id center_x = add(base, scale_x);
    const Id right = next(center_x, scale_x, add(width, width));
    const Id bottom = next(y, scale_y, height);
    const auto sum = [&](Id a, Id d) { return b.op(op::FAdd, rgba, {a, d}); };
    const Id corners = sum(sum(read(base, y), read(right, y)), sum(read(base, bottom), read(right, bottom)));
    const Id center = b.op(op::VectorTimesScalar, rgba, {read(center_x, y), b.c_float(0.5f)});
    const Id filtered = sum(center, b.op(op::VectorTimesScalar, rgba, {corners, b.c_float(0.125f)}));
    // Quantize explicitly. A white impulse gives byte 128 at the center and
    // 32 at a corner on the Xbox. Use ties-to-even until tie data is available.
    const Id bytes = b.ext(glsl::RoundEven, rgba, {filtered});
    b.store(output, b.op(op::VectorTimesScalar, rgba, {bytes, b.c_float(1.0f / 255.0f)}));
    return b.finish({input, output});
}

// Each invocation consumes four RGBA texels and writes four depth words and
// one stencil word. Aligning rows to a stencil word avoids overlapping stores
// and keeps both copy offsets four-byte aligned without an 8-bit storage feature.
std::vector<uint32_t> depth_unpack_shader() {
    using namespace spv;
    Builder b(Stage::Compute);
    const Id u = b.t_uint(), f = b.t_float(), zero = b.c_uint(0);
    const Id uint3 = b.t_uvec(3);
    const Id iv = b.builtin_var(Storage::Input, uint3, builtin::GlobalInvocationId);
    const Id input_type = b.t_sampler2d();
    const Id input = b.sampler(input_type, 0, 0);
    const Id words = b.t_runtime_array(u);
    const Id storage = b.t_struct({words});
    b.decorate(words, deco::ArrayStride, {4});
    b.decorate(storage, deco::BufferBlock);  // Uniform + BufferBlock denotes SSBO in SPIR-V 1.0.
    b.member_offset(storage, 0, 0);
    const Id output = b.var(Storage::Uniform, storage);
    b.decorate(output, deco::DescriptorSet, {0});
    b.decorate(output, deco::Binding, {1});
    const Id inputs = b.t_struct({u, u, u, u});
    b.decorate(inputs, deco::Block);
    for (uint32_t i = 0; i < 4; ++i) b.member_offset(inputs, i, 4 * i);
    const Id params = b.var(Storage::PushConstant, inputs);
    const auto param = [&](uint32_t i) {
        const Id ptr = b.op(op::AccessChain, b.t_ptr(Storage::PushConstant, u), {params, b.c_uint(i)});
        return b.load(u, ptr);
    };
    const auto store_word = [&](Id index, Id value) {
        const Id ptr = b.op(op::AccessChain, b.t_ptr(Storage::Uniform, u), {output, zero, index});
        b.store(ptr, value);
    };
    const Id width = param(0), height = param(1), words_per_row = param(2);
    const Id float_depth = b.op(op::INotEqual, b.t_bool(), {param(3), zero});
    const Id invocation = b.load(uint3, iv);
    const Id x = b.extract(u, invocation, 0), y = b.extract(u, invocation, 1);
    const auto less = [&](Id left, Id right) { return b.op(op::ULessThan, b.t_bool(), {left, right}); };
    b.begin_if(b.op(op::LogicalAnd, b.t_bool(), {less(x, words_per_row), less(y, height)}));
    const Id row = b.op(op::IMul, u, {y, words_per_row});
    const Id index = b.op(op::IAdd, u, {row, x});
    const Id depth_index = b.op(op::IMul, u, {index, b.c_uint(4)});
    const Id last_x = b.op(op::ISub, u, {width, b.c_uint(1)});
    const Id image = b.op(op::Image, b.t_image2d(), {b.load(input_type, input)});
    const Id rgba = b.t_vec(4), uint2 = b.t_uvec(2), uint4 = b.t_uvec(4);
    Id stencil = zero;
    for (uint32_t i = 0; i < 4; ++i) {
        const Id pixel = b.op(op::IAdd, u, {b.op(op::IMul, u, {x, b.c_uint(4)}), b.c_uint(i)});
        const Id safe_x = b.op(op::Select, u, {less(pixel, width), pixel, last_x});
        const Id pos = b.op(op::CompositeConstruct, uint2, {safe_x, y});
        const Id color = b.op(op::ImageFetch, rgba, {image, pos, 2, b.c_int(0)});  // Lod 0
        const Id scaled = b.op(op::VectorTimesScalar, rgba, {color, b.c_float(255.0f)});
        const Id bytes = b.op(op::ConvertFToU, uint4, {b.ext(glsl::RoundEven, rgba, {scaled})});
        const Id red = b.op(op::ShiftLeftLogical, u, {b.extract(u, bytes, 0), b.c_uint(8)});
        const Id green = b.extract(u, bytes, 1);
        const Id blue = b.op(op::ShiftLeftLogical, u, {b.extract(u, bytes, 2), b.c_uint(8 * i)});
        const Id alpha = b.op(op::ShiftLeftLogical, u, {b.extract(u, bytes, 3), b.c_uint(16)});
        const Id depth = b.op(op::BitwiseOr, u, {alpha, b.op(op::BitwiseOr, u, {red, green})});
        const Id normalized = b.op(op::FDiv, f, {b.op(op::ConvertUToF, f, {depth}), b.c_float(16777215.0f)});
        const Id depth_word = b.op(op::Select, u, {float_depth, b.op(op::Bitcast, u, {normalized}), depth});
        store_word(b.op(op::IAdd, u, {depth_index, b.c_uint(i)}), depth_word);
        stencil = b.op(op::BitwiseOr, u, {stencil, blue});
    }
    const Id depth_size = b.op(op::IMul, u, {b.op(op::IMul, u, {height, words_per_row}), b.c_uint(4)});
    store_word(b.op(op::IAdd, u, {index, depth_size}), stencil);
    b.end_if();
    return b.finish({iv}, kDepthUnpackGroupSize, kDepthUnpackGroupSize);
}

// A triangle over the destination rectangle: position xy, texture coordinate zw.
// The CRT's settings come in as a second attribute, the same at each
// vertex: (0, 1, scanlines, mask).
std::vector<uint32_t> present_vs() {
    spv::Builder b{spv::Stage::Vertex};
    const spv::Id f = b.t_float(), v4 = b.t_vec(4);
    const spv::Id in = b.input(v4, 0), params_in = b.input(v4, 1);
    const spv::Id v = b.load(v4, in);
    const spv::Id pos = b.builtin_var(spv::Storage::Output, v4, spv::builtin::Position);
    b.store(pos, b.vec4(b.extract(f, v, 0), b.extract(f, v, 1), b.c_float(0), b.c_float(1)));
    const spv::Id out = b.output(v4, 0), params_out = b.output(v4, 1);
    b.store(out, b.vec4(b.extract(f, v, 2), b.extract(f, v, 3), b.c_float(0), b.c_float(0)));
    b.store(params_out, b.load(v4, params_in));
    return b.finish({in, params_in, pos, out, params_out});
}

void write_shader(const char* name, const std::vector<uint32_t>& words) {
    std::printf("inline constexpr uint32_t %s[] = {\n", name);
    for (size_t i = 0; i < words.size(); ++i) {
        if (i % 4 == 0) std::printf("    ");
        std::printf("0x%08" PRIx32 ",", words[i]);
        std::putchar(i % 4 == 3 || i + 1 == words.size() ? '\n' : ' ');
    }
    std::puts("};");
}

}  // namespace

int main() {
    std::puts("// Generated by tools/gen/runtime_spirv.cpp. Do not edit.");
    write_shader("kQuincunxFragment", quincunx_shader());
    std::printf("inline constexpr uint32_t kDepthUnpackGroupSize = %" PRIu32 ";\n", kDepthUnpackGroupSize);
    write_shader("kDepthUnpackCompute", depth_unpack_shader());
    write_shader("kPresentVertex", present_vs());
    return std::fflush(stdout) == 0 && !std::ferror(stdout) ? 0 : 1;
}
