// DirectSound (the XDK's DSOUND library), replaced natively over the audio
// engine (recomp/runtime/audio). docs/audio.md describes the design.
//
// This build's DirectSound is 3936, an early one (the rest of the XDK is
// 4034): its API is the one the game and Bink call, which differs from the
// sister projects' 5558 and 5659. Mix bins are a mask (bit k is bin k) with
// a volume per bin in the mask's order, not DSMIXBINS; there are no
// streams, envelopes, filters, submixes or notifications; 3D is computed by
// the voice client (CMcpxVoiceClient) from its own fields and the device's
// listener, not by a separate calculator over DS3DVOICEDATA. Every
// function here, every offset and every address below is this build's,
// read from its code (the addresses are quoted where they are used).
//
// The game (Radical's sound layer, 0x121000-0x125700) and Bink's
// DirectSound driver (0x1A4270-0x1A4AF8) call 36 of DirectSound's
// functions, all through the C interface (IDirectSound_*,
// IDirectSoundBuffer_*, DirectSoundCreate); each is replaced at its
// address with this build's argument size, checked against its code
// (xdk_ret_bytes.inc) when it is registered. A call to any other
// DirectSound function stops the runtime, naming it (host.cpp's describe).
//
// DirectSound on the Xbox programs the APU's voice processor and runs
// effects on its DSP; here the voices are the audio engine's, mixed in
// software. The pure computation is the library's own, lifted (game.hpp's
// dsound block): XAudioCalculatePitch, and the whole 3D calculation (the
// voice client's calculator, the head-related filter lookup, the I3DL2
// source's levels, the Doppler pitch), run over blocks kept in guest memory
// in this build's layout (see 3D). The audio clock is the host's: the mixer
// runs on its own thread, a few milliseconds behind it, and on every
// DirectSound call it catches up to the time since the device was created,
// so a sound plays for as long as it does on the console and GetStatus
// reports its end when it comes. One lock covers the mixer's state; guest
// code never runs under it.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "audio.hpp"
#include "audio_out.hpp"
#include "clock.hpp"
#include "host.hpp"
#include "strf.hpp"

