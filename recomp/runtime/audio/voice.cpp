// Voices: decoding PCM and Xbox ADPCM, resampling, gain and mix bins.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "audio.hpp"
#include "audio_math.hpp"
#include "path.hpp"
#include "resample.hpp"

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#define QILIN_AUDIO_SSE2 1
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define QILIN_AUDIO_NEON 1
#endif

// The mix is the same sample for sample on every platform: no maths
// library function reaches a sample (audio_math.hpp), and no multiply-add
// contraction (Clang contracts within a statement by default, and on AArch64
// would fuse the resampler's and the filters' sums; MSVC doesn't contract
// under /fp:precise; GCC takes -ffp-contract=off only on its command line).
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace qilin::audio {

uint32_t Format::block_bytes() const {
    if (channels != 1 && channels != 2) return 0;
    if (codec == Codec::XboxAdpcm) return 36 * channels;
    return bits == 8 || bits == 16 ? channels * bits / 8 : 0;
}

uint64_t Format::bytes_to_frames(uint64_t bytes) const {
    const uint32_t block = block_bytes();
    if (!block) return 0;
    const uint64_t blocks = bytes / block;
    const uint32_t frames = frames_per_block();
    return blocks > UINT64_MAX / frames ? UINT64_MAX : blocks * frames;
}

uint64_t Format::frames_to_bytes(uint64_t frames) const {
    const uint32_t block = block_bytes();
    if (!block) return 0;
    const uint64_t blocks = frames / frames_per_block();
    return blocks > UINT64_MAX / block ? UINT64_MAX : blocks * block;
}

int32_t pitch_for_rate(uint32_t rate) {
    return rate == 0 ? 0 : int32_t(std::lround(math::ylog2(4096.0, double(rate) / kOutputRate)));
}

namespace {

constexpr int16_t kStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,
    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,
    157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,
    724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
    3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int8_t kIndexAdjust[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

}  // namespace

float gain(int32_t millibels) {
    if (millibels <= kVolumeMin) return 0.0f;
    return float(math::pow10_millibels(std::min(millibels, 0)));
}

uint32_t attenuation_gain(uint32_t att) {
    // floor(4095 · 10^(−k/20)), k = 0 … 48 (mpmath; none is within 0.009 of an integer).
    static constexpr uint32_t table[49] = {4095, 3649, 3252, 2899, 2583, 2302, 2052, 1829, 1630, 1452, 1294, 1154, 1028,
                                           916,  817,  728,  649,  578,  515,  459,  409,  364,  325,  289,  258,
                                           230,  205,  182,  163,  145,  129,  115,  102,  91,   81,   72,   64,
                                           57,   51,   45,   40,   36,   32,   28,   25,   23,   20,   18,   16};
    if (att == 0) return 16384;
    if (att >= 0xFC0) return 0;
    const uint32_t k = att / 64, frac = att % 64;
    if (k >= 48) return table[48] * 4 * (0xFC0 - att) / (0xFC0 - 48 * 64);  // to 0 at 63 dB
    const uint32_t a = k == 0 ? 16384 : table[k] * 4, b = table[k + 1] * 4;
    return (a * (64 - frac) + b * frac) / 64;
}

uint32_t attenuation_for(int64_t millibels) {
    if (millibels >= 0) return 0;
    if (millibels <= -6400) return 0xFFF;
    return uint32_t(std::min<int64_t>((-millibels) * 64 / 100, 0xFFF));
}

float hrtf_tap(uint8_t t) {
    const uint32_t e = t >> 4 & 7, m = t & 15;
    const float v = e ? float(16 + m) * float(1u << e) / 2.0f / 2048.0f : float(m) / 2048.0f;
    return t & 0x80 ? -v : v;
}

namespace {
// std::floor for |x| below 2^62, by the processor's truncation: baseline
// x86-64 has no rounding instruction, and std::floor is a library call there,
// three for every filtered sample.
inline double floor_small(double x) {
    const double t = double(int64_t(x));
    return t > x ? t - 1.0 : t;
}
// 1/16 of a 24-bit sample (full scale 1.0 = 2^23 units), halves up.
inline double round_step(double x) { return floor_small(x * 134217728.0 + 0.5) / 134217728.0; }

// The voice filters over a block. Their steps are Svf::step's and round_step's
// with everything counted in those 1/16ths: a power of two's scale changes no
// rounding, so the bits are the same, and the scaling and its undoing, six
// products a step in the chain from one frame to the next, are gone.
constexpr double kSteps = 134217728.0, kLimitSteps = 16.0 * kSteps;
// Whole numbers, halves up, for |x| below 2^51: floor(x + 0.5) by the sum's own rounding.
inline double whole_up(double x) {
    constexpr double kWholeSteps = 0x1.8p52;
    const double half_up = x + 0.5, near = (half_up + kWholeSteps) - kWholeSteps;
    return near > half_up ? near - 1.0 : near;
}
inline double held(double x) { return std::min(std::max(x, -kLimitSteps), kLimitSteps); }
struct SvfSteps {
    double low, band, f, damping;
    SvfSteps(const Svf& s, double f_, double damping_) : low(s.low * kSteps), band(s.band * kSteps), f(f_), damping(damping_) {}
    void step(double x) {  // x in steps
        low = held(whole_up(low + f * band));
        const double high = held(whole_up(x - low - damping * band));
        band = held(whole_up(f * high + band));
    }
    void keep(Svf& s) const { s.low = low / kSteps, s.band = band / kSteps; }
};
// The low-pass, and the parametric EQ (gain: its G times q).
void low_pass(Svf& state, float* row, uint32_t frames, double f, double damping) {
    SvfSteps s(state, f, damping);
    for (uint32_t i = 0; i < frames; ++i) s.step(double(row[i]) * kSteps), row[i] = float(s.low / kSteps);
    s.keep(state);
}
void equalise(Svf& state, float* row, uint32_t frames, double f, double q, double gain) {
    SvfSteps s(state, f, q);
    for (uint32_t i = 0; i < frames; ++i) {
        const double x = double(row[i]) * kSteps;
        s.step(x);
        row[i] = float(whole_up(x + gain * s.band) / kSteps);
    }
    s.keep(state);
}
// Two low-passes side by side (a stereo voice's): two chains the processor runs at once.
void low_pass_two(Svf& left, Svf& right, float* l, float* r, uint32_t frames, double fl, double dl, double fr, double dr) {
    SvfSteps a(left, fl, dl), b(right, fr, dr);
    for (uint32_t i = 0; i < frames; ++i) {
        a.step(double(l[i]) * kSteps), b.step(double(r[i]) * kSteps);
        l[i] = float(a.low / kSteps), r[i] = float(b.low / kSteps);
    }
    a.keep(left), b.keep(right);
}
}  // namespace

double Svf::frequency(uint32_t fc) {
    const double octaves = std::round(double(int16_t(uint16_t(fc))) / 4.0) / 1024.0;
    return std::min(65535.0, std::round(math::exp2(octaves) * 65536.0)) / 65536.0;
}

// The filter is unstable at the top of its range with heavy damping (f
// near 1, damping near 2: it grows without bound in about 30 ms). The
// hardware's registers are fixed point and can't grow without bound; here
// the state is held to ±16 (well past full scale, which the measurements
// say the filter's output can pass), so such a voice is loud, not infinite,
// and can't turn the whole mix into infinities.
double Svf::step(double x, double f, double damping) {
    constexpr double kLimit = 16.0;
    low = std::clamp(round_step(low + f * band), -kLimit, kLimit);
    const double high = std::clamp(round_step(x - low - damping * band), -kLimit, kLimit);
    band = std::clamp(round_step(f * high + band), -kLimit, kLimit);
    return high;
}

// IMA ADPCM with the Xbox's layout: per channel, a 4-byte header (the
// predictor as a signed 16-bit sample, the step index, a reserved byte),
// then the nibbles in 4-byte groups (8 samples each) interleaved across
// channels, low nibble first. The block's 64 samples (DirectSound's count)
// are the header's, then those of the first 63 nibbles; the 64th nibble is
// padding. Road Rage's sounds say so (docs/audio.md): every block's last
// nibble is 0, and the header's sample continues the block before it from
// the 63rd. Playing the 64 nibbles instead lost the header's sample and
// put a stray one at each block's end, a rasp under every sound.
void decode_xbox_adpcm_block(const uint8_t* block, uint32_t channels, int16_t out[][64]) {
    for (uint32_t ch = 0; ch < channels; ++ch) {
        const uint8_t* h = block + 4 * ch;
        int32_t predictor = int16_t(uint16_t(h[0] | (h[1] << 8)));
        int32_t index = std::clamp<int32_t>(h[2], 0, 88);
        out[ch][0] = int16_t(predictor);
        const uint8_t* data = block + 4 * channels;
        for (uint32_t group = 0; group < 8; ++group) {
            const uint8_t* g = data + (group * channels + ch) * 4;
            for (uint32_t n = 0; n < 8; ++n) {
                const uint32_t nibble = (g[n / 2] >> ((n & 1) * 4)) & 0xF;
                const int32_t step = kStep[index];
                int32_t diff = step >> 3;
                if (nibble & 1) diff += step >> 2;
                if (nibble & 2) diff += step >> 1;
                if (nibble & 4) diff += step;
                predictor = std::clamp(nibble & 8 ? predictor - diff : predictor + diff, -32768, 32767);
                index = std::clamp<int32_t>(index + kIndexAdjust[nibble & 7], 0, 88);
                if (const uint32_t sample = group * 8 + n + 1; sample < 64) out[ch][sample] = int16_t(predictor);
            }
        }
    }
}

void Voice::set_data(uint32_t guest_addr, uint32_t bytes) {
    data_ = guest_addr;
    bytes_ = bytes;
    cached_block_ = UINT64_MAX;
    play_start_ = 0;
    play_len_.reset();
    loop_start_ = 0;
    loop_len_.reset();
    pos_ = 0;
    wrapped_ = false;
}

void Voice::set_format(const Format& f) {
    format_ = f;
    if (stream_ && packets_.empty()) {
        reset_stream_cache();
        pos_ = double(queued_end_);
    } else {
        cached_block_ = UINT64_MAX;
    }
    pitch = pitch_for_rate(f.rate);
}

uint64_t Voice::region_end() const {
    const uint64_t total = format_.bytes_to_frames(bytes_);
    return std::min(total, play_len_ ? play_start_ + *play_len_ : total);
}

void Voice::set_play_region(uint32_t start, uint32_t length) {
    play_start_ = format_.bytes_to_frames(start);
    play_len_ = length ? std::make_optional(format_.bytes_to_frames(length)) : std::nullopt;
}

void Voice::set_loop_region(uint32_t start, uint32_t length) {
    loop_start_ = format_.bytes_to_frames(start);
    loop_len_ = length ? std::make_optional(format_.bytes_to_frames(length)) : std::nullopt;
}

void Voice::set_position(uint32_t bytes) {
    pos_ = double(format_.bytes_to_frames(bytes));
    wrapped_ = false;
}

uint32_t Voice::position_bytes() const { return uint32_t(format_.frames_to_bytes(uint64_t(pos_))); }

void Voice::play(bool looping) {
    looping_ = looping;
    const bool was = playing_;
    if (!playing_ && (pos_ < double(play_start_) || pos_ >= double(region_end()))) pos_ = double(play_start_), wrapped_ = false;
    playing_ = bytes_ != 0 || submix_;
    if (playing_ && !was) begin();
}

// A voice starting: its envelope, its fade-in, and nothing of what it played
// before left in its filters. (The head-related filter's last 93 samples and
// the others' states were kept from the sound before, whose end was then
// heard again as the next one began.)
void Voice::begin() {
    start_envelope();
    fresh_ = true;
    clear_filters();
    hrtf_live_ = false;
}

void Voice::clear_filters() {
    for (Svf* v : {&dls2_[0], &dls2_[1], &peq_[0], &peq_[1]}) *v = Svf{};
    i3dl2_[0] = i3dl2_[1] = 0;
}

void Voice::stop() { playing_ = false; }

// ---------------------------------------------------------------- envelope and filter
void Voice::set_envelope(const Envelope& e) {
    const bool was_off = eg_.mode == 0;
    eg_ = e;
    if (e.mode == 0) stage_ = Stage::Off, level_ = 1.0f;
    else if (was_off && playing_ && stage_ == Stage::Off) start_envelope();
}

void Voice::start_envelope() {
    stage_frames_ = 0;
    switch (eg_.mode) {
        case 1: stage_ = Stage::Delay, level_ = 0.0f; break;
        case 2: stage_ = Stage::Attack, level_ = 0.0f; break;
        case 3: stage_ = Stage::Hold, level_ = 1.0f; break;
        default: stage_ = Stage::Off, level_ = 1.0f; break;
    }
}

void Voice::release() {
    if (stage_ == Stage::Off || !playing_) {
        stop();
        return;
    }
    if (stage_ == Stage::Release) return;
    stage_ = Stage::Release, stage_frames_ = 0, release_from_ = level_;
}

float Voice::envelope_step() {
    // Each stage runs its length in frames, then hands the frame on to the
    // next (a zero-length stage takes none).
    for (;;) {
        const uint64_t n = stage_frames_;
        auto next = [&](Stage s) { stage_ = s, stage_frames_ = 0; };
        switch (stage_) {
            case Stage::Off: return 1.0f;
            case Stage::Delay:
                if (n >= eg_.delay * kEnvelopeUnit) { next(Stage::Attack); continue; }
                level_ = 0.0f;
                break;
            case Stage::Attack: {
                const uint64_t t = eg_.attack * kEnvelopeUnit;
                if (n >= t) { level_ = 1.0f, next(Stage::Hold); continue; }
                level_ = float(n + 1) / float(t);
                break;
            }
            case Stage::Hold:
                if (n >= eg_.hold * kEnvelopeUnit) { next(Stage::Decay); continue; }
                level_ = 1.0f;
                break;
            case Stage::Decay: {
                // To about -64 dB over the decay time (the APU's curve), or the sustain level.
                const float sustain = float(eg_.sustain & 0xFF) / 255.0f;
                const uint64_t t = eg_.decay * kEnvelopeUnit;
                if (n >= t) { next(Stage::Sustain); continue; }
                level_ = std::max(sustain, math::exp(-7.34f * float(n + 1) / float(t)));
                if (level_ <= sustain) { next(Stage::Sustain); continue; }
                break;
            }
            case Stage::Sustain: level_ = float(eg_.sustain & 0xFF) / 255.0f; return level_;
            case Stage::Release: {
                const uint64_t t = eg_.release * kEnvelopeUnit;
                if (n + 1 >= t) {
                    level_ = 0.0f;
                    stage_ = Stage::Off;
                    playing_ = false;  // the release over, the voice stops
                    return 0.0f;
                }
                level_ = release_from_ * (1.0f - float(n + 1) / float(t));
                break;
            }
        }
        ++stage_frames_;
        return level_;
    }
}

void Voice::set_filter(const Filter& f) {
    if (f.mode != filter_.mode) clear_filters();
    filter_ = f;
}

// One frame as left/right floats (mono: the same in both).
void Voice::decode_frame(const uint8_t* mem, size_t mem_size, uint64_t frame, float* lr) {
    uint64_t base = data_, local = frame;  // where the frame's data starts, and its index there
    if (stream_) {
        const Packet* p = nullptr;
        for (const Packet& q : packets_)
            if (frame >= q.first && frame < q.first + q.frames) p = &q;
        if (!p) {
            lr[0] = lr[1] = 0;
            return;
        }
        base = p->addr, local = frame - p->first;
    }
    decode_at(mem, mem_size, base, local, frame, lr);
}

inline void Voice::decode_at(const uint8_t* mem, size_t mem_size, uint64_t base, uint64_t local, uint64_t frame, float* lr) {
    const uint32_t ch = format_.channels;
    if (format_.codec == Format::Codec::XboxAdpcm) {
        // A stream can switch to ADPCM after any number of PCM frames.
        // Index the sample within its packet and key the cache by the block's first stream frame.
        const uint32_t sample = uint32_t(local % 64);
        const uint64_t block = frame - sample;
        const uint32_t bytes = format_.block_bytes();
        const uint64_t at = base + (local / 64) * bytes;
        if (block != cached_block_) {
            if (at + bytes > mem_size) {
                lr[0] = lr[1] = 0;
                return;
            }
            const uint8_t* source = mem + at;
            if (!stream_) {
                cached_block_addr_ = at;
                cached_block_bytes_ = bytes;
                std::memcpy(cached_block_source_.data(), source, bytes);
                source = cached_block_source_.data();
            }
            int16_t out[2][64];
            decode_xbox_adpcm_block(source, ch, out);
            for (uint32_t c = 0; c < ch; ++c) std::copy(out[c], out[c] + 64, block_[c].begin());
            cached_block_ = block;
        }
        lr[0] = float(block_[0][sample]) / 32768.0f;
        lr[1] = float(block_[ch - 1][sample]) / 32768.0f;
        return;
    }
    const uint64_t at = base + local * format_.block_bytes();
    if (at + format_.block_bytes() > mem_size) {
        lr[0] = lr[1] = 0;
        return;
    }
    for (uint32_t c = 0; c < 2; ++c) {
        const uint32_t k = std::min(c, ch - 1);
        if (format_.bits == 8) lr[c] = (float(mem[at + k]) - 128.0f) / 128.0f;
        else lr[c] = float(int16_t(uint16_t(mem[at + 2 * k] | (mem[at + 2 * k + 1] << 8)))) / 32768.0f;
    }
}

// decode_frame for `count` frames from `frame` on, of a buffer voice.
void Voice::decode_run(const uint8_t* mem, size_t mem_size, uint64_t frame, uint32_t count, float* lr) {
    const uint32_t ch = format_.channels, block = format_.block_bytes();
    const uint64_t at = data_ + frame * block;
    if (format_.codec == Format::Codec::Pcm && format_.bits == 16 && at + uint64_t(count) * block <= mem_size) {
        const uint8_t* p = mem + at;
        const uint32_t right = 2 * (ch - 1);
        const auto sample = [](const uint8_t* b) { return float(int16_t(uint16_t(b[0] | (b[1] << 8)))) * (1.0f / 32768.0f); };
        for (uint32_t i = 0; i < count; ++i, p += block) lr[2 * i] = sample(p), lr[2 * i + 1] = sample(p + right);
        return;
    }
    for (uint32_t i = 0; i < count;) {
        decode_frame(mem, mem_size, frame + i, lr + 2 * i);
        const uint64_t f = frame + i++;
        if (format_.codec != Format::Codec::XboxAdpcm || cached_block_ != f - f % 64) continue;
        // The rest of its ADPCM block, decoded now.
        for (uint32_t k = uint32_t(f % 64) + 1; k < 64 && i < count; ++k, ++i)
            lr[2 * i] = float(block_[0][k]) * (1.0f / 32768.0f), lr[2 * i + 1] = float(block_[ch - 1][k]) * (1.0f / 32768.0f);
    }
}

namespace {

bool left_side(uint32_t bin) { return bin == kFrontLeft || bin == kBackLeft || bin == kXtlkFrontLeft || bin == kXtlkBackLeft; }
bool right_side(uint32_t bin) { return bin == kFrontRight || bin == kBackRight || bin == kXtlkFrontRight || bin == kXtlkBackRight; }

// out[i] = taps[0] x[i] + taps[1] x[i-1] + ... for a block, x with count - 1
// samples before it. Sixteen outputs at a time, their sums held in registers
// over all the taps; each output still adds its products in the taps' order,
// so its bits are those of the sum taken one by one.
void convolve(const float* x, const float* taps, uint32_t count, float* out, uint32_t frames) {
    uint32_t i = 0;
#if defined(QILIN_AUDIO_SSE2)
    for (; i + 16 <= frames; i += 16) {
        __m128 a = _mm_setzero_ps(), b = a, c = a, d = a;
        for (uint32_t k = 0; k < count; ++k) {
            const __m128 t = _mm_set1_ps(taps[k]);
            const float* from = x + i - k;
            a = _mm_add_ps(a, _mm_mul_ps(t, _mm_loadu_ps(from)));
            b = _mm_add_ps(b, _mm_mul_ps(t, _mm_loadu_ps(from + 4)));
            c = _mm_add_ps(c, _mm_mul_ps(t, _mm_loadu_ps(from + 8)));
            d = _mm_add_ps(d, _mm_mul_ps(t, _mm_loadu_ps(from + 12)));
        }
        _mm_storeu_ps(out + i, a), _mm_storeu_ps(out + i + 4, b), _mm_storeu_ps(out + i + 8, c), _mm_storeu_ps(out + i + 12, d);
    }
#elif defined(QILIN_AUDIO_NEON)
    for (; i + 16 <= frames; i += 16) {
        float32x4_t a = vdupq_n_f32(0.0f), b = a, c = a, d = a;
        for (uint32_t k = 0; k < count; ++k) {  // (a product and a sum, each rounded: not vfmaq)
            const float32x4_t t = vdupq_n_f32(taps[k]);
            const float* from = x + i - k;
            a = vaddq_f32(a, vmulq_f32(t, vld1q_f32(from)));
            b = vaddq_f32(b, vmulq_f32(t, vld1q_f32(from + 4)));
            c = vaddq_f32(c, vmulq_f32(t, vld1q_f32(from + 8)));
            d = vaddq_f32(d, vmulq_f32(t, vld1q_f32(from + 12)));
        }
        vst1q_f32(out + i, a), vst1q_f32(out + i + 4, b), vst1q_f32(out + i + 8, c), vst1q_f32(out + i + 12, d);
    }
#endif
    for (; i < frames; ++i) {
        float sum = 0.0f;
        for (uint32_t k = 0; k < count; ++k) sum += taps[k] * (x + i)[-std::ptrdiff_t(k)];
        out[i] = sum;
    }
}

}  // namespace

bool Voice::process(const uint8_t* mem, size_t mem_size, uint32_t frames) {
    if (!playing_ || (bytes_ == 0 && !submix_ && !stream_)) return false;
    // A paused stream stands still, its envelope too: only its data stood
    // still, and the envelope ran on in silence, so a stream paused to start
    // in step with others (Pause(2), until SynchPlayback) came in at full
    // level, its delay and attack gone. A release still runs out while
    // paused, as it did: a stop (FlushEx with the envelope) waits for it.
    if (stream_ && paused_ && stage_ != Stage::Release) return false;
    if (!format_.block_bytes()) {
        playing_ = false;
        return false;
    }
    if (!frames) return true;  // zero-frame gain priming has no samples
    if (!stream_ && cached_block_ != UINT64_MAX &&
        (cached_block_addr_ + cached_block_bytes_ > mem_size ||
         std::memcmp(cached_block_source_.data(), mem + cached_block_addr_, cached_block_bytes_) != 0)) {
        cached_block_ = UINT64_MAX;
    }
    const uint32_t ch = format_.channels;
    // The source, resampled (a 3D voice's Doppler offset on its pitch).
    inter_.assign(size_t(frames) * ch, 0.0f);  // (kept from block to block: no allocation for each)
    const std::vector<float>& inter = inter_;
    uint32_t render_frames = frames;
    if (stage_ == Stage::Release) {
        const uint64_t end = eg_.release * kEnvelopeUnit;
        render_frames = static_cast<uint32_t>(std::min<uint64_t>(frames, end - std::min(end, stage_frames_)));
    }
    if (render_frames) render(mem, mem_size, inter_.data(), render_frames);
    scratch_.assign(size_t(frames) * ch, 0.0f);
    // The envelope.
    uint32_t from = 0;
    if (stage_ == Stage::Off && !(eg_.mode && !playing_)) {  // the samples as they are
        for (uint32_t c = 0; c < ch; ++c)
            for (uint32_t i = 0; i < frames; ++i) scratch_[size_t(c) * frames + i] = inter[size_t(i) * ch + c];
        from = frames;
    }
    for (uint32_t i = from; i < frames; ++i) {
        const float g = stage_ == Stage::Off ? 1.0f : envelope_step();
        for (uint32_t c = 0; c < ch; ++c) scratch_[size_t(c) * frames + i] = inter[size_t(i) * ch + c] * g;
        if (!playing_ && stage_ == Stage::Off && eg_.mode) break;  // released to silence
    }
    // The voice filter, as the hardware runs it by mode (measured on a
    // retail console, xemu pull request 3105; Filter says where the words
    // come from). Mono: 1 the DLS2 low-pass from FCA, 2 the parametric EQ
    // from FCB, 3 both. Stereo: channel 0 from FCA, 1 from FCB (3 as 1; not
    // measured). A 3D voice with a head-related filter: 1 the DLS2 or 2 the
    // EQ from FCA, and in every mode the I3DL2 pair from FCB (DirectSound
    // makes its mode 0 a 3), a direct path for routes 0-4 and 6 and a room
    // path for 5 and 7. The state-variable filter's steps run low, high,
    // band each sample, at 48 kHz (Chamberlin's): the order of xemu's
    // filter, which the measurements corrected (they removed its input
    // scale, sqrt(q/2 + 0.01), and its cubic waveshaper, which are those of
    // the Chamberlin filter it came from) and were matched against.
    const bool hrtf3d = three_d.active && three_d.hrtf && ch == 1;
    const uint32_t mode = hrtf3d && (filter_.mode & 3) == 0 ? 3 : filter_.mode & 3;
    auto frequency = [&](uint32_t slot, uint32_t word) {
        FilterFrequency& cached = filter_frequencies_[slot];
        const uint32_t fc = word & 0xFFFF;
        if (cached.fc != fc) {
            cached.value = Svf::frequency(fc);
            cached.fc = fc;
        }
        return cached.value;
    };
    auto dls2 = [&](uint32_t c, uint32_t word) {
        const double f = frequency(c, word), damping = double(word >> 16) / 32768.0;
        low_pass(dls2_[c], &scratch_[size_t(c) * frames], frames, f, damping);
    };
    auto peq = [&](uint32_t c, uint32_t word) {
        const double f = frequency(2 + c, word), g = double(int16_t(uint16_t(word >> 16))) / 8192.0;
        const double q = std::ldexp(1.0, -int(filter_.q & 7));
        equalise(peq_[c], &scratch_[size_t(c) * frames], frames, f, q, g * q);
    };
    room_.clear();
    if (hrtf3d) {
        if (mode == 1) dls2(0, filter_.fca());
        if (mode == 2) peq(0, filter_.fca());
        const uint32_t fcb = three_d.fcb_set ? three_d.fcb : filter_.fcb();
        const double direct = double(fcb & 0xFFFF) / 65536.0, room = double(fcb >> 16) / 65536.0;
        room_.resize(frames);
        float* row = &scratch_[0];
        double direct_now = i3dl2_[0] * kSteps, room_now = i3dl2_[1] * kSteps;
        for (uint32_t i = 0; i < frames; ++i) {
            const double x = double(row[i]) * kSteps;
            room_now = whole_up((1.0 - room) * x + room * room_now);
            direct_now = whole_up((1.0 - direct) * x + direct * direct_now);
            room_[i] = float(room_now / kSteps);
            row[i] = float(direct_now / kSteps);
        }
        i3dl2_[0] = direct_now / kSteps, i3dl2_[1] = room_now / kSteps;
    } else if (ch == 1) {
        if (mode & 1) dls2(0, filter_.fca());
        if (mode & 2) peq(0, filter_.fcb());
    } else if (mode && mode != 2 && ch == 2) {
        const auto damping = [](uint32_t word) { return double(word >> 16) / 32768.0; };
        const uint32_t a = filter_.fca(), b = filter_.fcb();
        low_pass_two(dls2_[0], dls2_[1], &scratch_[0], &scratch_[frames], frames, frequency(0, a), damping(a), frequency(1, b), damping(b));
    } else if (mode) {
        for (uint32_t c = 0; c < ch; ++c) {
            const uint32_t word = c ? filter_.fcb() : filter_.fca();
            if (mode == 2) peq(c, word);
            else dls2(c, word);
        }
    }
    // A 3D voice's head-related filter: 31 taps a ear, the hardware's
    // minifloats applied as written (hrtf_tap), the far ear delayed by the
    // interaural delay.
    if (three_d.active && three_d.hrtf && ch == 1) {
        const int32_t signed_itd = std::clamp(three_d.itd, -63, 63);
        const uint32_t itd = uint32_t(std::abs(signed_itd));
        const size_t hist = kHrtfReach - 1;
        if (!hrtf_live_) hrtf_history_.assign(hist, 0.0f);
        std::vector<float>& ext = hrtf_ext_;
        ext.resize(hist + frames);
        std::copy(hrtf_history_.begin(), hrtf_history_.end(), ext.begin());
        std::copy(scratch_.begin(), scratch_.begin() + frames, ext.begin() + hist);
        float taps[2][31];
        for (int e = 0; e < 2; ++e)
            for (int k = 0; k < 31; ++k) taps[e][k] = hrtf_tap(three_d.taps[e][k]);
        // The delay's sign names the ear, as DirectSound's lookup makes it
        // (the left table's delay past the azimuth split, else the right's
        // negated): positive delays the left ear. (Checked against the
        // filters over five minutes of play: in 7.96 million blocks with a
        // delay, the delayed ear's filter was the quieter one every time.)
        const int far_ear = three_d.itd > 0 ? 0 : 1;
        // The filter changed (the sound or the listener turned): it moves from
        // the last one over a frame, as the gains do. Switched at once, the
        // delay's and the taps' step was a click at each change, about 30 a
        // second for a sound moving round the listener.
        if (hrtf_live_ && (signed_itd != hrtf_itd_ || std::memcmp(hrtf_taps_, three_d.taps, sizeof hrtf_taps_) != 0)) {
            // What sounds now, as one filter an ear (its delay in it), a
            // fade not yet over taken as far as it got.
            const float w = float(hrtf_faded_) / float(kGainRampFrames);
            for (int e = 0; e < 2; ++e) {
                float now[kHrtfReach] = {};
                const int delay = e == (hrtf_itd_ > 0 ? 0 : 1) ? std::abs(hrtf_itd_) : 0;
                for (int k = 0; k < 31; ++k) now[delay + k] = hrtf_tap(hrtf_taps_[e][k]);
                for (uint32_t k = 0; k < kHrtfReach; ++k)
                    hrtf_from_[e][k] = hrtf_faded_ < kGainRampFrames ? hrtf_from_[e][k] + (now[k] - hrtf_from_[e][k]) * w : now[k];
            }
            hrtf_faded_ = 0;
        } else if (!hrtf_live_) {
            hrtf_faded_ = kGainRampFrames;
        }
        std::memcpy(hrtf_taps_, three_d.taps, sizeof hrtf_taps_);
        hrtf_itd_ = signed_itd;
        hrtf_live_ = true;
        const uint32_t fade = std::min(frames, kGainRampFrames - hrtf_faded_);
        hrtf_out_.resize(size_t(frames) * 2);  // (all written below)
        for (int e = 0; e < 2; ++e) {
            const uint32_t delay = e == far_ear ? itd : 0;
            float* o = &hrtf_out_[size_t(e) * frames];
            convolve(&ext[hist - delay], taps[e], 31, o, frames);
            float was[kGainRampFrames];
            convolve(&ext[hist], hrtf_from_[e], kHrtfReach, was, fade);
            for (uint32_t i = 0; i < fade; ++i) o[i] = was[i] + (o[i] - was[i]) * (float(hrtf_faded_ + i) / float(kGainRampFrames));
        }
        hrtf_faded_ += fade;
        std::copy(ext.end() - long(hist), ext.end(), hrtf_history_.begin());
    } else {
        hrtf_live_ = false;
    }
    return true;
}

void Voice::mix(const uint8_t* mem, size_t mem_size, Bins& out, uint32_t frames, Voice* submix) {
    if (!process(mem, mem_size, frames)) return;
    if (submix) feed(submix, frames);
    // Each route: the bin it feeds at the voice's volume less its headroom
    // (DirectSound keeps the two as one figure, 0x1C5E00) plus the route's
    // (and a 3D voice's offset for its bin), through the APU's attenuation
    // curve. A gain moves from the last block's in 32 steps over the first
    // frame (32 samples), as the hardware ramps it, and a voice just
    // started fades in from silence. A 3D voice with a head-related filter
    // sends its left ear on routes 0-1, its right on 2-3, the rest of its
    // signal on 4-7 (DirectSound orders its bins so: the crosstalk
    // canceller's left inputs, then its right); the room path (I3DL2) on 5 and 7.
    const uint32_t ch = format_.channels;
    static const std::vector<MixBinVolume> kFront = {{kFrontLeft, 0}, {kFrontRight, 0}};
    const std::vector<MixBinVolume>& bins = mix_bins.empty() && !mix_bins_explicit ? kFront : mix_bins;
    const bool hrtf = three_d.active && three_d.hrtf && ch == 1 && !hrtf_out_.empty();
    const bool by_route = hrtf && bins.size() >= 4;
    if (route_gain_.size() != bins.size()) route_gain_.assign(bins.size(), RouteGain{});
    for (size_t k = 0; k < bins.size(); ++k) {
        const uint32_t bin = bins[k].bin;
        if (bin >= kMixBinCount) continue;
        const uint32_t c = ch == 1 ? 0 : uint32_t(k % ch);
        const int64_t mb = int64_t(volume) - headroom + bins[k].volume + (three_d.active ? three_d.bin_offset[bin] : 0);
        RouteGain& gain = route_gain_[k];
        const float g = gain.level(mb);
        gain.aim(g, fresh_);
        if (!frames) {
            gain.elapsed = kGainRampFrames;  // a zero-frame mix explicitly settles the gain
            continue;
        }
        if (g == 0.0f && gain.elapsed == kGainRampFrames) continue;
        const float* src = &scratch_[size_t(c) * frames];
        if (by_route) {
            if (k < 2) src = &hrtf_out_[0];
            else if (k < 4) src = &hrtf_out_[frames];
            else if ((k == 5 || k == 7) && !room_.empty()) src = room_.data();
        } else if (hrtf && left_side(bin)) {
            src = &hrtf_out_[0];
        } else if (hrtf && right_side(bin)) {
            src = &hrtf_out_[frames];
        }
        float* dst = out.bin(bin);
        out.used |= 1u << bin;
        const uint32_t ramp = std::min(frames, kGainRampFrames - gain.elapsed);
        for (uint32_t i = 0; i < ramp; ++i) dst[i] += src[i] * gain.at(gain.elapsed + i);
        gain.elapsed += ramp;
        for (uint32_t i = ramp; i < frames; ++i) dst[i] += src[i] * g;
    }
    fresh_ = false;
}

void Voice::make_submix(uint32_t channels) {
    submix_ = true;
    format_ = Format{};
    format_.channels = channels;
    format_.rate = kOutputRate;
    playing_ = true;
}

void Voice::mix_into(const uint8_t* mem, size_t mem_size, Voice& submix, uint32_t frames) {
    if (bytes_ == 0 && !stream_) return;
    if (!process(mem, mem_size, frames)) return;
    feed(&submix, frames);
    fresh_ = false;
}

// The gain ramps as a route's does (mix): to the hardware the submix is
// another of the voice's bins. It was applied at once, so a 3D sound (which
// plays through its source's submix) started, and changed volume, with a step.
void Voice::feed(Voice* target, uint32_t frames) {
    RouteGain& gain = feed_gain_;
    const float g = gain.level(int64_t(volume) - headroom);
    gain.aim(g, fresh_);
    if (!frames) {
        gain.elapsed = kGainRampFrames;  // settled, as in mix
        return;
    }
    const uint32_t ramp = std::min(frames, kGainRampFrames - gain.elapsed);
    Voice& submix = *target;
    const uint32_t dst = submix.format_.channels, ch = format_.channels;
    if (submix.input_.size() < size_t(frames) * dst) submix.input_.resize(size_t(frames) * dst, 0.0f);
    for (uint32_t c = 0; c < ch; ++c) {
        const float* row = &scratch_[size_t(c) * frames];
        for (uint32_t d = 0; d < dst; ++d) {
            if (dst != 1 && ch != 1 && c != d) continue;  // stereo into stereo: channel for channel
            for (uint32_t i = 0; i < ramp; ++i) submix.input_[size_t(i) * dst + d] += row[i] * gain.at(gain.elapsed + i);
            for (uint32_t i = ramp; i < frames; ++i) submix.input_[size_t(i) * dst + d] += row[i] * g;
        }
    }
    gain.elapsed += ramp;
}

namespace {
double cursor_step(int32_t pitch) { return std::round(math::exp2(double(pitch) / 4096.0) * 65536.0) / 65536.0; }
// The source frames about the cursor, left and right in turn, in a vector that
// only grows: what it holds is counted here.
class Window {
public:
    explicit Window(std::vector<float>& room) : room_(room) {}
    void clear() { held_ = 0; }
    float* next() {  // room for one more frame
        if (held_ + 2 > room_.size()) room_.resize(std::max<size_t>(512, 2 * room_.size()));
        held_ += 2;
        return &room_[held_ - 2];
    }
    const float* at(size_t i) const { return &room_[i]; }

private:
    std::vector<float>& room_;
    size_t held_ = 0;
};
}  // namespace

double Voice::resample_step() {
    // The APU has a signed 16-bit pitch field. Bound the effective pitch
    // before converting to a sample step, including any Doppler adjustment.
    const int64_t adjusted = int64_t(pitch) + (three_d.active ? three_d.pitch_offset : 0);
    const int32_t effective_pitch = int32_t(std::clamp<int64_t>(adjusted, INT16_MIN, INT16_MAX));
    if (effective_pitch != resample_pitch_) {
        resample_step_ = cursor_step(effective_pitch);
        resample_pitch_ = effective_pitch;
    }
    return resample_step_;
}

void Voice::render(const uint8_t* mem, size_t mem_size, float* out, uint32_t frames) {
    const uint32_t ch = format_.channels;
    if (submix_) {  // its input, frame for frame
        for (uint32_t i = 0; i < frames && size_t(i) * ch < input_.size(); ++i)
            for (uint32_t c = 0; c < ch; ++c) out[size_t(i) * ch + c] += input_[size_t(i) * ch + c];
        return;
    }
    if (stream_) return render_stream(mem, mem_size, out, frames);
    const double step = resample_step();
    const bool native_rate = step == 1.0 && pos_ == std::floor(pos_);
    const uint64_t end = region_end();
    const uint64_t loop_start = looping_ ? std::max(loop_start_, play_start_) : 0;
    const uint64_t loop_end = looping_ && loop_len_ ? std::min(end, loop_start + *loop_len_) : end;
    const bool wraps = looping_ && loop_end > loop_start;
    const uint64_t limit = wraps ? loop_end : end;
    bool started = false;  // the window below holds the frames around the cursor
    const auto advance_boundary = [&] {
        if (pos_ < double(limit)) return true;
        if (!wraps) {
            playing_ = false;
            pos_ = double(end);
            return false;
        }
        pos_ = double(loop_start) + std::fmod(pos_ - double(loop_start), double(loop_end - loop_start));
        wrapped_ = true;
        started = false;
        return true;
    };
    // The frames around the cursor: past the end a loop wraps, else
    // silence; before the loop's start, once the cursor has come round, the
    // loop's end; before the play region's start, silence. (The three frames
    // behind the cursor were silence, or the frames before a loop region, at
    // every turn of a loop: a click each time in an engine's note and at
    // each end of the music's buffer.)
    auto frame_at = [&](int64_t n, float* lr) {
        if (n >= int64_t(limit) && wraps) n = int64_t(loop_start) + (n - int64_t(loop_start)) % int64_t(loop_end - loop_start);
        else if (wraps && wrapped_)
            while (n < int64_t(loop_start)) n += int64_t(loop_end - loop_start);
        if (n < int64_t(play_start_) || n >= int64_t(limit)) lr[0] = lr[1] = 0;
        else decode_frame(mem, mem_size, uint64_t(n), lr);
    };
    // The block's source frames, left and right, each decoded once into a
    // window that follows the cursor (window_[0] is frame wlo), so the
    // interpolation is a plain sum over eight of them. Started again where
    // the cursor wraps to the loop's start. (Until round 10 each output
    // frame looked its eight up one by one in a small cache.)
    int64_t wlo = 0, whi = 0;
    window_.clear();
    for (uint32_t i = 0; i < frames; ++i) {
        if (!advance_boundary()) return;
        const uint64_t f0 = uint64_t(pos_);
        const double t = pos_ - double(f0);
        if (native_rate) {
            // No interpolation at the source rate: read only the current
            // frame, without staging eight samples or decoding lookahead.
            float s[2] = {};
            frame_at(int64_t(f0), s);
            for (uint32_t c = 0; c < ch; ++c) out[size_t(i) * ch + c] += s[c];
            pos_ += 1.0;
            continue;
        }
        const int64_t from = int64_t(f0) - 3;
        // Large pitch steps can leave a gap between successive windows. Only
        // decode frames that the current interpolation window can actually use.
        if (!started || from < wlo || from >= whi) wlo = whi = from, window_.clear(), started = true;
        while (whi < from + 8) {
            const size_t have = size_t(whi - wlo) * 2;
            int64_t run = 1;
            if (whi >= int64_t(wraps && wrapped_ ? loop_start : play_start_) && whi < int64_t(limit)) {
                // All that the rest of the block reaches at once, up to the
                // turn or the end; a step that jumps frames, as it needs them.
                const int64_t reach = step <= 8.0 ? int64_t(pos_ + step * double(frames - i - 1)) + 5 : from + 8;
                run = std::min(std::max(reach, from + 8), int64_t(limit)) - whi;
                window_.resize(have + size_t(run) * 2);
                decode_run(mem, mem_size, uint64_t(whi), uint32_t(run), &window_[have]);
            } else {
                window_.resize(have + 2);
                frame_at(whi, &window_[have]);
            }
            whi += run;
        }
        const float* x = &window_[size_t(from - wlo) * 2];  // frames f0 - 3 … f0 + 4
        float s[2] = {};
        if (t == 0.0) {
            s[0] = x[6], s[1] = x[7];
        } else {
            // Every weight, a zero one too: a zero weight's term is ±0 and
            // the sum (from +0, of finite samples) is never −0, so adding it
            // changes nothing, and the loop has no branch.
            float w[8];
            lagrange8_fast(t, w);
            interpolate8(x, w, s);
        }
        for (uint32_t c = 0; c < ch; ++c) out[size_t(i) * ch + c] += s[c];
        pos_ += step;
    }
    (void)advance_boundary();
}

// ---------------------------------------------------------------- streaming
void Voice::reset_stream_cache() {
    for (RecentFrame& r : recent_) r.frame = UINT64_MAX;
    cached_block_ = UINT64_MAX;
}

void Voice::make_stream() {
    stream_ = true;
    reset_stream_cache();
    packets_.clear();
    completed_.clear();
    queued_end_ = 0;
    pos_ = 0;
    playing_ = paused_ = discontinuity_ = false;
}

void Voice::queue_packet(uint32_t guest_addr, uint32_t bytes, uint32_t id, bool start) {
    const uint64_t frames = format_.bytes_to_frames(bytes);
    packets_.push_back({guest_addr, bytes, id, queued_end_, frames});
    if (!start && !playing_) {
        queued_end_ += frames;
        return;
    }
    // A voice stopped (after a discontinuity, or never started) starts again
    // at the new packet: the frames since the last one are silence, not data;
    // its envelope starts again with it.
    if (!playing_) {
        reset_stream_cache();
        pos_ = double(queued_end_);
        begin();
    }
    queued_end_ += frames;
    playing_ = true;
    discontinuity_ = false;
}

void Voice::retire_played() {
    while (!packets_.empty() && packets_.front().first + packets_.front().frames <= uint64_t(pos_)) {
        completed_.push_back({packets_.front().id, packets_.front().bytes});
        packets_.pop_front();
    }
    if (packets_.empty() && discontinuity_) {
        playing_ = false;
        discontinuity_ = false;
    }
}

std::vector<Voice::Done> Voice::take_completed() {
    std::vector<Done> v;
    v.swap(completed_);
    return v;
}

std::vector<Voice::Done> Voice::flush() {
    std::vector<Done> v;
    for (const Packet& p : packets_) {
        const uint64_t played = uint64_t(pos_) > p.first ? std::min<uint64_t>(uint64_t(pos_) - p.first, p.frames) : 0;
        v.push_back({p.id, uint32_t(format_.frames_to_bytes(played))});
    }
    packets_.clear();
    reset_stream_cache();
    pos_ = double(queued_end_);
    playing_ = false;
    return v;
}

void Voice::render_stream(const uint8_t* mem, size_t mem_size, float* out, uint32_t frames) {
    if (paused_) return;
    const uint32_t ch = format_.channels;
    const double step = resample_step();
    // The packet last read from (none: no frames), looked for again only past
    // its end, or once a packet has gone.
    Packet from_packet{};
    auto frame_at = [&](int64_t n, float* lr) {
        if (n < 0 || n >= int64_t(queued_end_)) {
            lr[0] = lr[1] = 0;
            return;
        }
        const uint64_t frame = uint64_t(n);
        RecentFrame& kept = recent_[frame & 15];
        if (kept.frame != frame) {
            if (frame - from_packet.first >= from_packet.frames) {
                from_packet = {};
                for (const Packet& q : packets_)
                    if (frame >= q.first && frame < q.first + q.frames) from_packet = q;
            }
            if (from_packet.frames) decode_at(mem, mem_size, from_packet.addr, frame - from_packet.first, frame, kept.lr);
            else kept.lr[0] = kept.lr[1] = 0;
            kept.frame = frame;
        }
        lr[0] = kept.lr[0], lr[1] = kept.lr[1];
    };
    // The source frames in a window that follows the cursor, as render has
    // them. (Each output frame looked its eight up one by one in recent_.)
    int64_t wlo = 0, whi = 0;
    bool started = false;
    const auto put = [&](uint32_t i, const float s[2]) {
        if (ch == 1) out[i] += s[0];
        else out[2 * size_t(i)] += s[0], out[2 * size_t(i) + 1] += s[1];
    };
    Window window(window_);
    uint64_t retire_at = 0;  // where the first packet ends: before it there's nothing to retire
    for (uint32_t i = 0; i < frames; ++i) {
        if (uint64_t(pos_) >= retire_at) {
            retire_played();
            from_packet = {};
            retire_at = packets_.empty() ? 0 : packets_.front().first + packets_.front().frames;
        }
        if (packets_.empty() || pos_ >= double(queued_end_)) {
            // Out of data: stopped after a discontinuity, else starved (waiting, silent).
            if (discontinuity_) playing_ = false, discontinuity_ = false;
            return;
        }
        const uint64_t f0 = uint64_t(pos_);
        float s[2] = {};
        if (const double t = pos_ - double(f0); t == 0.0) {
            frame_at(int64_t(f0), s);
        } else {
            const int64_t from = int64_t(f0) - 3;
            if (!started || from < wlo || from >= whi) wlo = whi = from, window.clear(), started = true;
            for (; whi < from + 8; ++whi) frame_at(whi, window.next());
            float w[8];
            lagrange8_fast(t, w);
            interpolate8(window.at(size_t(from - wlo) * 2), w, s);
        }
        put(i, s);
        // The stream waits at the end of available data. A large pitch step must not consume
        // the beginning of a packet that only arrives after this one has run out.
        pos_ = std::min(pos_ + step, double(queued_end_));
    }
    retire_played();
}

// ---------------------------------------------------------------- saturation and the limiter
void saturate(Bins& bins, uint32_t first_bin, uint32_t count) {
    constexpr float kTop = 1.0f - 1.0f / 8388608.0f;
    if (first_bin >= kMixBinCount) return;
    const uint32_t end = first_bin + std::min(count, kMixBinCount - first_bin);
    for (uint32_t b = first_bin; b < end; ++b) {
        float* x = bins.bin(b);
        for (uint32_t i = 0; i < bins.frames; ++i) {  // never pass on a NaN or an infinity (told by the exponent: a loop that vectorises)
            uint32_t u;
            std::memcpy(&u, &x[i], 4);
            x[i] = (u & 0x7F800000u) != 0x7F800000u ? std::clamp(x[i], -1.0f, kTop) : 0.0f;
        }
    }
}

void OutputGain::process(float* io, uint32_t frames, uint32_t channels, float target) {
    if (!frames || !channels) return;
    if (gain_ < 0) gain_ = target;
    constexpr float step = 1.0f / float(kRamp);
    uint32_t i = 0;
    for (; i < frames && gain_ != target; ++i) {
        gain_ = gain_ < target ? std::min(gain_ + step, target) : std::max(gain_ - step, target);
        for (uint32_t ch = 0; ch < channels; ++ch) io[size_t(i) * channels + ch] *= gain_;
    }
    if (gain_ != 1.0f)
        for (size_t k = size_t(i) * channels; k < size_t(frames) * channels; ++k) io[k] *= gain_;
    last_.assign(io + size_t(frames - 1) * channels, io + size_t(frames) * channels);
}

void OutputGain::sides(float* io, const float* fold, uint32_t frames, uint32_t channels, bool mono, float balance) {
    if (channels != 2 && channels != 6) return;
    const float to = mono ? 1.0f : 0.0f;
    balance = std::clamp(balance, -1.0f, 1.0f);
    if (sides_first_) mono_ = to, balance_ = balance;
    sides_first_ = false;
    constexpr float step = 1.0f / float(kRamp);
    const auto towards = [](float now, float then) { return now < then ? std::min(now + step, then) : std::max(now - step, then); };
    for (uint32_t i = 0; i < frames; ++i) {
        if (mono_ == to && balance_ == balance && to == 0 && balance == 0) return;
        mono_ = towards(mono_, to), balance_ = towards(balance_, balance);
        float* f = io + size_t(i) * channels;
        if (mono_ > 0) {
            // With six speakers the front pair plays what the stereo fold has in its middle, the others nothing.
            const float x = 0.5f * (fold[size_t(i) * 2] + fold[size_t(i) * 2 + 1]);
            const float rest = 1.0f - mono_;
            for (uint32_t k = 2; k < channels; ++k) f[k] *= rest;
            for (int k = 0; k < 2; ++k) f[k] = f[k] * rest + x * mono_;
        }
        const float left = 1.0f - std::max(balance_, 0.0f), right = 1.0f + std::min(balance_, 0.0f);
        f[0] *= left, f[1] *= right;
        if (channels == 6) f[4] *= left, f[5] *= right;
    }
}

const std::vector<float>& OutputGain::stop() {
    const size_t channels = last_.size();
    tail_.resize(channels * kRamp);
    for (uint32_t i = 0; i < kRamp; ++i)
        for (size_t ch = 0; ch < channels; ++ch) tail_[i * channels + ch] = last_[ch] * (1.0f - float(i + 1) / float(kRamp));
    last_.clear();
    gain_ = 0;
    return tail_;
}

void Limiter::process(float* io, uint32_t frames) {
    // Each frame waits kLookahead frames in the ring; slot pos_ holds the
    // one going out now, then pos_ + 1 … the ones after it, k frames from
    // going out. For each frame needing less gain than now, the straight
    // line from here that reaches its need when it goes out; the gain takes
    // the steepest of them (so every frame gets at most what it needs), and
    // otherwise recovers by a slow one-pole, never above what any frame in
    // the window needs, snapping to unity when within 10^−5.
    constexpr double kRelease = 0.99958;  // e^(−1/(0.05 · 48000))
    for (uint32_t i = 0; i < frames; ++i) {
        const float l = std::isfinite(io[2 * i]) ? io[2 * i] : 0.0f;
        const float r = std::isfinite(io[2 * i + 1]) ? io[2 * i + 1] : 0.0f;
        const float peak = std::max(std::fabs(l), std::fabs(r));
        const float incoming = peak > 1.0f ? 1.0f / peak : 1.0f;  // goes out kLookahead frames from now
        double next = incoming < gain_ ? gain_ - (gain_ - incoming) / double(kLookahead + 1) : gain_;
        double lowest = incoming;
        // At unity with nothing in the window or coming in needing less, the
        // search below finds nothing (next and lowest stay 1): skipped.
        if (below_ || incoming < 1.0f || gain_ != 1.0) {
            for (uint32_t k = 0; k < kLookahead; ++k) {
                const uint32_t at = pos_ + k < kLookahead ? pos_ + k : pos_ + k - kLookahead;
                const float n = need_[at];
                lowest = std::min(lowest, double(n));
                if (n < gain_) next = std::min(next, gain_ - (gain_ - n) / double(k + 1));
            }
        }
        if (next < gain_) {
            gain_ = next;
        } else {
            gain_ = std::min(lowest, 1.0 - (1.0 - gain_) * kRelease);
            if (gain_ > 0.99999 && lowest >= 1.0) gain_ = 1.0;
        }
        const float out_l = delay_[2 * pos_], out_r = delay_[2 * pos_ + 1];
        delay_[2 * pos_] = l, delay_[2 * pos_ + 1] = r;
        below_ += uint32_t(incoming < 1.0f) - uint32_t(need_[pos_] < 1.0f);
        need_[pos_] = incoming;
        pos_ = (pos_ + 1) % kLookahead;
        io[2 * i] = gain_ >= 1.0 ? out_l : float(out_l * gain_);
        io[2 * i + 1] = gain_ >= 1.0 ? out_r : float(out_r * gain_);
    }
}

// ---------------------------------------------------------------- WAV output
namespace {
constexpr uint64_t kWavFrames = (uint64_t(UINT32_MAX) - 36) / 4;
bool wav_seek(std::FILE* file, uint64_t offset) {
#ifdef _WIN32
    return _fseeki64(file, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}
}  // namespace

WavWriter::WavWriter(const std::string& path) {
    file_ = qilin::open_file(qilin::native_path(path), "wb");  // a UTF-8 name
    if (!file_) fail("cannot open WAV capture");
    else finish();
}
WavWriter::~WavWriter() { close(); }

bool WavWriter::fail(const char* message) {
    if (healthy_) error_ = message;
    healthy_ = false;
    return false;
}

// Rebuild the header, then restore the exact 64-bit append offset. A Windows
// long/ftell only reaches 2 GB, though a RIFF capture can be almost 4 GB.
bool WavWriter::finish() {
    if (!file_) return false;
    std::array<uint8_t, 44> header{};
    auto word = [&](size_t at, uint32_t value, size_t bytes) {
        for (size_t i = 0; i < bytes; ++i) header[at + i] = uint8_t(value >> (8 * i));
    };
    std::memcpy(header.data(), "RIFF", 4);
    word(4, uint32_t(36 + frames_ * 4), 4);
    std::memcpy(header.data() + 8, "WAVEfmt ", 8);
    word(16, 16, 4), word(20, 1, 2), word(22, 2, 2);
    word(24, kOutputRate, 4), word(28, kOutputRate * 4, 4);
    word(32, 4, 2), word(34, 16, 2);
    std::memcpy(header.data() + 36, "data", 4);
    word(40, uint32_t(frames_ * 4), 4);
    if (!wav_seek(file_, 0) || std::fwrite(header.data(), 1, header.size(), file_) != header.size() ||
        !wav_seek(file_, 44 + frames_ * 4) || std::fflush(file_) != 0)
        return fail("cannot finalise WAV capture");
    return true;
}

bool WavWriter::close() {
    if (file_) {
        // Even on a size-limit failure, leave a header for the frames accepted.
        std::clearerr(file_);
        finish();
        if (std::fclose(file_) != 0) fail("cannot close WAV capture");
        file_ = nullptr;
    }
    return healthy_;
}

bool WavWriter::write(const float* stereo, uint32_t frames) {
    if (!ok()) return false;
    if (frames > kWavFrames - frames_) return fail("WAV capture reached RIFF's 4 GB size limit");
    if (frames && !stereo) return fail("WAV capture received no samples");
    const uint64_t before = frames_;
    std::array<uint8_t, 4096 * 4> buffer;
    for (uint32_t offset = 0; offset < frames;) {
        const uint32_t count = std::min<uint32_t>(4096, frames - offset);
        for (size_t i = 0; i < size_t(count) * 2; ++i) {
            const float sample = stereo[size_t(offset) * 2 + i];
            const int32_t value = std::isnan(sample) ? 0 : int32_t(std::lround(std::clamp(sample, -1.0f, 1.0f) * 32767.0f));
            buffer[2 * i] = uint8_t(value);
            buffer[2 * i + 1] = uint8_t(uint32_t(value) >> 8);
        }
        const size_t written = std::fwrite(buffer.data(), 4, count, file_);
        frames_ += written;
        if (written != count) return fail("cannot write WAV capture samples");
        offset += count;
    }
    if (frames_ / (kOutputRate / 2) != before / (kOutputRate / 2)) return finish();  // every half second, keep the header current
    return true;
}

}  // namespace qilin::audio
