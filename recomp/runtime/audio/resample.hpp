// The hardware's resampler (measured on a retail console, xemu pull request
// 3105): 8-point Lagrange interpolation over the frames at -3 ... +4 around the
// cursor, the weights rounded to 1/65536; the cursor 16.16 fixed point.
//
// lagrange8 is the definition. lagrange8_fast gives the same eight floats
// for every t the cursor can have (the multiples of 1/65536 in [0, 1): the
// audio tests compare all of them) without its divisions and its chains of
// dependent products. Both, and interpolate8, use only IEEE operations that
// every processor rounds alike, on vectors of two doubles or four floats
// where the processor has them (SSE2, ARM64's Neon), one at a time
// elsewhere. No multiply-add contraction: see voice.cpp.
#pragma once

#include <cstdint>

#if defined(_M_X64) || defined(__x86_64__)
#define QILIN_RESAMPLE_SSE2 1
#include <emmintrin.h>
#elif defined(_M_ARM64) || defined(__aarch64__)
#define QILIN_RESAMPLE_NEON 1
#include <arm_neon.h>
#endif

#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace qilin::audio {

// std::round (halves away from zero) for |x| below 2^62 without its library
// call: x less its whole part is exact.
inline double round_small(double x) {
    const int64_t whole = int64_t(x);
    const double part = x - double(whole);
    return double(whole + (part >= 0.5 ? 1 : 0) - (part <= -0.5 ? 1 : 0));
}

inline void lagrange8(double t, float w[8]) {
    static constexpr double kDenominator[8] = {-5040, 720, -240, 144, -144, 240, -720, 5040};  // Π (j − k), k ≠ j, nodes −3 … 4
    double prefix[9], suffix[9];
    prefix[0] = 1, suffix[8] = 1;
    for (int j = 0; j < 8; ++j) prefix[j + 1] = prefix[j] * (t - double(j - 3));
    for (int j = 7; j >= 0; --j) suffix[j] = suffix[j + 1] * (t - double(j - 3));
    for (int j = 0; j < 8; ++j) w[j] = float(round_small(prefix[j] * suffix[j + 1] / kDenominator[j] * 65536.0) / 65536.0);
}

// The eight nodes pair up around ½: with q = t(t − 1), the factors of nodes
// −1 and 2 multiply to q − 2, −2 and 3 to q − 6, −3 and 4 to q − 12. So each
// pair of weights is a product of these times one factor of its own.
inline void lagrange8_fast(double t, float w[8]) {
    const double q = t * (t - 1.0), p = q - 2.0, v = q - 6.0, u = q - 12.0;
    const double pq = p * q, uv = u * v;
    const double outer = v * pq * (65536.0 / 5040), third = u * pq * (65536.0 / 720), second = uv * q * (65536.0 / 240),
                 inner = uv * p * (65536.0 / 144);
#if defined(QILIN_RESAMPLE_SSE2)
    // Weights j and 7 − j: (t − far node) and (t − near node), with their signs.
    const __m128d tt = _mm_set1_pd(t);
    const auto pair = [&](double low_node, double high_node, double sign_low, double scale) {
        const __m128d factor = _mm_sub_pd(tt, _mm_set_pd(high_node, low_node));
        return _mm_cvtpd_epi32(_mm_mul_pd(factor, _mm_mul_pd(_mm_set_pd(-sign_low, sign_low), _mm_set1_pd(scale))));
    };
    // In the order of the frames: 0 and 1, 2 and 3, then 4 and 5, 6 and 7.
    const __m128i a = pair(4, -3, -1, outer);   // w0, w7
    const __m128i b = pair(3, -2, 1, third);    // w1, w6
    const __m128i c = pair(2, -1, -1, second);  // w2, w5
    const __m128i d = pair(1, 0, 1, inner);     // w3, w4
    const __m128i ab = _mm_unpacklo_epi32(a, b), cd = _mm_unpacklo_epi32(c, d);  // w0 w1 w7 w6, w2 w3 w5 w4
    const __m128 scale = _mm_set1_ps(1.0f / 65536.0f);
    _mm_storeu_ps(w, _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi64(ab, cd)), scale));
    _mm_storeu_ps(w + 4, _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(_mm_unpackhi_epi64(ab, cd), _MM_SHUFFLE(0, 1, 2, 3))), scale));
#else
    const double scaled[8] = {-outer * (t - 4.0), third * (t - 3.0),  -second * (t - 2.0), inner * (t - 1.0),
                              -inner * t,         second * (t + 1.0), -third * (t + 2.0),  outer * (t + 3.0)};
#if defined(QILIN_RESAMPLE_NEON)
    const float32x4_t scale = vdupq_n_f32(1.0f / 65536.0f);
    for (int j = 0; j < 8; j += 4) {
        const int32x2_t lo = vmovn_s64(vcvtnq_s64_f64(vld1q_f64(scaled + j))), hi = vmovn_s64(vcvtnq_s64_f64(vld1q_f64(scaled + j + 2)));
        vst1q_f32(w + j, vmulq_f32(vcvtq_f32_s32(vcombine_s32(lo, hi)), scale));
    }
#else
    for (int j = 0; j < 8; ++j) w[j] = float(round_small(scaled[j])) * (1.0f / 65536.0f);
#endif
#endif
}

// The eight frames at x (left and right by turns) under the weights: each
// side summed from +0 in the frames' order, as one sample after another
// would be, both sides at once.
inline void interpolate8(const float* x, const float w[8], float s[2]) {
#if defined(QILIN_RESAMPLE_SSE2)
    __m128 sum = _mm_setzero_ps();
    for (int j = 0; j < 8; ++j)
        sum = _mm_add_ps(sum, _mm_mul_ps(_mm_set1_ps(w[j]), _mm_loadl_pi(_mm_setzero_ps(), reinterpret_cast<const __m64*>(x + 2 * j))));
    _mm_storel_pi(reinterpret_cast<__m64*>(s), sum);  // (not store_sd: floats written as a double, GCC took them for unset)
#elif defined(QILIN_RESAMPLE_NEON)
    float32x2_t sum = vdup_n_f32(0.0f);
    for (int j = 0; j < 8; ++j) sum = vadd_f32(sum, vmul_n_f32(vld1_f32(x + 2 * j), w[j]));
    vst1_f32(s, sum);
#else
    s[0] = s[1] = 0;
    for (int j = 0; j < 8; ++j) s[0] += w[j] * x[2 * j], s[1] += w[j] * x[2 * j + 1];
#endif
}

}  // namespace qilin::audio