namespace qilin::host {
namespace {

rt::Mem mem(const rt::Context& c) { return rt::Mem{c.mem, c.mem_size}; }
uint32_t ld(const rt::Context& c, uint32_t a) { return rt::ld32(mem(c), a, 0); }
uint16_t ld16(const rt::Context& c, uint32_t a) { return rt::ld16(mem(c), a, 0); }
uint8_t ld8(const rt::Context& c, uint32_t a) { return rt::ld8(mem(c), a, 0); }
void st(const rt::Context& c, uint32_t a, uint32_t v) { rt::st32(mem(c), a, v, 0); }
uint32_t fbits(float f) { return std::bit_cast<uint32_t>(f); }
float fval(uint32_t v) { return std::bit_cast<float>(v); }

[[noreturn]] void unmodelled(const char* fn, const std::string& what) {
    static std::string why;
    why = strf("%s: %s isn't modelled yet", fn, what.c_str());
    rt::trap(0, why.c_str());
}

constexpr uint32_t kDsOk = 0;

// DirectSound's own data and functions this file reads or calls (all in the
// DSOUND section):
// - the mix bins a voice gets when its mask is 0, by its channel count
//   (0x17B60A reads this table: 1 channel 0x3F, 2 channels 3), and those
//   of every 3D voice (0x7C0, the same function);
// - the head-related filter function DirectSoundUseFullHRTF installs (the
//   pointer at 0x1965F4, in the section's zeroed data) and the one it
//   installs, CSensaura3d_GetFullHRTFFilterPair;
// - the voice client's results as its constructor (0x17F3EC) and a
//   disabled voice (0x17FC63) set them: 16 dwords from 0x183918 at +0xE8,
//   6 from 0x183958 at +0x128.
struct DsLayout {
    uint32_t default_mix_bins, hrtf_function, full_hrtf, calculate_pitch;
    bool voices_3d;
};

constexpr DsLayout kRoadRageLayout{0x183878, 0x1965F4, 0x1800CD, 0x18183E, true};
constexpr DsLayout kDarkSummitLayout{0x185908, 0x198684, 0x182165, 0x1838CC, false};
const DsLayout* g_layout = &kRoadRageLayout;
constexpr uint32_t kMixBins3d = 0x7C0;
constexpr uint32_t kResultTemplate = 0x183918, kI3dl2ResultTemplate = 0x183958;
// Lifted functions the runtime calls (game.hpp: kStartupRoots).
constexpr uint32_t kCalculate3d = 0x17FBE4;     // the voice client's 3D calculator (this, dirty flags)
constexpr uint32_t kHrtfLookup = 0x17E325;      // (this, azimuth, elevation, fold, out left, out right), through g_layout->hrtf_function
constexpr uint32_t kDopplerPitch = 0x17E3A4;    // the pitch of the Doppler ratio at +0x124 (this)

// ---------------------------------------------------------------- objects
struct Buffer {
    uint32_t refs = 1;
    uint32_t flags = 0;
    audio::Voice voice;
    // The voice's mix bins as DirectSound keeps them (CDirectSoundVoice's
    // settings +0x20), and the volume of each, in the mask's bit order
    // (the settings' eight slots from +0x24): voice.mix_bins is made from
    // these.
    uint32_t mask = 0;
    int32_t slot[8] = {};
    int32_t pitch = 0;    // the settings' pitch (+0x14), before Doppler
    int32_t doppler = 0;  // a 3D voice's Doppler pitch, from its last commit
    uint32_t data = 0, bytes = 0;      // SetBufferData's (the settings' +0x48, +0x4C)
    uint32_t own = 0, own_bytes = 0;   // memory DirectSound gave a buffer created with dwBufferBytes (0: the game's own)
    uint32_t block3d = 0;              // a 3D (DSBCAPS_CTRL3D) voice's block in guest memory (see 3D)
};

struct DirectSound {
    std::mutex m;  // everything below; never held while guest code runs
    uint32_t object = 0, refs = 0;
    std::map<uint32_t, std::unique_ptr<Buffer>> buffers;  // by guest address
    std::vector<uint32_t> spare_objects;                  // guest slots for object headers, free
    std::vector<uint32_t> spare_3d;                       // guest slots for 3D voices' blocks, free
    std::multimap<uint32_t, uint32_t> spare_memory;       // buffers' own memory, free: bytes -> address
    uint32_t apu = 0;  // the listener's block (CMcpxAPU's fields, see 3D)
    std::chrono::steady_clock::time_point epoch;
    platform::AudioOut* out = nullptr;  // the speakers, if there's a sound device
    uint64_t mixed = 0;  // output frames mixed so far
    std::unique_ptr<audio::WavWriter> wav;
    std::string dump_path;
    uint8_t* mem = nullptr;  // guest RAM, for the mixer thread
    size_t mem_size = 0;
    audio::Bins bins;
    audio::Limiter limiter;  // the stereo fold's
    std::vector<float> speakers, stereo;
    std::thread mixer;
    std::atomic<bool> quit{false};
    float volume = 1.0f;  // the settings' volume, on what goes to the device
    float peak = 0;       // the mix's loudest sample since the sound log last looked
    bool paused = false;  // the settings menu is up: nothing mixed, the clock stopped
    std::chrono::steady_clock::time_point paused_at;
    std::condition_variable wake;
    void stop() {
        if (mixer.joinable()) {
            quit = true;
            wake.notify_all();
            mixer.join();
        }
        if (wav && !wav->close()) std::fprintf(stderr, "qilin: %s: %s\n", dump_path.c_str(), wav->error().c_str());
        wav.reset();
        out = nullptr;
    }
    ~DirectSound() { stop(); }
};
DirectSound& ds() {
    static DirectSound d;
    return d;
}
using Lock = std::unique_lock<std::mutex>;

// Guest memory carved into slots from pages of contiguous memory, a freed
// slot used again (the lock held): 64-byte object headers, so the game and
// Bink hold real pointers, and 512-byte blocks for 3D voices.
uint32_t guest_slot(rt::Context& c, std::vector<uint32_t>& spare, uint32_t bytes, const char* what) {
    if (spare.empty()) {
        const uint32_t page = contiguous(0x1000, 0, kPhysicalLimit - 1, 0x1000, 4);
        if (!page) rt::trap(0, strf("DirectSound: out of guest memory for %s", what).c_str());
        for (uint32_t at = 0x1000; at >= bytes; at -= bytes) spare.push_back(page + at - bytes);
    }
    const uint32_t a = spare.back();
    spare.pop_back();
    std::memset(c.mem + a, 0, bytes);
    return a;
}
constexpr uint32_t kObjectBytes = 64, k3dBlockBytes = 0x200;

Buffer& buffer(uint32_t a, const char* fn) {
    auto it = ds().buffers.find(a);
    if (it == ds().buffers.end()) unmodelled(fn, strf("a buffer the runtime didn't create (%08X)", a));
    return *it->second;
}

// Calls a lifted DirectSound function from the runtime, `this` in ecx,
// keeping the caller's registers; returns its eax.
uint32_t call_library(rt::Context& c, uint32_t fn, uint32_t self, std::initializer_list<uint32_t> args) {
    const uint32_t saved[4] = {c.eax, c.ecx, c.edx, c.ebx};
    c.ecx = self;
    call_guest(c, fn, args);
    const uint32_t r = c.eax;
    c.eax = saved[0], c.ecx = saved[1], c.edx = saved[2], c.ebx = saved[3];
    return r;
}

// XAudioCalculatePitch, the library's own: 4096 × log2(rate / 48000)
// through the x87, rounded as the console rounds it.
int32_t calculate_pitch(rt::Context& c, uint32_t rate) { return int32_t(call_library(c, g_layout->calculate_pitch, 0, {rate})); }

// The audio clock: 48 kHz frames since DirectSoundCreate, on the host's clock.
uint64_t audio_now() {
    const DirectSound& d = ds();
    if (!d.object) return 0;
    if (d.paused) return uint64_t(std::chrono::duration<double>(d.paused_at - d.epoch).count() * audio::kOutputRate);
    return uint64_t(std::chrono::duration<double>(host::clock::now() - d.epoch).count() * audio::kOutputRate);
}

// One block of the mix: every voice into the bins, the crosstalk
// canceller's inputs to their speakers (the binaural signal as it is: the
// canceller, for speakers, isn't applied), then the speakers to the device:
// 5.1 as they are (front left, right, centre, LFE, back left, right: SDL's
// order too), or folded to stereo (the centre at -3 dB into both, the back
// bins into their sides, the LFE left out) through a peak limiter. The bins
// saturate where the console's do: 24-bit, after the voices and after the
// DSP's effects.
//
// The crosstalk bins in this build: a 3D voice feeds bins 6-10 (mask 0x7C0)
// on routes 0-4 in that order. The hardware's head-related filter puts the
// left ear on routes 0-1 and the right on 2-3, and DirectSound's 3D gives
// routes 0 and 2 the front level and 1 and 3 the back level (0x17E4BD,
// from 0x17EC99, which silences the back pair for stereo speakers): so bin
// 6 is the left front, 7 the left back, 8 the right front, 9 the right
// back. (The sisters' builds name 7 the right front; their DirectSound
// orders a 3D voice's bins itself.) The game's effects image runs no
// reverb (its I3DL2 index is -1) and nothing sends to bin 10 with any
// level (every 3D voice's room level is -10000), so there is no reverb.
void mix_block(DirectSound& d, uint32_t n) {
    d.bins.clear(n);
    for (auto& [addr, b] : d.buffers) b->voice.mix(d.mem, d.mem_size, d.bins, n);
    audio::saturate(d.bins, 0, audio::kMixBinCount);  // the voice processor's 24-bit mix buffer
    static constexpr uint32_t kXtlkTo[4] = {audio::kFrontLeft, audio::kBackLeft, audio::kFrontRight, audio::kBackRight};
    for (uint32_t k = 0; k < 4; ++k) {
        const float* from = d.bins.bin(6 + k);
        float* to = d.bins.bin(kXtlkTo[k]);
        for (uint32_t i = 0; i < n; ++i) to[i] += from[i];
    }
    audio::saturate(d.bins, 0, 6);  // the DSP's 24-bit outputs
    const float* fl = d.bins.bin(audio::kFrontLeft);
    const float* fr = d.bins.bin(audio::kFrontRight);
    const float* fc = d.bins.bin(audio::kFrontCenter);
    const float* lfe = d.bins.bin(audio::kLowFrequency);
    const float* bl = d.bins.bin(audio::kBackLeft);
    const float* br = d.bins.bin(audio::kBackRight);
    d.stereo.resize(size_t(n) * 2);
    for (uint32_t i = 0; i < n; ++i) {
        d.stereo[2 * i] = fl[i] + fc[i] * 0.70710678f + bl[i];
        d.stereo[2 * i + 1] = fr[i] + fc[i] * 0.70710678f + br[i];
    }
    d.limiter.process(d.stereo.data(), n);
    if (d.wav && !d.wav->write(d.stereo.data(), n)) {
        std::fprintf(stderr, "qilin: %s: %s; capture stopped, playback continues\n", d.dump_path.c_str(), d.wav->error().c_str());
        d.wav.reset();
    }
    for (float x : d.stereo) d.peak = std::max(d.peak, std::fabs(x));
    const float v = d.volume;
    if (d.out && d.out->channels() == 6) {
        d.speakers.resize(size_t(n) * 6);
        for (uint32_t i = 0; i < n; ++i) {
            float* o = &d.speakers[size_t(i) * 6];
            o[0] = fl[i] * v, o[1] = fr[i] * v, o[2] = fc[i] * v, o[3] = lfe[i] * v, o[4] = bl[i] * v, o[5] = br[i] * v;
        }
        d.out->push(d.speakers.data(), n);
    } else if (d.out) {
        if (v != 1.0f)
            for (float& x : d.stereo) x *= v;
        d.out->push(d.stereo.data(), n);
    }
}

// Brings the mix up to now (the lock held).
void catch_up() {
    DirectSound& d = ds();
    if (!d.object) return;
    const uint64_t target = audio_now();
    while (d.mixed < target) {
        const uint32_t n = uint32_t(std::min<uint64_t>(target - d.mixed, 256));
        mix_block(d, n);
        d.mixed += n;
    }
}

// The mixer's own thread: it keeps the mix (and the device's queue) up to
// the clock between the game's DirectSound calls.
void mixer_thread() {
    DirectSound& d = ds();
    Lock l(d.m);
    while (!d.quit) {
        catch_up();
        d.wake.wait_for(l, std::chrono::milliseconds(4));
    }
}

// ---------------------------------------------------------------- formats
// WAVEFORMATEX: wFormatTag, nChannels, nSamplesPerSec, nAvgBytesPerSec,
// nBlockAlign, wBitsPerSample, cbSize. The game's sounds are all Xbox
// ADPCM (tag 0x69: its own format builder, 0x1249A0, 64 samples and 36
// bytes a channel per block), Bink's 16-bit PCM.
audio::Format read_format(rt::Context& c, uint32_t wfx, const char* fn) {
    audio::Format f;
    const uint32_t tag = ld16(c, wfx), channels = ld16(c, wfx + 2), bits = ld16(c, wfx + 14);
    f.rate = ld(c, wfx + 4);
    f.channels = channels;
    if (channels < 1 || channels > 2) unmodelled(fn, strf("%u channels", channels));
    if (tag == 1 && (bits == 8 || bits == 16)) {
        f.codec = audio::Format::Codec::Pcm;
        f.bits = bits;
    } else if (tag == 0x69) {
        f.codec = audio::Format::Codec::XboxAdpcm;
        f.bits = 4;
    } else {
        unmodelled(fn, strf("wave format tag %#x with %u bits", tag, bits));
    }
    if (ld16(c, wfx + 12) != f.block_bytes()) unmodelled(fn, strf("a block alignment of %u bytes", ld16(c, wfx + 12)));
    return f;
}

// ---------------------------------------------------------------- mix bins
// The voice's mask as 0x17B60A makes it: a 3D voice's is always 0x7C0;
// otherwise the one given, or for 0 the default for its channel count.
uint32_t effective_mask(rt::Context& c, const Buffer& b, uint32_t mask) {
    if (b.flags & 0x10) return kMixBins3d;
    return mask ? mask : ld(c, g_layout->default_mix_bins + 4 * b.voice.format().channels);
}

// The voice's bins, from its mask and volume slots (the hardware takes at
// most eight: CMcpxVoiceClient_SetMixBins, 0x17E3F2).
void make_bins(Buffer& b, const char* fn) {
    if (std::popcount(b.mask) > 8) unmodelled(fn, strf("a mix bin mask of more than eight bins (%08X)", b.mask));
    b.voice.mix_bins.clear();
    for (uint32_t bin = 0, s = 0; bin < 32; ++bin)
        if (b.mask >> bin & 1) b.voice.mix_bins.push_back({bin, b.slot[s++]});
}

// SetMixBinVolumes as CDirectSoundVoice_SetMixBinVolumes (0x17B6E5) does
// it: for each bin the given mask names, the next volume (0 with no list)
// goes into the voice's slot at that point, where the slot advances past
// each bin of the voice's own mask. (A bin the voice doesn't feed so
// writes the slot of the next one it does: the original's.)
void set_mix_bin_volumes(rt::Context& c, Buffer& b, uint32_t mask, uint32_t volumes, const char* fn) {
    for (uint32_t bin = 0, s = 0; bin < 32; ++bin) {
        if (mask >> bin & 1) {
            const int32_t v = volumes ? int32_t(ld(c, volumes)) : 0;
            if (volumes) volumes += 4;
            if (s >= 8) unmodelled(fn, strf("a volume past the voice's eighth bin (masks %08X, %08X)", mask, b.mask));
            b.slot[s] = v;
        }
        if (b.mask >> bin & 1) ++s;
    }
    make_bins(b, fn);
}

// ---------------------------------------------------------------- 3D
// DirectSound's 3D, as this build's library does it. The voice client
// (CMcpxVoiceClient) keeps a 3D voice's settings and the calculator's
// results in its own fields; the device (CMcpxAPU) keeps the listener's.
// Setters store a field and its dirty flags and commit the voice unless
// told to defer (dwApply bit 0); the device's CommitDeferredSettings
// (CMcpxAPU_Commit3dSettings, 0x17D166) takes the listener's flags,
// computes the listener's right vector (top × front) when its orientation
// changed, and commits every 3D voice with those flags added
// (CMcpxVoiceClient_Commit3dSettings_4, 0x17FCC2): the calculator
// (0x17FBE4) runs the parts the flags name, then the voice's volumes, pitch,
// filter and head-related filter are programmed from its results.
//
// Here both blocks live in guest memory in the library's layout, with the
// fields the calculator reads and writes; the calculator and what it calls
// run lifted, and its results are applied natively, as the voice client's
// SetVolume (0x17E4BD), SetPitch (0x17E6B3), SetFilter (0x17F05C) and the
// head-related filter's programming (0x17EEFF) read them.
//
// The voice's block (the voice client's offsets):
//   +0x0C the device's block; +0x20 position, +0x2C velocity (3 floats);
//   +0x38, +0x3C the cone's inside and outside angles (degrees); +0x40 its
//   orientation; +0x4C its outside volume; +0x50, +0x54 the minimum and
//   maximum distance; +0x58 the mode (2: disabled); +0x5C the I3DL2
//   source (DSI3DL2BUFFER, 9 dwords); +0x80 the dirty flags; results from
//   +0xE8: the position relative to the listener, +0x100 the distance (a
//   double), +0x108 and +0x10C the azimuth and elevation, +0x114 the
//   distance's attenuation, +0x118 the cone's, +0x11C and +0x120 the
//   front and back levels, +0x124 the Doppler ratio, +0x128 the I3DL2
//   direct and +0x130 room levels, +0x138 and +0x13C their filters'
//   coefficients.
// The device's block (CMcpxAPU's): +0xCC a block whose +0x08 is the
//   speaker setting; +0x148 position, +0x154 velocity, +0x160 front, +0x16C
//   top; +0x178, +0x17C, +0x180 the distance, rolloff and Doppler factors;
//   +0x184 the I3DL2 listener (DSI3DL2LISTENER); +0x1B4 the dirty flags;
//   +0x1B8 the right vector.
// Dirty flags (the setters'): position 0xFF, velocity 0x40, distances
// 0x04, cone angles and outside volume 0x10, cone orientation 0x18, I3DL2
// source 0x80; the listener's position 0xFF, velocity and Doppler 0x40,
// distance factor 0x60, rolloff 0x04, orientation 0x26.
constexpr uint32_t kApuSpeakers = 0xCC, kApuFlags = 0x1B4, kApuBytes = 0x1C4, kApuSpeakerBlock = 0x1D0;
constexpr uint32_t kVoiceFlags = 0x80;

// The device's block as CMcpxAPU's constructor leaves it (0x17D55E on):
// the listener at the origin, still, facing +z with +y up, the factors 1,
// the I3DL2 listener's defaults (no room), the right vector +x; and the
// speaker setting, the console's (as ExQueryNonVolatileSetting reports it:
// host::audio_surround()).
void make_listener(rt::Context& c, uint32_t apu) {
    const uint32_t one = fbits(1.0f);
    st(c, apu + kApuSpeakers, apu + kApuSpeakerBlock);
    st(c, apu + kApuSpeakerBlock + 8, audio_surround() ? 0x00010002u : 0u);
    st(c, apu + 0x168, one);  // front (0, 0, 1)
    st(c, apu + 0x170, one);  // top (0, 1, 0)
    st(c, apu + 0x178, one), st(c, apu + 0x17C, one), st(c, apu + 0x180, one);
    static constexpr uint32_t kI3dl2[12] = {0xFFFFD8F0, 0, 0, 0x3F800000, 0x3F000000, 0xFFFFD8F0,
                                            0x3CA3D70A, 0xFFFFD8F0, 0x3D23D70A, 0x42C80000, 0x42C80000, 0x459C4000};
    for (uint32_t k = 0; k < 12; ++k) st(c, apu + 0x184 + 4 * k, kI3dl2[k]);
    st(c, apu + 0x1B8, one);  // right (1, 0, 0)
}

// A 3D voice's block as the voice client's constructor makes it (0x17F3EC):
// the voice at the origin, still, cone angles 360°, facing +z, distances 1
// to 1e9, the I3DL2 source's defaults (occlusion LF ratio 0.25), every
// field dirty, the results the templates'.
void make_3d(rt::Context& c, Buffer& b) {
    if (!(b.flags & 0x10)) return;
    const uint32_t blk = guest_slot(c, ds().spare_3d, k3dBlockBytes, "3D voices");
    st(c, blk + 0x0C, ds().apu);
    st(c, blk + 0x38, 360), st(c, blk + 0x3C, 360);
    st(c, blk + 0x48, fbits(1.0f));
    st(c, blk + 0x50, fbits(1.0f));
    st(c, blk + 0x54, 0x4E6E6B28);  // 1e9
    st(c, blk + 0x7C, fbits(0.25f));
    st(c, blk + kVoiceFlags, 0xFF);
    for (uint32_t k = 0; k < 16; ++k) st(c, blk + 0xE8 + 4 * k, ld(c, kResultTemplate + 4 * k));
    for (uint32_t k = 0; k < 6; ++k) st(c, blk + 0x128 + 4 * k, ld(c, kI3dl2ResultTemplate + 4 * k));
    b.block3d = blk;
}

// The pitch the voice processor gets: the settings' pitch plus a 3D
// voice's Doppler pitch, held to -0x7FFF..0x1FFF (0x17E6B3).
void apply_pitch(Buffer& b) { b.voice.pitch = std::clamp(b.pitch + (b.block3d ? b.doppler : 0), -0x7FFF, 0x1FFF); }

// Commits a 3D voice (CMcpxVoiceClient_Commit3dSettings_4 without the
// hardware): its dirty flags and the listener's, the calculator over them,
// then the voice programmed from the results. Guest code runs: not under
// the mixer's lock.
void commit_voice(rt::Context& c, uint32_t a, uint32_t blk, uint32_t listener_flags) {
    const uint32_t flags = (ld(c, blk + kVoiceFlags) | listener_flags) & 0xFF;
    st(c, blk + kVoiceFlags, 0);
    call_library(c, kCalculate3d, blk, {flags});
    const bool disabled = ld(c, blk + 0x58) == 2;
    // The head-related filter (0x17EEFF): the lookup DirectSoundUseFullHRTF
    // installed, at the azimuth and elevation, folding the rear onto the
    // front with surround speakers (whose back pair carries the rear); 31
    // taps an ear and the delay: the left table's byte 31 at azimuths from
    // 0 on, else the right's negated.
    struct {
        uint8_t taps[2][31];
        int32_t itd;
    } hrtf{};
    const bool new_hrtf = flags & 0x02;
    if (new_hrtf) {
        if (!ld(c, g_layout->hrtf_function)) unmodelled("Commit3dSettings", "3D before the game chose a head-related filter (DirectSoundUseFullHRTF)");
        const uint32_t speakers = ld(c, ld(c, ds().apu + kApuSpeakers) + 8);
        const uint32_t fold = (speakers & 0xFFFF) == 2 || (speakers & 0x80010000u) == 0x10000 ? 1 : 0;
        const uint32_t esp = c.esp;
        c.esp -= 16;  // the two pointers it returns, on the guest's stack
        const uint32_t out = c.esp;
        const uint32_t azimuth = ld(c, blk + 0x108), elevation = ld(c, blk + 0x10C);
        call_library(c, kHrtfLookup, blk, {azimuth, elevation, fold, out, out + 4});
        const uint32_t left = ld(c, out), right = ld(c, out + 4);
        c.esp = esp;
        for (uint32_t k = 0; k < 31; ++k) hrtf.taps[0][k] = ld8(c, left + k), hrtf.taps[1][k] = ld8(c, right + k);
        hrtf.itd = fval(azimuth) >= 0.0f ? int32_t(ld8(c, left + 31)) : -int32_t(ld8(c, right + 31));
    }
    const int32_t doppler = int32_t(call_library(c, kDopplerPitch, blk, {}));
    auto i = [&](uint32_t off) { return int64_t(int32_t(ld(c, blk + off))); };
    // The routes' 3D levels (0x17E4BD): the distance's and the cone's
    // attenuation on every route; routes 0 and 2 the direct level and the
    // front level, 1 and 3 the direct level and the back level, 4 the room
    // level.
    const int64_t base = i(0x114) + i(0x118);
    const int64_t route[5] = {base + i(0x128) + i(0x11C), base + i(0x128) + i(0x120), base + i(0x128) + i(0x11C),
                              base + i(0x128) + i(0x120), base + i(0x130)};
    const uint32_t fcb = disabled ? 0 : ld(c, blk + 0x13C) << 16 | (ld(c, blk + 0x138) & 0xFFFF);
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(a, "Commit3dSettings");
    audio::Voice3d& v = b.voice.three_d;
    v.active = true;
    std::fill(std::begin(v.bin_offset), std::end(v.bin_offset), 0);
    for (size_t r = 0; r < b.voice.mix_bins.size(); ++r)
        v.bin_offset[b.voice.mix_bins[r].bin] = int32_t(std::clamp<int64_t>(r < 5 ? route[r] : base, INT32_MIN, INT32_MAX));
    v.pitch_offset = 0;
    b.doppler = doppler;
    apply_pitch(b);
    v.fcb = fcb;
    v.fcb_set = true;
    if (new_hrtf) {
        std::memcpy(v.taps, hrtf.taps, sizeof hrtf.taps);
        v.itd = hrtf.itd;
        v.hrtf = true;
    }
}

// The device's commit (CMcpxAPU_Commit3dSettings): the listener's flags
// taken, its right vector made when its orientation changed (in double
// precision, then to float), every 3D voice committed with them.
void commit_all(rt::Context& c) {
    const uint32_t apu = ds().apu;
    const uint32_t flags = ld(c, apu + kApuFlags);
    st(c, apu + kApuFlags, 0);
    if (flags & 0x26) {
        auto f = [&](uint32_t off) { return double(fval(ld(c, apu + off))); };
        const double fx = f(0x160), fy = f(0x164), fz = f(0x168), tx = f(0x16C), ty = f(0x170), tz = f(0x174);
        st(c, apu + 0x1B8, fbits(float(ty * fz - tz * fy)));
        st(c, apu + 0x1BC, fbits(float(tz * fx - tx * fz)));
        st(c, apu + 0x1C0, fbits(float(tx * fy - ty * fx)));
    }
    if (flags & 0x100) unmodelled("CommitDeferredSettings", "the I3DL2 listener (the DSP's reverb)");
    std::vector<std::pair<uint32_t, uint32_t>> voices;
    {
        Lock lock_(ds().m);
        for (const auto& [addr, b] : ds().buffers)
            if (b->block3d) voices.emplace_back(addr, b->block3d);
    }
    for (const auto& [a, blk] : voices) commit_voice(c, a, blk, flags);
}

// ---------------------------------------------------------------- DirectSound
// HRESULT DirectSoundCreate(LPGUID, LPDIRECTSOUND*, LPUNKNOWN): the one
// device; a second create returns it with another reference, as on the
// Xbox (the game makes it, then Bink asks for it again).
void direct_sound_create(rt::Context& c) {
    Lock lock_(ds().m);
    DirectSound& d = ds();
    if (!d.object) {
        d.object = guest_slot(c, d.spare_objects, kObjectBytes, "objects");
        d.apu = contiguous(0x1000, 0, kPhysicalLimit - 1, 0x1000, 4);
        if (!d.apu) rt::trap(0, "DirectSound: out of guest memory for the listener");
        std::memset(c.mem + d.apu, 0, kApuBytes);
        make_listener(c, d.apu);
        d.epoch = host::clock::now();
        d.mem = c.mem, d.mem_size = c.mem_size;
        // With virtual time the mix is brought up to the clock only from the
        // game's own threads (pump_audio, the calls).
        if (!host::clock::is_virtual()) d.mixer = std::thread(mixer_thread);
        if (!d.dump_path.empty()) {
            d.wav = std::make_unique<audio::WavWriter>(d.dump_path);
            if (!d.wav->ok()) {
                std::fprintf(stderr, "qilin: %s: %s\n", d.dump_path.c_str(), d.wav->error().c_str());
                d.wav.reset();
            }
        }
        std::printf("qilin_run: DirectSound: %u Hz software mix on its own thread, to %s%s%s\n", audio::kOutputRate,
                    d.out && d.out->channels() == 6 ? "5.1" : "stereo", d.wav ? ", written to " : "", d.wav ? d.dump_path.c_str() : "");
    }
    ++d.refs;
    st(c, arg(c, 1), d.object);
    ret(c, kDsOk, 12);
}

DirectSound& device(rt::Context& c, const char* fn) {
    DirectSound& d = ds();
    if (!d.object || arg(c, 0) != d.object) unmodelled(fn, strf("a DirectSound object the runtime didn't create (%08X)", arg(c, 0)));
    return d;
}

void ds_add_ref(rt::Context& c) {
    Lock lock_(ds().m);
    ret(c, ++device(c, "IDirectSound_AddRef").refs, 4);
}

void ds_release(rt::Context& c) {
    Lock lock_(ds().m);
    DirectSound& d = device(c, "IDirectSound_Release");
    if (d.refs == 0) unmodelled("IDirectSound_Release", "releasing the device more often than it was made");
    --d.refs;  // the device stays: freeing it isn't modelled (the game keeps it to the end)
    ret(c, d.refs, 4);
}

// HRESULT IDirectSound_DownloadEffectsImage(LPDIRECTSOUND, LPCVOID pvImageBuffer,
//     DWORD dwImageSize, LPCDSEFFECTIMAGELOC pImageLoc, LPDSEFFECTIMAGEDESC* ppImageDesc):
// loads a program for the APU's DSP. The game loads img\dsstdfx.bin (0x121070)
// and says where its effects are: no I3DL2 reverb (-1), the crosstalk
// canceller at 1. The DSP isn't emulated: the crosstalk canceller's inputs
// go to their speakers as they are (mix_block). The description of the
// image isn't built: the pointer is given as null, and the game, which
// keeps it in a local it never reads, doesn't look.
void download_effects_image(rt::Context& c) {
    Lock lock_(ds().m);
    device(c, "IDirectSound_DownloadEffectsImage");
    const uint32_t size = arg(c, 2), loc = arg(c, 3), desc_out = arg(c, 4);
    if (desc_out) st(c, desc_out, 0);
    const int32_t reverb = loc ? int32_t(ld(c, loc)) : -1;
    if (reverb != -1) unmodelled("IDirectSound_DownloadEffectsImage", strf("an image with an I3DL2 reverb (effect %d)", reverb));
    std::printf("qilin_run: DirectSound: effects image of %u bytes (no reverb, crosstalk canceller at effect %d), not run\n", size,
                loc ? int32_t(ld(c, loc + 4)) : -1);
    ret(c, kDsOk, 20);
}

// VOID DirectSoundUseFullHRTF(): installs the full head-related filter
// table's lookup for 3D voices, as the original does (0x17B2F9).
void use_full_hrtf(rt::Context& c) {
    st(c, g_layout->hrtf_function, g_layout->full_hrtf);
    ret(c, c.eax, 0);
}

// VOID DirectSoundDoWork(): DirectSound's periodic work; here, mixing up to now.
void do_work(rt::Context& c) {
    {
        Lock lock_(ds().m);
        catch_up();
    }
    ret(c, c.eax, 0);
}

// The listener's setters (IDirectSound_*, as CMcpxAPU_Set3d* 0x17D835 on):
// the fields into the device's block, its dirty flags, and a commit
// unless DS3D_DEFERRED (bit 0 of dwApply).
void set_listener(rt::Context& c, const char* fn, uint32_t offset, uint32_t count, uint32_t dirty, uint32_t apply, uint32_t bytes) {
    {
        Lock lock_(ds().m);
        device(c, fn);
    }
    const uint32_t apu = ds().apu;
    for (uint32_t k = 0; k < count; ++k) st(c, apu + offset + 4 * k, arg(c, 1 + int(k)));
    st(c, apu + kApuFlags, ld(c, apu + kApuFlags) | dirty);
    if (!(apply & 1)) commit_all(c);
    ret(c, kDsOk, bytes);
}
// (LPDIRECTSOUND, FLOAT, DWORD dwApply)
void set_distance_factor(rt::Context& c) { set_listener(c, "IDirectSound_SetDistanceFactor", 0x178, 1, 0x60, arg(c, 2), 12); }
void set_doppler_factor(rt::Context& c) { set_listener(c, "IDirectSound_SetDopplerFactor", 0x180, 1, 0x40, arg(c, 2), 12); }
void set_rolloff_factor(rt::Context& c) { set_listener(c, "IDirectSound_SetRolloffFactor", 0x17C, 1, 0x04, arg(c, 2), 12); }
// (LPDIRECTSOUND, FLOAT x, y, z, DWORD dwApply)
void set_listener_position(rt::Context& c) { set_listener(c, "IDirectSound_SetPosition", 0x148, 3, 0xFF, arg(c, 4), 20); }
void set_listener_velocity(rt::Context& c) { set_listener(c, "IDirectSound_SetVelocity", 0x154, 3, 0x40, arg(c, 4), 20); }
// (LPDIRECTSOUND, FLOAT xFront, yFront, zFront, xTop, yTop, zTop, DWORD dwApply): front at +0x160, top after it
void set_orientation(rt::Context& c) { set_listener(c, "IDirectSound_SetOrientation", 0x160, 6, 0x26, arg(c, 7), 32); }

// HRESULT IDirectSound_CommitDeferredSettings(LPDIRECTSOUND)
void commit_deferred_settings(rt::Context& c) {
    {
        Lock lock_(ds().m);
        device(c, "IDirectSound_CommitDeferredSettings");
        catch_up();
    }
    commit_all(c);
    ret(c, kDsOk, 4);
}

// ---------------------------------------------------------------- buffers
// HRESULT IDirectSound_CreateSoundBuffer(LPDIRECTSOUND, LPCDSBUFFERDESC, LPDIRECTSOUNDBUFFER*, LPUNKNOWN)
// DSBUFFERDESC (this build's, 0x17C73A): dwSize, dwFlags, dwBufferBytes,
// lpwfxFormat, dwMixBinMask, dwInputMixBinMask. As CDirectSoundBufferSettings
// starts a voice (0x17C187): headroom 0 for a 3D (0x10), submix (0x2000) or
// effects-input (0x80000) buffer, else 600 (6 dB); volume 0; the pitch of
// the format's rate; the mask's bins at volume 0.
void create_sound_buffer(rt::Context& c) {
    const char* fn = "IDirectSound_CreateSoundBuffer";
    const uint32_t desc = arg(c, 1), out = arg(c, 2);
    const uint32_t flags = ld(c, desc + 4), bytes = ld(c, desc + 8), wfx = ld(c, desc + 12), mask = ld(c, desc + 16);
    if (flags & 0x82000) unmodelled(fn, strf("a submix or effects-input buffer (flags %#x)", flags));
    if ((flags & 0x10) && !g_layout->voices_3d) unmodelled(fn, "a 3D buffer in Dark Summit");
    if (!wfx) unmodelled(fn, "a buffer without a format");
    const int32_t pitch = calculate_pitch(c, ld(c, wfx + 4));  // guest code: before the lock
    Lock lock_(ds().m);
    device(c, fn);
    auto b = std::make_unique<Buffer>();
    b->flags = flags;
    b->voice.set_format(read_format(c, wfx, fn));
    b->pitch = pitch;
    apply_pitch(*b);
    b->voice.headroom = (flags & 0x10) ? 0 : 600;
    b->mask = effective_mask(c, *b, mask);
    make_bins(*b, fn);
    if (bytes) {
        // A buffer with its own memory: DirectSound allocates it (silence),
        // and Lock hands out pointers into it.
        auto& spare = ds().spare_memory;
        uint32_t own = 0;
        if (const auto it = spare.find(bytes); it != spare.end()) own = it->second, spare.erase(it);
        else own = contiguous(bytes, 0, 0xFFFFFFFFu, 0, 4);
        if (!own) unmodelled(fn, strf("%u bytes of buffer memory (none left)", bytes));
        rt::check(mem(c), own, bytes, 0);
        rt::traced(own, bytes);
        std::memset(c.mem + own, 0, bytes);
        b->own = own, b->own_bytes = bytes;
        b->data = own, b->bytes = bytes;
        b->voice.set_data(own, bytes);
    }
    make_3d(c, *b);
    const uint32_t obj = guest_slot(c, ds().spare_objects, kObjectBytes, "objects");
    ds().buffers[obj] = std::move(b);
    st(c, out, obj);
    ret(c, kDsOk, 16);
}

void buffer_release(rt::Context& c) {
    Lock lock_(ds().m);
    const uint32_t a = arg(c, 0);
    Buffer& b = buffer(a, "IDirectSoundBuffer_Release");
    const uint32_t refs = --b.refs;
    if (refs == 0) {
        catch_up();
        if (b.block3d) ds().spare_3d.push_back(b.block3d);
        if (b.own) ds().spare_memory.emplace(b.own_bytes, b.own);
        ds().buffers.erase(a);
        ds().spare_objects.push_back(a);
    }
    ret(c, refs, 4);
}

// HRESULT IDirectSoundBuffer_SetBufferData(LPDIRECTSOUNDBUFFER, LPVOID pvBufferData, DWORD dwBufferBytes):
// the same data again changes nothing (0x17C3F5); new data stops the voice
// and plays from its start, the loop the whole of it (0x17C31B).
void set_buffer_data(rt::Context& c) {
    const char* fn = "IDirectSoundBuffer_SetBufferData";
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), fn);
    const uint32_t data = arg(c, 1), bytes = arg(c, 2);
    if (data != b.data || bytes != b.bytes) {
        if (!data && bytes) unmodelled(fn, "DirectSound allocating the buffer's memory (a null pointer)");
        b.voice.stop();
        b.data = data, b.bytes = bytes;
        b.voice.set_data(data, bytes);
    }
    ret(c, kDsOk, 12);
}

#define BUFFER_SETTER(name, bytes, ...)                  \
    void name(rt::Context& c) {                          \
        Lock lock_(ds().m);                              \
        catch_up();                                      \
        Buffer& b = buffer(arg(c, 0), #name);            \
        __VA_ARGS__;                                     \
        ret(c, kDsOk, bytes);                            \
    }

// SetVolume and SetHeadroom: the voice processor gets volume - headroom
// (0x17B66C, 0x17B6A6), not held to any range (its attenuation is).
BUFFER_SETTER(set_volume, 8, b.voice.volume = int32_t(arg(c, 1)))
BUFFER_SETTER(set_headroom, 8, b.voice.headroom = int32_t(arg(c, 1)))
// HRESULT SetMixBins(LPDIRECTSOUNDBUFFER, DWORD dwMixBinMask), as 0x17C2C3:
// a mask other than the voice's becomes its mask (0x17B60A), then the bins
// the given mask names are set to volume 0.
BUFFER_SETTER(set_mix_bins, 8, {
    const uint32_t mask = arg(c, 1);
    if (mask != b.mask) {
        b.mask = effective_mask(c, b, mask);
        make_bins(b, "IDirectSoundBuffer_SetMixBins");
        set_mix_bin_volumes(c, b, mask, 0, "IDirectSoundBuffer_SetMixBins");
    }
})
// HRESULT SetMixBinVolumes(LPDIRECTSOUNDBUFFER, DWORD dwMixBinMask, const LONG* alVolumes)
BUFFER_SETTER(set_mix_bin_volumes_12, 12, set_mix_bin_volumes(c, b, arg(c, 1), arg(c, 2), "IDirectSoundBuffer_SetMixBinVolumes"))
BUFFER_SETTER(set_current_position, 8, b.voice.set_position(arg(c, 1)))
BUFFER_SETTER(stop, 4, b.voice.stop())

// HRESULT IDirectSoundBuffer_SetFrequency(LPDIRECTSOUNDBUFFER, DWORD dwFrequency):
// the pitch for that rate (XAudioCalculatePitch, lifted), 0 the format's
// own (0x17C280).
void set_frequency(rt::Context& c) {
    uint32_t rate = arg(c, 1);
    if (!rate) {
        Lock lock_(ds().m);
        rate = buffer(arg(c, 0), "IDirectSoundBuffer_SetFrequency").voice.format().rate;
    }
    const int32_t pitch = calculate_pitch(c, rate);  // guest code: before the lock
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_SetFrequency");
    b.pitch = pitch;
    apply_pitch(b);
    ret(c, kDsOk, 8);
}

// HRESULT IDirectSoundBuffer_Play(LPDIRECTSOUNDBUFFER, DWORD, DWORD, DWORD dwFlags):
// this build reads only DSBPLAY_LOOPING (1) (0x17B98B); a voice not playing
// starts where it was left (CMcpxBuffer, 0x1812E3), from the start once it
// has played to its end.
void play(rt::Context& c) {
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_Play");
    b.voice.play((arg(c, 3) & 1) != 0);
    ret(c, kDsOk, 16);
}

// HRESULT IDirectSoundBuffer_GetStatus(LPDIRECTSOUNDBUFFER, LPDWORD pdwStatus):
// DSBSTATUS_PLAYING (1), with DSBSTATUS_LOOPING (4) when looping (0x180D9C).
void get_status(rt::Context& c) {
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_GetStatus");
    st(c, arg(c, 1), b.voice.playing() ? (b.voice.looping() ? 5u : 1u) : 0u);
    ret(c, kDsOk, 8);
}

// The write cursor, as CMcpxBuffer_GetCurrentPosition (0x180DE7) gives it:
// the play cursor and the larger of 32 frames' bytes (none for ADPCM, whose
// position moves a block at a time) and a block, in the loop (the whole
// buffer in this build) or the buffer.
uint32_t write_cursor(const Buffer& b, uint32_t play) {
    if (!b.voice.playing() || !b.bytes) return play;
    const audio::Format& f = b.voice.format();
    const uint32_t ahead = f.codec == audio::Format::Codec::XboxAdpcm ? f.block_bytes() : 32 * f.block_bytes();
    return (play + ahead) % b.bytes;
}

// HRESULT IDirectSoundBuffer_GetCurrentPosition(LPDIRECTSOUNDBUFFER, LPDWORD pdwPlayCursor, LPDWORD pdwWriteCursor)
void get_current_position(rt::Context& c) {
    Lock lock_(ds().m);
    catch_up();
    const Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_GetCurrentPosition");
    const uint32_t play = b.voice.position_bytes();
    if (arg(c, 1)) st(c, arg(c, 1), play);
    if (arg(c, 2)) st(c, arg(c, 2), write_cursor(b, play));
    ret(c, kDsOk, 12);
}

// HRESULT IDirectSoundBuffer_Lock(LPDIRECTSOUNDBUFFER, DWORD dwOffset, DWORD dwBytes,
//     LPVOID* ppvAudioPtr1, LPDWORD pdwAudioBytes1, LPVOID* ppvAudioPtr2, LPDWORD pdwAudioBytes2, DWORD dwFlags):
// the buffer's data is guest memory, so a lock is pointers into it, as this
// build's does it (0x17BA7B): DSBLOCK_FROMWRITECURSOR (1) takes the write
// cursor as the offset, DSBLOCK_ENTIREBUFFER (2) the buffer's size as the
// length; the first part runs to the buffer's end, the rest (if both of
// the second part's pointers are given) from its start.
void lock_buffer(rt::Context& c) {
    const char* fn = "IDirectSoundBuffer_Lock";
    Lock lock_(ds().m);
    catch_up();
    const Buffer& b = buffer(arg(c, 0), fn);
    const uint32_t flags = arg(c, 7);
    if (!b.bytes) unmodelled(fn, "locking a buffer without data");
    uint32_t offset = arg(c, 1);
    if (flags & 1) offset = write_cursor(b, b.voice.position_bytes());
    const uint32_t bytes = flags & 2 ? b.bytes : arg(c, 2);
    if (offset > b.bytes) unmodelled(fn, strf("an offset (%u) past the buffer's %u bytes", offset, b.bytes));
    const uint32_t first = std::min(bytes, b.bytes - offset);
    st(c, arg(c, 3), b.data + offset);
    st(c, arg(c, 4), first);
    if (arg(c, 5) && arg(c, 6)) {
        st(c, arg(c, 5), first < bytes ? b.data : 0);
        st(c, arg(c, 6), first < bytes ? bytes - first : 0);
    }
    ret(c, kDsOk, 32);
}

// HRESULT IDirectSoundBuffer_Unlock(LPDIRECTSOUNDBUFFER, LPVOID, DWORD, LPVOID, DWORD):
// nothing to do, as in the original (xor eax, eax): the mixer reads the
// memory as it plays.
void unlock_buffer(rt::Context& c) { ret(c, kDsOk, 20); }

// A 3D voice's setters (IDirectSoundBuffer_*, as CMcpxVoiceClient_Set3d*
// 0x17FF44 on): the fields into its block, its dirty flags, and a commit
// unless DS3D_DEFERRED (bit 0 of dwApply).
void set_3d(rt::Context& c, const char* fn, uint32_t offset, std::initializer_list<uint32_t> values, uint32_t dirty, uint32_t apply,
            uint32_t bytes) {
    const uint32_t a = arg(c, 0);
    uint32_t blk = 0;
    {
        Lock lock_(ds().m);
        blk = buffer(a, fn).block3d;
    }
    if (!blk) unmodelled(fn, "3D settings on a buffer made without DSBCAPS_CTRL3D (the original reads a null voice client)");
    for (uint32_t v : values) st(c, blk + offset, v), offset += 4;
    st(c, blk + kVoiceFlags, ld(c, blk + kVoiceFlags) | dirty);
    if (!(apply & 1)) commit_voice(c, a, blk, 0);
    ret(c, kDsOk, bytes);
}
// (LPDIRECTSOUNDBUFFER, FLOAT x, y, z, DWORD dwApply)
void set_position_3d(rt::Context& c) { set_3d(c, "IDirectSoundBuffer_SetPosition", 0x20, {arg(c, 1), arg(c, 2), arg(c, 3)}, 0xFF, arg(c, 4), 20); }
void set_velocity_3d(rt::Context& c) { set_3d(c, "IDirectSoundBuffer_SetVelocity", 0x2C, {arg(c, 1), arg(c, 2), arg(c, 3)}, 0x40, arg(c, 4), 20); }
void set_cone_orientation(rt::Context& c) {
    set_3d(c, "IDirectSoundBuffer_SetConeOrientation", 0x40, {arg(c, 1), arg(c, 2), arg(c, 3)}, 0x18, arg(c, 4), 20);
}
// (LPDIRECTSOUNDBUFFER, FLOAT or LONG, DWORD dwApply)
void set_min_distance(rt::Context& c) { set_3d(c, "IDirectSoundBuffer_SetMinDistance", 0x50, {arg(c, 1)}, 0x04, arg(c, 2), 12); }
void set_max_distance(rt::Context& c) { set_3d(c, "IDirectSoundBuffer_SetMaxDistance", 0x54, {arg(c, 1)}, 0x04, arg(c, 2), 12); }
void set_cone_outside_volume(rt::Context& c) {
    set_3d(c, "IDirectSoundBuffer_SetConeOutsideVolume", 0x4C, {arg(c, 1)}, 0x10, arg(c, 2), 12);
}
// (LPDIRECTSOUNDBUFFER, DWORD dwInsideConeAngle, DWORD dwOutsideConeAngle, DWORD dwApply)
void set_cone_angles(rt::Context& c) { set_3d(c, "IDirectSoundBuffer_SetConeAngles", 0x38, {arg(c, 1), arg(c, 2)}, 0x10, arg(c, 3), 16); }
// (LPDIRECTSOUNDBUFFER, LPCDSI3DL2BUFFER, DWORD dwApply): its 9 dwords at +0x5C
void set_i3dl2_source(rt::Context& c) {
    const uint32_t p = arg(c, 1);
    set_3d(c, "IDirectSoundBuffer_SetI3DL2Source", 0x5C,
           {ld(c, p), ld(c, p + 4), ld(c, p + 8), ld(c, p + 12), ld(c, p + 16), ld(c, p + 20), ld(c, p + 24), ld(c, p + 28), ld(c, p + 32)},
           0x80, arg(c, 2), 12);
}

struct DsFn {
    const char* name;
    uint32_t arg_bytes;
    HleFn fn;
    uint32_t dark_summit_address = 0;
};
// Every DirectSound function the game and Bink call (the C interface; the
// library's C++ methods behind it are reached only from the library).
constexpr DsFn kDs[] = {
    {"DirectSoundCreate", 12, direct_sound_create, 0x17EB21},
    {"IDirectSound_AddRef", 4, ds_add_ref, 0x17D352},
    {"IDirectSound_Release", 4, ds_release, 0x17D368},
    {"IDirectSound_DownloadEffectsImage", 20, download_effects_image, 0x17DDCB},
    {"DirectSoundUseFullHRTF", 0, use_full_hrtf, 0x17D399},
    {"DirectSoundDoWork", 0, do_work, 0x17E155},
    {"IDirectSound_SetDistanceFactor", 12, set_distance_factor},
    {"IDirectSound_SetDopplerFactor", 12, set_doppler_factor},
    {"IDirectSound_SetRolloffFactor", 12, set_rolloff_factor},
    {"IDirectSound_SetOrientation", 32, set_orientation},
    {"IDirectSound_SetPosition", 20, set_listener_position},
    {"IDirectSound_SetVelocity", 20, set_listener_velocity},
    {"IDirectSound_CommitDeferredSettings", 4, commit_deferred_settings, 0x17DF12},
    {"IDirectSound_CreateSoundBuffer", 16, create_sound_buffer, 0x17E9F1},
    {"IDirectSoundBuffer_Release", 4, buffer_release, 0x17D383},
    {"IDirectSoundBuffer_SetBufferData", 12, set_buffer_data, 0x17E6B7},
    {"IDirectSoundBuffer_SetVolume", 8, set_volume, 0x17DF2A},
    {"IDirectSoundBuffer_SetHeadroom", 8, set_headroom, 0x17DF46},
    {"IDirectSoundBuffer_SetMixBins", 8, set_mix_bins, 0x17E65F},
    {"IDirectSoundBuffer_SetMixBinVolumes_12", 12, set_mix_bin_volumes_12, 0x17DF62},
    {"IDirectSoundBuffer_SetFrequency", 8, set_frequency, 0x17E643},
    {"IDirectSoundBuffer_Play", 16, play, 0x17E67B},
    {"IDirectSoundBuffer_Stop", 4, stop, 0x17E69F},
    {"IDirectSoundBuffer_GetStatus", 8, get_status, 0x17E0AD},
    {"IDirectSoundBuffer_GetCurrentPosition", 12, get_current_position, 0x17E0C9},
    {"IDirectSoundBuffer_SetCurrentPosition", 8, set_current_position, 0x17E0E9},
    {"IDirectSoundBuffer_Lock", 32, lock_buffer, 0x17E105},
    {"IDirectSoundBuffer_Unlock", 20, unlock_buffer, 0x17D37E},
    {"IDirectSoundBuffer_SetPosition", 20, set_position_3d},
    {"IDirectSoundBuffer_SetVelocity", 20, set_velocity_3d},
    {"IDirectSoundBuffer_SetMinDistance", 12, set_min_distance},
    {"IDirectSoundBuffer_SetMaxDistance", 12, set_max_distance},
    {"IDirectSoundBuffer_SetConeAngles", 16, set_cone_angles},
    {"IDirectSoundBuffer_SetConeOrientation", 20, set_cone_orientation},
    {"IDirectSoundBuffer_SetConeOutsideVolume", 12, set_cone_outside_volume},
    {"IDirectSoundBuffer_SetI3DL2Source", 12, set_i3dl2_source},
};

}  // namespace

void set_output_volume(float volume) {
    Lock lock_(ds().m);
    ds().volume = std::clamp(volume, 0.0f, 1.0f);
}

// The game paused (the settings menu): the mix brought up to now, then
// nothing more until it resumes, when the audio clock takes up where it
// stopped, as if no time had passed.
void pause_audio(bool paused) {
    Lock lock_(ds().m);
    DirectSound& d = ds();
    if (paused == d.paused || !d.object) return;
    if (paused) {
        catch_up();
        d.paused_at = host::clock::now();
        d.paused = true;
    } else {
        d.epoch += host::clock::now() - d.paused_at;
        d.paused = false;
    }
}

void pump_audio(rt::Context&) {
    Lock lock_(ds().m);
    catch_up();
    // QILIN_AUDIO_STATS=1: the buffers playing, once a second.
    static const bool stats = std::getenv("QILIN_AUDIO_STATS") != nullptr;
    static auto last = std::chrono::steady_clock::now();
    if (stats && std::chrono::steady_clock::now() - last >= std::chrono::seconds(1)) {
        last = std::chrono::steady_clock::now();
        int playing = 0, three_d = 0;
        std::string list;
        for (auto& [addr, b] : ds().buffers) {
            if (!b->voice.playing()) continue;
            ++playing;
            if (b->block3d) ++three_d;
            list += strf(" %08X(%uch %uHz vol %d%s)", addr, b->voice.format().channels, b->voice.format().rate, b->voice.volume,
                         b->block3d ? " 3D" : "");
        }
        std::printf("qilin_run: audio: %d buffers playing, %d of them 3D;%s\n", playing, three_d, list.c_str());
    }
    // The sound log: for the first two minutes, every 10 s, what's playing,
    // how loud the mix was, and whether the device is taking it (frames
    // queued for it, the rate trim), in run.log.
    static const auto started = std::chrono::steady_clock::now();
    static auto logged = started;
    const auto now = std::chrono::steady_clock::now();
    if (now - started <= std::chrono::minutes(2) && now - logged >= std::chrono::seconds(10)) {
        logged = now;
        DirectSound& d = ds();
        int playing = 0;
        for (auto& [addr, b] : d.buffers)
            if (b->voice.playing()) ++playing;
        std::printf("qilin_run: sound at %.0f s: %d voices playing, %llu frames mixed, peak %.3f, %d frames queued for the device, trim %.4f\n",
                    std::chrono::duration<double>(now - started).count(), playing, (unsigned long long)d.mixed, double(d.peak),
                    d.out ? d.out->queued_frames() : -1, d.out ? double(d.out->trim()) : 0.0);
        std::fflush(stdout);
        d.peak = 0;
    }
}

void shutdown_dsound() { ds().stop(); }

static void init_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    ds().dump_path = dump_wav;
    ds().out = out;
    add_idle_hook(pump_audio);
}

void register_dark_summit_dsound(const std::string& dump_wav) {
    g_layout = &kDarkSummitLayout;
    init_dsound(dump_wav, nullptr);
    for (const DsFn& f : kDs)
        if (f.dark_summit_address) register_hle(f.dark_summit_address, f.name, f.fn);
}

void register_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kRoadRageLayout;
    init_dsound(dump_wav, out);
    // By name, at this build's addresses. A replacement whose argument size
    // differs from what this build's function pops would unbalance the
    // stack, so that stops here; one this build doesn't have (or
    // XbSymbolDatabase doesn't name) isn't registered, and a call to it
    // stops the runtime by name or address.
    for (const DsFn& f : kDs) {
        const XdkSymbol* s = xdk_symbol(f.name);
        if (!s) continue;
        const int pops = xdk_ret_bytes(f.name);
        if (pops >= 0 && uint32_t(pops) != f.arg_bytes) {
            std::fprintf(stderr, "qilin: DirectSound replacement %s pops %u argument bytes, this build's function %d\n", f.name, f.arg_bytes, pops);
            std::abort();
        }
        register_hle(s->address, f.name, f.fn);
    }
}

}  // namespace qilin::host
