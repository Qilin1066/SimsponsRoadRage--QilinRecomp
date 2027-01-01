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
#include <array>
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
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "audio.hpp"
#include "night_mode.hpp"
#include "audio_out.hpp"
#include "clock.hpp"
#include "crash_tag_team_racing_audio.hpp"
#include "crypto.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "host.hpp"
#include "road_rage_e3_build.hpp"
#include "scarface_audio.hpp"
#include "short_memory.hpp"
#include "strf.hpp"
#include "time.hpp"
#include "log.hpp"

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
constexpr uint32_t kDsInvalidParam = 0x80070057, kDsFxUnavailable = 0x88780032;
constexpr uint32_t kDsOutOfMemory = 0x8007000E;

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
struct SpatialLayout {
    uint32_t apu_pointer_offset, result_template, i3dl2_result_template;
    uint32_t calculate, hrtf_lookup, doppler_pitch;
};

struct DsLayout {
    uint32_t default_mix_bins, hrtf_function, full_hrtf, calculate_pitch;
    const SpatialLayout* spatial;
    bool ordered_mix_bins = false;
    bool zero_replacement_data = true;
    uint32_t internal_device_refs = 1;
};

constexpr SpatialLayout kRoadRageSpatial{0x0C, 0x183918, 0x183958, 0x17FBE4, 0x17E325, 0x17E3A4};
constexpr SpatialLayout kDarkSummitSpatial{0x08, 0x1859A8, 0x1859E8, 0x181C7C, 0x1803D1, 0x180450};
constexpr DsLayout kRoadRageLayout{0x183878, 0x1965F4, 0x1800CD, 0x18183E, &kRoadRageSpatial};
constexpr DsLayout kDarkSummitLayout{0x185908, 0x198684, 0x182165, 0x1838CC, &kDarkSummitSpatial};
constexpr DsLayout kHitAndRunLayout{hit_and_run::kAudioDefaultMixBins, 0, 0, hit_and_run::kAudioCalculatePitch, nullptr, true, false, 5};
constexpr DsLayout kHitAndRunUsaLayout{hit_and_run_usa::kAudioDefaultMixBins, 0, 0, hit_and_run_usa::kAudioCalculatePitch, nullptr, true, false, 5};
constexpr DsLayout kCrashLayout{crash_tag_team_racing::kAudioDefaultMixBins, 0, 0,
                                crash_tag_team_racing::kAudioCalculatePitch, nullptr, true, false, 5};
constexpr DsLayout kScarfaceLayout{scarface::kAudioDefaultMixBins, 0, 0, scarface::kAudioCalculatePitch, nullptr, true, false, 5};
// Road Rage's E3 2001 demo (XDK 3521): its objects are COM objects the game
// calls through their method tables, and its 3D sound is a pan between the
// front speakers without a head-related filter, worked out here (early_3d).
constexpr DsLayout kRoadRageE3Layout{0, 0, 0, 0, nullptr, false, true, 1};
const DsLayout* g_layout = &kRoadRageLayout;
bool early_layout() { return g_layout == &kRoadRageE3Layout; }
constexpr uint32_t kMixBins3d = 0x7C0;

// Hit & Run's 3D voices: DirectSound's templates and calculators at each
// release's addresses. The PAL release's block layouts and flags (kPal...
// below) are the USA/Japan release's too: its XDK 5455 has the same
// constructor, geometry and I3DL2 code.
struct HitAndRunSpatial {
    uint32_t mix_bins, source_geometry, source_i3dl2;
    uint32_t calculate_geometry, calculate, neutral_hrtf, hrtf_lookup, hrtf_dispatch;
    std::array<uint32_t, 10> full_hrtf;
};
constexpr HitAndRunSpatial kPalSpatial{
    hit_and_run::kAudioMixBins3d, hit_and_run::kAudioSourceGeometry, hit_and_run::kAudioSourceI3dl2,
    hit_and_run::kAudioCalculateGeometry, hit_and_run::kAudioCalculate3d, hit_and_run::kAudioNeutralHrtf,
    hit_and_run::kAudioHrtfLookup, hit_and_run::kAudioHrtfDispatch, hit_and_run::kAudioFullHrtf};
constexpr HitAndRunSpatial kUsaSpatial{
    hit_and_run_usa::kAudioMixBins3d, hit_and_run_usa::kAudioSourceGeometry, hit_and_run_usa::kAudioSourceI3dl2,
    hit_and_run_usa::kAudioCalculateGeometry, hit_and_run_usa::kAudioCalculate3d, hit_and_run_usa::kAudioNeutralHrtf,
    hit_and_run_usa::kAudioHrtfLookup, hit_and_run_usa::kAudioHrtfDispatch, hit_and_run_usa::kAudioFullHrtf};
const HitAndRunSpatial* g_hit_and_run_spatial = &kPalSpatial;
bool is_hit_and_run_layout() { return g_layout == &kHitAndRunLayout || g_layout == &kHitAndRunUsaLayout; }

// ---------------------------------------------------------------- objects
struct Buffer {
    uint32_t refs = 1;
    uint32_t flags = 0;
    audio::Voice voice;
    std::optional<bool> synchronized_loop;  // a pending Scarface start, holding its looping flag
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
    int32_t early_volume = 0;          // the alpha kit's settings: the volume and the rate,
    uint32_t early_rate = 0;           // from which a 3D voice's are worked out
};

struct DirectSound {
    std::mutex m;  // everything below; never held while guest code runs
    uint32_t object = 0, refs = 0;
    std::map<uint32_t, std::unique_ptr<Buffer>> buffers;  // by guest address
    std::vector<uint32_t> spare_objects;                  // guest slots for object headers, free
    std::vector<uint32_t> spare_3d;                       // guest slots for 3D voices' blocks, free
    std::vector<uint32_t> object_pages, spatial_pages;   // reservations behind the slot pools
    std::multimap<uint32_t, uint32_t> spare_memory;       // buffers' own memory, free: bytes -> address
    uint32_t apu = 0;  // the listener's block (CMcpxAPU's fields, see 3D)
    std::chrono::steady_clock::time_point epoch;
    platform::AudioOut* out = nullptr;  // the speakers, if there's a sound device
    uint64_t mixed = 0;  // output frames mixed so far
    std::unique_ptr<audio::WavWriter> wav;
    std::string dump_path;
    bool capture_started = false;
    uint8_t* mem = nullptr;  // guest RAM, for the mixer thread
    size_t mem_size = 0;
    bool over = false;       // stopped for good (stop): `mem` may be gone, and nothing is mixed any more
    audio::Bins bins;
    std::unique_ptr<audio::I3dl2Reverb> reverb;
    audio::I3dl2Params i3dl2_listener;
    std::optional<audio::I3dl2Params> pending_i3dl2_listener;
    audio::Limiter limiter;  // the stereo fold's
    std::vector<float> speakers, stereo;
    std::thread mixer;
    std::atomic<bool> quit{false};
    float volume = 1.0f;  // the settings' volume, on what goes to the device
    audio::NightMode night;  // before it, as far as night_mode asks (set_night_mode)
    bool night_mode = false;
    audio::OutputGain gain;  // what applies it, without a step
    bool mono = false;       // set_output_sides
    float balance = 0;
    float peak = 0;       // the mix's loudest sample since the sound log last looked
    bool paused = false;  // the settings menu is up: nothing mixed, the clock stopped
    std::chrono::steady_clock::time_point paused_at;
    std::condition_variable wake;
    void stop() {
        if (mixer.joinable()) {
            {
                std::lock_guard lock(m);
                quit = true;  // synchronize with the idle worker's wait predicate
            }
            wake.notify_all();
            mixer.join();
        }
        const std::lock_guard lock(m);  // (a guest thread may be in a call)
        over = true;
        if (wav && !wav->close()) qilin::log_error("qilin: %s: %s\n", dump_path.c_str(), wav->error().c_str());
        wav.reset();
        out = nullptr;
    }
    // After a stop, for another run in this process (register_dsound): the
    // device, its buffers and the guest memory they play from were the last
    // one's. Kept, they were mixed on from memory that had been freed. So was
    // what night mode held of its sound. The player's settings stay, and
    // DirectSoundCreate sets the rest (`mixed`, the limiter, the pause).
    void forget() {
        if (!over) return;
        object = refs = apu = 0;
        buffers.clear();
        spare_objects.clear();
        spare_3d.clear();
        object_pages.clear();
        spatial_pages.clear();
        spare_memory.clear();
        mem = nullptr, mem_size = 0;
        reverb.reset();
        pending_i3dl2_listener.reset();
        i3dl2_listener = {};
        night = {};
        gain = {};
        capture_started = false;
        quit = over = false;
    }
    ~DirectSound() { stop(); }
};
DirectSound& ds() {
    static DirectSound d;
    return d;
}
using Lock = std::unique_lock<std::mutex>;

void free_spare_samples(DirectSound& d) {
    for (const auto& entry : d.spare_memory) vm().release(entry.second);
    d.spare_memory.clear();
}

// Guest memory carved into slots from pages of contiguous memory, a freed
// slot used again (the lock held): 64-byte object headers, so the game and
// Bink hold real pointers, and 512-byte blocks for 3D voices.
uint32_t guest_slot(rt::Context& c, std::vector<uint32_t>& spare, std::vector<uint32_t>& pages, uint32_t bytes) {
    if (spare.empty()) {
        uint32_t page = contiguous(0x1000, 0, kPhysicalLimit - 1, 0x1000, 4, ds().spare_memory.empty());
        if (!page && !ds().spare_memory.empty()) {
            free_spare_samples(ds());
            page = contiguous(0x1000, 0, kPhysicalLimit - 1, 0x1000, 4);
        }
        if (!page) return 0;
        pages.push_back(page);
        for (uint32_t at = 0x1000; at >= bytes; at -= bytes) spare.push_back(page + at - bytes);
    }
    const uint32_t a = spare.back();
    spare.pop_back();
    std::memset(c.mem + a, 0, bytes);
    return a;
}
constexpr uint32_t kObjectBytes = 64, k3dBlockBytes = 0x200;

void free_guest_storage(DirectSound& d) {
    free_spare_samples(d);
    for (uint32_t page : d.object_pages) vm().release(page);
    for (uint32_t page : d.spatial_pages) vm().release(page);
    if (d.apu) vm().release(d.apu);
    d.spare_objects.clear();
    d.spare_3d.clear();
    d.object_pages.clear();
    d.spatial_pages.clear();
    d.object = d.apu = 0;
}

struct SampleStorage {
    uint32_t address = 0, capacity = 0;
};

SampleStorage allocate_samples(rt::Context& c, uint32_t bytes, bool clear) {
    if (!bytes || bytes > c.mem_size) return {};
    auto& spare = ds().spare_memory;
    SampleStorage storage;
    const auto pages = [](uint32_t size) { return (uint64_t(size) + VirtualMemory::kPage - 1) / VirtualMemory::kPage; };
    // Reuse spare capacity only within the same physical footprint: a tiny
    // sound must not keep an otherwise reclaimable movie allocation alive.
    if (const auto it = spare.lower_bound(bytes); it != spare.end() && pages(it->first) == pages(bytes)) {
        storage = {it->second, it->first};
        spare.erase(it);
    } else {
        storage = {contiguous(bytes, 0, 0xFFFFFFFFu, 0, 4, spare.empty()), bytes};
        if (!storage.address && !spare.empty()) {
            // Cached, unused buffers must not prevent a larger allocation.
            free_spare_samples(ds());
            storage.address = contiguous(bytes, 0, 0xFFFFFFFFu, 0, 4);
        }
    }
    if (!storage.address) return {};
    rt::check(mem(c), storage.address, bytes, 0);
    if (clear) {
        rt::traced(storage.address, bytes);
        std::memset(c.mem + storage.address, 0, bytes);
    }
    return storage;
}

Buffer& buffer(uint32_t a, const char* fn) {
    auto it = ds().buffers.find(a);
    if (it == ds().buffers.end()) unmodelled(fn, strf("a buffer the runtime didn't create (%08X)", a));
    return *it->second;
}

// The 3D voice a commit's calculator has just run for (the lock held), or
// null: that is guest code, run without the lock, and another of the game's
// threads may have released the buffer meanwhile (a sound ending on the
// streaming thread while the main one commits every voice). Its block may
// be another buffer's by then, too.
Buffer* committed_buffer(uint32_t a, uint32_t block) {
    const auto it = ds().buffers.find(a);
    return it == ds().buffers.end() || it->second->block3d != block ? nullptr : it->second.get();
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
int32_t calculate_pitch(rt::Context& c, uint32_t rate) {
    if (early_layout()) return audio::pitch_for_rate(std::max(rate, 1u));
    return int32_t(call_library(c, g_layout->calculate_pitch, 0, {rate}));
}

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
// reverb (its I3DL2 index is -1). Hit & Run installs a host reverb whose
// input is bin 10 and whose outputs join the front and rear speaker bins.
void mix_block(DirectSound& d, uint32_t n) {
    d.bins.clear(n);
    for (auto& [addr, b] : d.buffers) b->voice.mix(d.mem, d.mem_size, d.bins, n);
    for (uint32_t used = d.bins.used; used; used &= used - 1)
        audio::saturate(d.bins, uint32_t(std::countr_zero(used)), 1);  // the voice processor's 24-bit mix buffer (zeros stay as they are)
    static constexpr uint32_t kXtlkTo[4] = {audio::kFrontLeft, audio::kBackLeft, audio::kFrontRight, audio::kBackRight};
    // PAL's 3D table at 0x256544 lists the left pair before the right as
    // 6, 8, 7, 9, followed by the room send on bin 10.
    static constexpr uint32_t kPalXtlkTo[4] = {audio::kFrontLeft, audio::kFrontRight, audio::kBackLeft, audio::kBackRight};
    const auto& xtlk_to = is_hit_and_run_layout() ? kPalXtlkTo : kXtlkTo;
    for (uint32_t k = 0; k < 4; ++k) {
        const float* from = d.bins.bin(6 + k);
        float* to = d.bins.bin(xtlk_to[k]);
        for (uint32_t i = 0; i < n; ++i) to[i] += from[i];
    }
    if (d.reverb) d.reverb->process(d.bins);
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
        qilin::log_error("qilin: %s: %s; capture stopped, playback continues\n", d.dump_path.c_str(), d.wav->error().c_str());
        d.wav.reset();
    }
    for (float x : d.stereo) d.peak = std::max(d.peak, std::fabs(x));
    if (d.out && d.out->channels() == 6) {
        d.speakers.resize(size_t(n) * 6);
        for (uint32_t i = 0; i < n; ++i) {
            float* o = &d.speakers[size_t(i) * 6];
            o[0] = fl[i], o[1] = fr[i], o[2] = fc[i], o[3] = lfe[i], o[4] = bl[i], o[5] = br[i];
        }
        d.gain.sides(d.speakers.data(), d.stereo.data(), n, 6, d.mono, d.balance);
        d.night.process(d.speakers.data(), n, 6, d.night_mode);
        d.gain.process(d.speakers.data(), n, 6, d.volume);
        d.out->push(d.speakers.data(), n);
    } else if (d.out) {
        d.gain.sides(d.stereo.data(), d.stereo.data(), n, 2, d.mono, d.balance);
        d.night.process(d.stereo.data(), n, 2, d.night_mode);
        d.gain.process(d.stereo.data(), n, 2, d.volume);
        d.out->push(d.stereo.data(), n);
    }
}

// Brings the mix up to now (the lock held), in the APU's own steps of 32
// frames (0.67 ms): what a call changes is heard from the next one. Each of
// the game's calls mixed the frame or two since the last, a block at nearly
// the cost of 32 frames for every voice, on the game's own thread.
void catch_up() {
    DirectSound& d = ds();
    if (!d.object || d.over) return;
    uint64_t target = audio_now() & ~uint64_t(31);
    // The PC slept: the sound goes on from where it was. Mixing the hours it
    // was away held the lock, and with it the game, for minutes.
    if (const auto gap = std::chrono::duration<double>(double(target > d.mixed ? target - d.mixed : 0) / audio::kOutputRate);
        !host::clock::is_virtual() && time::slept(gap)) {
        d.epoch += std::chrono::duration_cast<std::chrono::steady_clock::duration>(gap);
        target = d.mixed;
        if (d.out) d.out->prime();
    }
    if (d.out && target > d.mixed) d.out->prepare_catch_up(target - d.mixed);
    while (d.mixed < target) {
        const uint32_t n = uint32_t(std::min<uint64_t>(target - d.mixed, 256));
        mix_block(d, n);
        d.mixed += n;
    }
}

// The mixer's own thread: it keeps the mix (and the device's queue) up to
// the clock between the game's DirectSound calls, ahead of ordinary threads
// (raise_mixer_priority says why).
void mixer_thread() {
    if (!platform::raise_mixer_priority()) qilin::log_out("qilin_run: sound: the mixer's thread stays at the usual priority\n");
    DirectSound& d = ds();
    Lock l(d.m);
    while (!d.quit) {
        if (!d.object) {
            d.wake.wait(l, [&] { return d.quit || d.object; });
            continue;
        }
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
    if (!f.rate) unmodelled(fn, "a format of 0 samples a second");
    if (tag == 1 && (bits == 8 || bits == 16)) {
        f.codec = audio::Format::Codec::Pcm;
        f.bits = bits;
    } else if (tag == 0x69) {
        f.codec = audio::Format::Codec::XboxAdpcm;
        f.bits = 4;
    } else {
        unmodelled(fn, strf("wave format tag %#x with %u bits", tag, bits));
    }
    // nBlockAlign 0 leaves the block to the format, as before.
    const uint32_t declared_alignment = ld16(c, wfx + 12);
    if (declared_alignment && declared_alignment != f.block_bytes())
        unmodelled(fn, strf("a block alignment of %u bytes", declared_alignment));
    return f;
}

// ---------------------------------------------------------------- mix bins
// The voice's mask as 0x17B60A makes it: a 3D voice's is always 0x7C0;
// otherwise the one given, or for 0 the default for its channel count.
uint32_t effective_mask(rt::Context& c, const Buffer& b, uint32_t mask) {
    if (early_layout()) return 0x3F;  // the six speakers (0x506470)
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

// The later SDK uses DSMIXBINS: a count and a pointer to ordered (bin, millibels) pairs.
std::vector<audio::MixBinVolume> mix_bin_pairs(rt::Context& c, uint32_t mix_bins, uint32_t max_pairs, const char* fn) {
    const uint32_t count = ld(c, mix_bins), pairs = ld(c, mix_bins + 4);
    if (count > max_pairs || (count && !pairs)) unmodelled(fn, strf("invalid DSMIXBINS count or array (%u, %08X)", count, pairs));
    std::vector<audio::MixBinVolume> result;
    result.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t bin = ld(c, pairs + 8 * i);
        if (bin >= audio::kMixBinCount) unmodelled(fn, strf("mix bin %u", bin));
        result.push_back({bin, int32_t(ld(c, pairs + 8 * i + 4))});
    }
    return result;
}

void set_buffer_mix_bin_list(rt::Context& c, Buffer& b, uint32_t mix_bins, const char* fn) {
    const bool spatial = (b.flags & 0x10) != 0;
    if (!mix_bins && spatial) mix_bins = g_hit_and_run_spatial->mix_bins;
    else if (!mix_bins)
        // CDirectSoundVoiceSettings selects the native non-spatial table by nChannels / 2.
        mix_bins = ld(c, g_layout->default_mix_bins + 4 * (b.voice.format().channels / 2));
    auto routes = mix_bin_pairs(c, mix_bins, 8, fn);
    std::array<int32_t, audio::kMixBinCount> volumes{};
    for (const auto& route : routes) volumes[route.bin] = route.volume;
    for (auto& route : routes) route.volume = volumes[route.bin];
    if (spatial && !routes.empty()) {
        constexpr std::array<uint32_t, 5> kSpatialRouteOrder{6, 8, 7, 9, 10};
        if (!std::equal(routes.begin(), routes.end(), kSpatialRouteOrder.begin(), kSpatialRouteOrder.end(),
                        [](const auto& route, uint32_t bin) { return route.bin == bin; }))
            unmodelled(fn, "a 3D buffer with custom mix-bin routing");
        // Map the PAL descriptor's room send to the mixer's filtered slot,
        // leaving the mixer's dry slot unbound.
        routes.insert(routes.begin() + 4, audio::MixBinVolume{audio::kMixBinCount, 0});
    }
    b.voice.mix_bins = std::move(routes);
    b.voice.mix_bins_explicit = true;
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
constexpr uint32_t kPalListener = 0x200, kPalListenerI3dl2 = 0x50;
constexpr uint32_t kPalSourceFlags = 0, kPalSourceI3dl2 = 0x7C, kPalResult = 0xA4;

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
bool make_3d(rt::Context& c, Buffer& b) {
    if (!(b.flags & 0x10)) return true;
    const uint32_t blk = guest_slot(c, ds().spare_3d, ds().spatial_pages, k3dBlockBytes);
    if (!blk) return false;
    b.block3d = blk;
    if (is_hit_and_run_layout()) {
        // The PAL constructor (0x24EE89) copies 18 geometry and nine I3DL2
        // dwords, then allocates a zeroed 0x38-byte calculator result.
        for (uint32_t k = 0; k < 18; ++k) st(c, blk + 8 + 4 * k, ld(c, g_hit_and_run_spatial->source_geometry + 4 * k));
        for (uint32_t k = 0; k < 9; ++k) st(c, blk + 0x80 + 4 * k, ld(c, g_hit_and_run_spatial->source_i3dl2 + 4 * k));
        st(c, blk + kPalSourceFlags, 0x07FF0000);
        st(c, blk + kPalSourceI3dl2, 0x007F0000);
        // The native voice constructor sets the surround and mute-at-max flags.
        st(c, blk + 0x58, (audio_surround() ? 1u : 0u) | ((b.flags & 0x20000) ? 4u : 0u));
        return true;
    }
    if (!early_layout()) st(c, blk + g_layout->spatial->apu_pointer_offset, ds().apu);
    st(c, blk + 0x38, 360), st(c, blk + 0x3C, 360);
    st(c, blk + 0x48, fbits(1.0f));
    st(c, blk + 0x50, fbits(1.0f));
    st(c, blk + 0x54, 0x4E6E6B28);  // 1e9
    st(c, blk + 0x7C, fbits(0.25f));
    st(c, blk + kVoiceFlags, 0xFF);
    if (early_layout()) return true;
    const SpatialLayout& layout = *g_layout->spatial;
    for (uint32_t k = 0; k < 16; ++k) st(c, blk + 0xE8 + 4 * k, ld(c, layout.result_template + 4 * k));
    for (uint32_t k = 0; k < 6; ++k) st(c, blk + 0x128 + 4 * k, ld(c, layout.i3dl2_result_template + 4 * k));
    return true;
}

// The pitch the voice processor gets: the settings' pitch plus a 3D
// voice's Doppler pitch, held to -0x7FFF..0x1FFF (0x17E6B3).
void apply_pitch(Buffer& b) { b.voice.pitch = std::clamp(b.pitch + (b.block3d ? b.doppler : 0), -0x7FFF, 0x1FFF); }

void hit_and_run_commit_voice(rt::Context& c, uint32_t a, uint32_t source) {
    constexpr const char* fn = "Commit3dSettings";
    if (ld(c, g_hit_and_run_spatial->hrtf_dispatch + 40) != 3) unmodelled(fn, "PAL 3D before DirectSoundUseFullHRTF");
    const uint32_t apu = ds().apu, listener = apu + kPalListener, result = source + kPalResult;
    // Adapt the common listener state to the PAL calculator's separate
    // geometry and I3DL2 records. Re-evaluate the listener for each source.
    st(c, listener, 0x3F);
    for (uint32_t k = 0; k < 15; ++k) st(c, listener + 8 + 4 * k, ld(c, apu + 0x148 + 4 * k));
    st(c, listener + kPalListenerI3dl2, 0xFFF);
    for (uint32_t k = 0; k < 12; ++k)
        st(c, listener + kPalListenerI3dl2 + 4 + 4 * k, ld(c, apu + 0x184 + 4 * k));
    call_library(c, g_hit_and_run_spatial->calculate_geometry, 0, {listener, source});
    call_library(c, g_hit_and_run_spatial->calculate, 0, {listener, source, listener + kPalListenerI3dl2, source + kPalSourceI3dl2, result});
    const bool filter_changed = (ld(c, result) & 0x40) != 0;
    st(c, source + kPalSourceFlags, 0);
    st(c, source + kPalSourceI3dl2, 0);
    st(c, result, 0);

    // Use the PAL HRTF lookup and the same neutral coefficient table the
    // voice hardware loader uses in DS3DMODE_DISABLE (0x2524FC).
    const bool disabled = ld(c, source + 0x40) == 2;
    const uint32_t azimuth = ld(c, result + 0x28), elevation = ld(c, result + 0x2C);
    uint32_t left = g_hit_and_run_spatial->neutral_hrtf, right = left;
    if (filter_changed && !disabled) {
        const uint32_t esp = c.esp;
        c.esp -= 8;
        const uint32_t out = c.esp;
        call_library(c, g_hit_and_run_spatial->hrtf_lookup, 0, {azimuth, elevation, audio_surround() ? 1u : 0u, out});
        left = ld(c, out), right = ld(c, out + 4);
        c.esp = esp;
    }
    uint8_t taps[2][31];
    for (uint32_t k = 0; k < 31; ++k) taps[0][k] = ld8(c, left + k), taps[1][k] = ld8(c, right + k);
    const int32_t itd = fval(azimuth) >= 0.0f ? int32_t(ld8(c, left + 31)) : -int32_t(ld8(c, right + 31));

    // CMcpxVoiceClient calculates the four ear gains and the effects send
    // with signed millibel arithmetic before adding the per-bin volumes.
    const auto i = [&](uint32_t off) { return int64_t(int32_t(ld(c, result + off))); };
    const auto clamp_mb = [](int64_t level) { return int32_t(std::clamp<int64_t>(level, -10000, 0)); };
    const int32_t base = clamp_mb(i(4) + i(8));
    const int32_t front = clamp_mb(base + i(0x1C) + i(0x14) + i(0x0C));
    const int32_t back = clamp_mb(base + i(0x1C) + i(0x10));
    const int32_t room = clamp_mb(base + i(0x20));
    const uint32_t fcb = (ld(c, result + 0x30) & 0xFFFF) | ld(c, result + 0x34) << 16;
    const int32_t doppler = int32_t(ld(c, result + 0x24));
    Lock lock_(ds().m);
    catch_up();
    Buffer* const found = committed_buffer(a, source);
    if (!found) return;
    Buffer& b = *found;
    audio::Voice3d& v = b.voice.three_d;
    if (!v.hrtf || filter_changed) {
        std::memcpy(v.taps, taps, sizeof taps);
        v.itd = itd;
        v.hrtf = true;
    }
    v.active = v.fcb_set = true;
    v.bin_offset[6] = v.bin_offset[7] = front;
    v.bin_offset[8] = v.bin_offset[9] = back;
    v.bin_offset[10] = room;
    v.fcb = fcb;
    b.doppler = doppler;
    apply_pitch(b);
}

// The alpha kit's voice volumes: the settings' volume on each speaker's own,
// held to -100..0 dB before the voice processor gets them (0x506470).
void early_speakers(Buffer& b) {
    b.voice.volume = 0;
    b.voice.mix_bins.clear();
    for (uint32_t bin = 0; bin < 6; ++bin) b.voice.mix_bins.push_back({bin, std::clamp(b.early_volume + b.slot[bin], -10000, 0)});
}

struct Vec3 {
    double x, y, z;
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    double length() const { return std::sqrt(dot(*this)); }
};

// A 3D voice of the alpha kit's: its level from the distance (0x504080) and
// the cone (0x503C80) with 5 dB of headroom (0x504E30), the pan from how far
// to the side of the listener it is (0x504CF0, 0x504F30, 0x5031F0), its rate
// from the Doppler shift (0x5047A0, 0x5049E0). The blocks are those above.
void early_3d(rt::Context& c, uint32_t a, uint32_t blk) {
    const auto f = [&](uint32_t at) { return double(fval(ld(c, at))); };
    const auto vec = [&](uint32_t at) { return Vec3{f(at), f(at + 4), f(at + 8)}; };
    const uint32_t apu = ds().apu, mode = ld(c, blk + 0x58);
    st(c, blk + kVoiceFlags, 0);
    const bool relative = mode == 1;  // DS3DMODE_HEADRELATIVE: already in the listener's space
    const Vec3 position = vec(blk + 0x20), offset = relative ? position : position - vec(apu + 0x148);
    const double side = relative ? offset.x : offset.dot(vec(apu + 0x1B8)), minimum = f(blk + 0x50), maximum = f(blk + 0x54);
    const double length = offset.length(), distance = std::min(length, maximum), rolloff = f(apu + 0x17C);

    double level = 1;
    if (distance > minimum && rolloff > 0) level = minimum / ((distance - minimum) * rolloff + minimum);
    // The cone. (The kit works out 2^x - 1 where it means 2^x, 0x503EE0:
    // outside the cone a sound isn't attenuated at all, by distance either.)
    const uint32_t inside = ld(c, blk + 0x38), outside = ld(c, blk + 0x3C);
    if (inside < 360 && length > 0) {
        const double facing = -offset.dot(vec(blk + 0x40)) / length;
        const double in = std::cos(inside * (3.14159265358979 / 360)), out = std::cos(outside * (3.14159265358979 / 360));
        const double quiet = int32_t(ld(c, blk + 0x4C)) / 600.0;
        if (!(facing > in)) level *= std::exp2(facing > out ? quiet * ((in - facing) / (in - out)) : quiet) - 1;
    }
    int32_t millibels = level > 0 ? int32_t(2000 * std::log10(level)) - 500 : 0;

    int32_t pan = 0;  // to the right positive
    if (length > 0) {
        const double at = side / (2 * length) + 0.5;
        if (at >= 0.5) pan = at < 1 ? -int32_t(3000 * std::log10(2 - 2 * at)) : 10000;
        else pan = at > 0 ? int32_t(3000 * std::log10(2 * at)) : -10000;
    }

    double shift = 0;  // how fast it goes away
    if (const double doppler = f(apu + 0x180); doppler > 0 && length > 0) {
        const Vec3 velocity = vec(blk + 0x2C);
        shift = offset.dot(relative ? velocity : velocity - vec(apu + 0x154)) / length * f(apu + 0x178) * 1000 * doppler;
        shift = std::clamp(shift, -179830.0, 179830.0);
        if (!std::isfinite(shift)) shift = 0;
    }

    Lock lock_(ds().m);
    catch_up();
    Buffer* const found = committed_buffer(a, blk);
    if (!found) return;
    Buffer& b = *found;
    const uint32_t rate = b.early_rate;
    const int32_t set = std::clamp(b.early_volume + b.slot[2], -10000, 0);
    if (mode == 2) millibels = pan = 0, shift = 0;                                  // DS3DMODE_DISABLE
    else if ((b.flags & 0x20000) && length >= maximum) millibels = -10000;       // DSBCAPS_MUTE3DATMAXDISTANCE
    millibels = std::clamp(millibels + set, -10000, 0);
    b.voice.volume = 0;
    b.voice.mix_bins = {{0, millibels - std::max(pan, 0)}, {1, millibels + std::min(pan, 0)}};
    b.pitch = audio::pitch_for_rate(std::max(uint32_t(359660.0 / (359660.0 + shift) * rate), 1u));
    b.doppler = 0;
    apply_pitch(b);
}

// Commits a 3D voice (CMcpxVoiceClient_Commit3dSettings_4 without the
// hardware): its dirty flags and the listener's, the calculator over them,
// then the voice programmed from the results. Guest code runs: not under
// the mixer's lock.
void commit_voice(rt::Context& c, uint32_t a, uint32_t blk, uint32_t listener_flags) {
    if (is_hit_and_run_layout()) return hit_and_run_commit_voice(c, a, blk);
    if (early_layout()) return early_3d(c, a, blk);
    const SpatialLayout& layout = *g_layout->spatial;
    const uint32_t flags = (ld(c, blk + kVoiceFlags) | listener_flags) & 0xFF;
    st(c, blk + kVoiceFlags, 0);
    call_library(c, layout.calculate, blk, {flags});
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
        call_library(c, layout.hrtf_lookup, blk, {azimuth, elevation, fold, out, out + 4});
        const uint32_t left = ld(c, out), right = ld(c, out + 4);
        c.esp = esp;
        for (uint32_t k = 0; k < 31; ++k) hrtf.taps[0][k] = ld8(c, left + k), hrtf.taps[1][k] = ld8(c, right + k);
        hrtf.itd = fval(azimuth) >= 0.0f ? int32_t(ld8(c, left + 31)) : -int32_t(ld8(c, right + 31));
    }
    const int32_t doppler = int32_t(call_library(c, layout.doppler_pitch, blk, {}));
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
    Buffer* const found = committed_buffer(a, blk);
    if (!found) return;
    Buffer& b = *found;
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

void commit_i3dl2_listener(DirectSound& d) {
    if (!d.pending_i3dl2_listener) return;
    catch_up();
    d.i3dl2_listener = *d.pending_i3dl2_listener;
    d.pending_i3dl2_listener.reset();
    d.reverb->set(d.i3dl2_listener);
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
        commit_i3dl2_listener(ds());
        for (const auto& [addr, b] : ds().buffers)
            if (b->block3d) voices.emplace_back(addr, b->block3d);
    }
    for (const auto& [a, blk] : voices) commit_voice(c, a, blk, flags);
}

// ---------------------------------------------------------------- DirectSound
// Buffers each retain one parent reference. The SDK's hidden buffers add
// one (older SDKs) or five (newer SDKs) to observable nonfinal counts.
uint32_t device_references(const DirectSound& d) {
    const uint32_t holds = d.refs + uint32_t(d.buffers.size());
    return holds ? holds + g_layout->internal_device_refs : 0;
}

void release_idle_device(DirectSound& d) {
    if (d.refs || !d.buffers.empty()) return;
    catch_up();
    free_guest_storage(d);
    d.reverb.reset();
    d.pending_i3dl2_listener.reset();
    d.i3dl2_listener = {};
    d.mem = nullptr;
    d.mem_size = 0;
    // The process mixer sleeps with no guest device. Its output and capture
    // remain available for a later DirectSoundCreate, without joining under m.
}

// HRESULT DirectSoundCreate(LPGUID, LPDIRECTSOUND*, LPUNKNOWN): the one
// device; a second create returns it with another reference, as on the
// Xbox (the game makes it, then Bink asks for it again).
void direct_sound_create(rt::Context& c) {
    Lock lock_(ds().m);
    DirectSound& d = ds();
    if (!d.object) {
        d.object = guest_slot(c, d.spare_objects, d.object_pages, kObjectBytes);
        d.apu = d.object ? contiguous(0x1000, 0, kPhysicalLimit - 1, 0x1000, 4) : 0;
        if (!d.apu) {
            free_guest_storage(d);
            return ret(c, kDsOutOfMemory, 12);
        }
        std::memset(c.mem + d.apu, 0, kApuBytes);
        make_listener(c, d.apu);
        d.epoch = host::clock::now();
        // The device opened seconds ago and its queue has run dry: the
        // cushion put back, so the first blocks don't arrive at an empty
        // queue and crackle while the slow trim rebuilds it.
        if (d.out) d.out->prime();
        d.mixed = 0;
        d.limiter = audio::Limiter{};
        d.paused = false;
        d.peak = 0;
        d.mem = c.mem, d.mem_size = c.mem_size;
        // With virtual time the mix is brought up to the clock only from the
        // game's own threads (pump_audio, the calls).
        if (!host::clock::is_virtual() && !d.over && !d.mixer.joinable()) {
            d.quit = false;
            d.mixer = needed_thread(mixer_thread);
        }
        if (!d.dump_path.empty() && !d.capture_started) {
            d.capture_started = true;
            d.wav = std::make_unique<audio::WavWriter>(d.dump_path);
            if (!d.wav->ok()) {
                qilin::log_error("qilin: %s: %s\n", d.dump_path.c_str(), d.wav->error().c_str());
                d.wav.reset();
            }
        }
        d.wake.notify_all();
        qilin::log_out("qilin_run: DirectSound: %u Hz software mix %s, to %s%s%s\n", audio::kOutputRate,
                    host::clock::is_virtual() ? "on guest threads" : "on its own thread",
                    d.out && d.out->channels() == 6 ? "5.1" : "stereo", d.wav ? ", written to " : "", d.wav ? d.dump_path.c_str() : "");
    }
    ++d.refs;
    if (early_layout()) st(c, d.object, road_rage_e3::kDirectSoundMethods);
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
    DirectSound& d = device(c, "IDirectSound_AddRef");
    ++d.refs;
    ret(c, device_references(d), 4);
}

void ds_release(rt::Context& c) {
    Lock lock_(ds().m);
    DirectSound& d = device(c, "IDirectSound_Release");
    if (d.refs == 0) unmodelled("IDirectSound_Release", "releasing the device more often than it was made");
    --d.refs;
    release_idle_device(d);
    ret(c, device_references(d), 4);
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
    qilin::log_out("qilin_run: DirectSound: effects image of %u bytes (no reverb, crosstalk canceller at effect %d), not run\n", size,
                loc ? int32_t(ld(c, loc + 4)) : -1);
    ret(c, kDsOk, 20);
}

void download_i3dl2_effects_image(rt::Context& c, uint32_t expected_size, const std::array<uint8_t, 20>& expected_sha1,
                                  const char* image_name) {
    constexpr const char* fn = "IDirectSound_DownloadEffectsImage";
    const uint32_t image = arg(c, 1), size = arg(c, 2), loc = arg(c, 3), desc_out = arg(c, 4);
    Lock lock_(ds().m);
    DirectSound& d = device(c, fn);
    if (!image || uint64_t(image) + size > c.mem_size || (loc && uint64_t(loc) + 8 > c.mem_size) ||
        (desc_out && uint64_t(desc_out) + 4 > c.mem_size))
        return ret(c, kDsInvalidParam, 20);
    if (size != expected_size || !loc || ld(c, loc) != 0 || ld(c, loc + 4) != 1)
        unmodelled(fn, strf("an effects image other than %s with slots 0 and 1", image_name));
    Sha1 hash;
    hash.update(c.mem + image, size);
    if (hash.final() != expected_sha1) unmodelled(fn, strf("an effects image other than %s", image_name));

    catch_up();
    d.reverb = std::make_unique<audio::I3dl2Reverb>();
    d.reverb->set(d.i3dl2_listener);
    // The callers discard the local descriptor. The host mixer owns the reverb state.
    if (desc_out) st(c, desc_out, 0);
    qilin::log_out("qilin_run: DirectSound: %s uses native I3DL2 reverb (effect 0)\n", image_name);
    ret(c, kDsOk, 20);
}

void hit_and_run_download_effects_image(rt::Context& c) {
    constexpr std::array<uint8_t, 20> kImageSha1 = {
        0x0C, 0xC5, 0x21, 0x63, 0xBE, 0x81, 0x39, 0x75, 0x75, 0xEC,
        0x9D, 0xFB, 0x49, 0xA9, 0x52, 0x86, 0xE2, 0x1A, 0xD7, 0x68,
    };
    download_i3dl2_effects_image(c, 23512, kImageSha1, "rsdeffects.bin");
}

// Crash Tag Team Racing and Scarface ship the same DSP binary in img.
void download_radical_effects_image(rt::Context& c) {
    constexpr std::array<uint8_t, 20> kImageSha1 = {
        0xD8, 0x87, 0x6F, 0xE8, 0x05, 0xAE, 0xCC, 0x6D, 0x6E, 0x7B,
        0xCF, 0xBD, 0x71, 0x68, 0x75, 0xBB, 0xD9, 0x3E, 0xFA, 0x29,
    };
    download_i3dl2_effects_image(c, 23528, kImageSha1, "img\\dspimage.bin");
}

// IDirectSound_SetI3DL2Listener copies DSI3DL2LISTENER and applies it unless deferred.
void set_i3dl2_listener(rt::Context& c) {
    const uint32_t p = arg(c, 1), apply = arg(c, 2);
    {
        Lock lock_(ds().m);
        DirectSound& d = device(c, "IDirectSound_SetI3DL2Listener");
        if (!d.reverb) return ret(c, kDsFxUnavailable, 12);
        if (!p || uint64_t(p) + 48 > c.mem_size) return ret(c, kDsInvalidParam, 12);
        const audio::I3dl2Params params{
            int32_t(ld(c, p)), int32_t(ld(c, p + 4)),
            fval(ld(c, p + 8)), fval(ld(c, p + 12)), fval(ld(c, p + 16)),
            int32_t(ld(c, p + 20)), fval(ld(c, p + 24)), int32_t(ld(c, p + 28)),
            fval(ld(c, p + 32)), fval(ld(c, p + 36)), fval(ld(c, p + 40)), fval(ld(c, p + 44)),
        };
        for (float v : {params.room_rolloff, params.decay_time, params.decay_hf_ratio, params.reflections_delay,
                        params.reverb_delay, params.diffusion, params.density, params.hf_reference})
            if (!std::isfinite(v)) return ret(c, kDsInvalidParam, 12);
        if (params.hf_reference <= 0) return ret(c, kDsInvalidParam, 12);
        d.pending_i3dl2_listener = params;
        for (uint32_t k = 0; k < 12; ++k) st(c, d.apu + 0x184 + 4 * k, ld(c, p + 4 * k));
    }
    if (!(apply & 1)) commit_all(c);
    ret(c, kDsOk, 12);
}

// DirectSoundUseFullHRTF (0x24D2C8), as the PAL dispatch initializer at 0x2502F5.
void hit_and_run_use_full_hrtf(rt::Context& c) {
    const uint32_t dispatch = g_hit_and_run_spatial->hrtf_dispatch;
    const auto& full = g_hit_and_run_spatial->full_hrtf;
    for (uint32_t i = 0; i < full.size(); ++i) st(c, dispatch + 4 * i, full[i]);
    st(c, dispatch + 4 * uint32_t(full.size()), 3);  // the HRTF mode following the function pointers
    ret(c, c.eax, 0);
}

void crash_use_full_hrtf(rt::Context& c) {
    call_library(c, crash_tag_team_racing::kAudioInitFullHrtf, 0, {});
    ret(c, c.eax, 0);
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
    const uint32_t flags = ld(c, desc + 4), bytes = ld(c, desc + 8), wfx = ld(c, desc + 12);
    const uint32_t mask = early_layout() ? 0 : ld(c, desc + 16);  // (the alpha kit's never reads one)
    const bool pal = is_hit_and_run_layout();
    if (flags & (g_layout->ordered_mix_bins ? 0x382000 : 0x82000))
        unmodelled(fn, strf("a submix or effects-input buffer (flags %#x)", flags));
    if ((flags & 0x10) && !pal && !early_layout() && !g_layout->spatial) unmodelled(fn, "a title-specific 3D buffer");
    if (!wfx) unmodelled(fn, "a buffer without a format");
    const audio::Format format = read_format(c, wfx, fn);
    if ((pal || early_layout() || g_layout == &kDarkSummitLayout) && (flags & 0x10) && format.channels != 1)
        unmodelled(fn, "a 3D buffer with more than one channel");
    const int32_t pitch = calculate_pitch(c, ld(c, wfx + 4));  // guest code: before the lock
    Lock lock_(ds().m);
    device(c, fn);
    auto b = std::make_unique<Buffer>();
    b->flags = flags;
    b->voice.set_format(format);
    b->pitch = pitch;
    apply_pitch(*b);
    b->voice.headroom = (flags & 0x10) || early_layout() ? 0 : 600;
    b->early_rate = format.rate;
    if (g_layout->ordered_mix_bins) set_buffer_mix_bin_list(c, *b, mask, fn);
    else {
        b->mask = effective_mask(c, *b, mask);
        make_bins(*b, fn);
    }
    if (bytes) {
        // A buffer with its own memory: DirectSound allocates it (silence),
        // and Lock hands out pointers into it.
        const SampleStorage storage = allocate_samples(c, bytes, true);
        if (!storage.address) {
            st(c, out, 0);
            return ret(c, kDsOutOfMemory, 16);
        }
        b->own = storage.address, b->own_bytes = storage.capacity;
        b->data = storage.address, b->bytes = bytes;
        b->voice.set_data(storage.address, bytes);
    }
    const size_t spatial_checkpoint = ds().spatial_pages.size();
    const bool spatial_ready = make_3d(c, *b);
    const uint32_t obj = spatial_ready ? guest_slot(c, ds().spare_objects, ds().object_pages, kObjectBytes) : 0;
    if (!obj) {
        if (b->block3d) ds().spare_3d.push_back(b->block3d);
        // Failed construction must not hold RAM needed by the next request.
        // Recycle existing slots, but roll back pages allocated by this call.
        while (ds().spatial_pages.size() > spatial_checkpoint) {
            const uint32_t page = ds().spatial_pages.back();
            std::erase_if(ds().spare_3d, [page](uint32_t slot) { return slot >= page && slot < page + 0x1000; });
            ds().spatial_pages.pop_back();
            vm().release(page);
        }
        if (b->own) vm().release(b->own);
        st(c, out, 0);
        return ret(c, kDsOutOfMemory, 16);
    }
    if (early_layout()) st(c, obj, road_rage_e3::kSoundBufferMethods);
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
        release_idle_device(ds());
    }
    ret(c, refs, 4);
}

void buffer_add_ref(rt::Context& c) {
    Lock lock_(ds().m);
    Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_AddRef");
    ret(c, ++b.refs, 4);
}

// HRESULT IDirectSoundBuffer_SetBufferData(LPDIRECTSOUNDBUFFER, LPVOID pvBufferData, DWORD dwBufferBytes):
// the same data again changes nothing (0x17C3F5); new data stops the voice
// and plays from its start, the loop the whole of it (0x17C31B).
void set_buffer_data(rt::Context& c) {
    const char* fn = "IDirectSoundBuffer_SetBufferData";
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), fn);
    uint32_t data = arg(c, 1);
    const uint32_t bytes = arg(c, 2);
    if (data != b.data || bytes != b.bytes) {
        b.voice.stop();
        b.synchronized_loop.reset();
        if (b.own) {
            vm().release(b.own);
            b.own = b.own_bytes = 0;
        }
        if (!data && bytes) {
            // Older DSOUND zero-fills replacement data; later SDKs request
            // uninitialized storage. Both record the requested size on failure.
            const SampleStorage storage = allocate_samples(c, bytes, g_layout->zero_replacement_data);
            data = storage.address;
            b.own = storage.address, b.own_bytes = storage.capacity;
            if (!data) {
                b.data = 0, b.bytes = bytes;
                b.voice.set_data(0, 0);
                return ret(c, kDsOutOfMemory, 12);
            }
        }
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
BUFFER_SETTER(set_mix_bin_list, 8, set_buffer_mix_bin_list(c, b, arg(c, 1), "IDirectSoundBuffer_SetMixBins"))
BUFFER_SETTER(set_mix_bin_volume_list, 8, {
    constexpr const char* fn = "IDirectSoundBuffer_SetMixBinVolumes";
    const uint32_t pairs = arg(c, 1);
    if (!pairs) return ret(c, kDsInvalidParam, 8);
    for (const auto& pair : mix_bin_pairs(c, pairs, audio::kMixBinCount, fn))
        for (auto& route : b.voice.mix_bins)
            if (route.bin == pair.bin) route.volume = pair.volume;
})
BUFFER_SETTER(set_current_position, 8, b.voice.set_position(arg(c, 1)))
BUFFER_SETTER(stop, 4, b.synchronized_loop.reset(); b.voice.stop())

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
    const uint32_t a = arg(c, 0);
    const bool pal = is_hit_and_run_layout();
    if (pal || early_layout() || g_layout == &kDarkSummitLayout) {
        uint32_t block;
        {
            Lock lock_(ds().m);
            block = buffer(a, "IDirectSoundBuffer_Play").block3d;
        }
        // The original voice commits the initial spatial parameters before playback.
        if (block && (ld(c, block + (pal ? kPalSourceFlags : kVoiceFlags)) || (pal && ld(c, block + kPalSourceI3dl2))))
            commit_voice(c, a, block, 0);
    }
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(a, "IDirectSoundBuffer_Play");
    const uint32_t flags = arg(c, 3);
    if (g_layout->ordered_mix_bins) {
        const uint32_t supported = 7u;  // all three newer XDKs support synchronized arming
        if (flags & ~supported) unmodelled("IDirectSoundBuffer_Play", strf("play flags %#x", flags));
        // The 0x4 flag arms an inactive voice. Once armed, further Play calls
        // update its looping state and it still waits for SynchronizePlayback.
        const bool arm = (flags & 4) && !b.voice.playing() && !b.synchronized_loop;
        if (arm) {
            const auto slots = [](const Buffer& voice) { return (uint32_t(voice.voice.format().channels) + 1) / 2; };
            uint32_t pending_slots = slots(b);
            for (const auto& [address, other] : ds().buffers)
                if (other->synchronized_loop) pending_slots += slots(*other);
            if (pending_slots > 29) return ret(c, kDsFxUnavailable, 16);  // Xbox APU's queued voice limit
        }
        if (flags & 2) b.voice.set_position(0);
        if (arm || b.synchronized_loop) {
            b.synchronized_loop = (flags & 1) != 0;
            return ret(c, kDsOk, 16);
        }
    }
    b.voice.play((flags & 1) != 0);
    ret(c, kDsOk, 16);
}

void synchronize_playback(rt::Context& c) {
    Lock lock_(ds().m);
    DirectSound& d = device(c, "IDirectSound_SynchronizePlayback");
    catch_up();
    for (const auto& [address, b] : d.buffers) {
        if (!b->synchronized_loop) continue;
        b->voice.play(*b->synchronized_loop);
        b->synchronized_loop.reset();
    }
    ret(c, kDsOk, 4);
}

// HRESULT IDirectSoundBuffer_GetStatus(LPDIRECTSOUNDBUFFER, LPDWORD pdwStatus):
// DSBSTATUS_PLAYING (1), with DSBSTATUS_LOOPING (4) when looping (0x180D9C).
void get_status(rt::Context& c) {
    Lock lock_(ds().m);
    catch_up();
    Buffer& b = buffer(arg(c, 0), "IDirectSoundBuffer_GetStatus");
    // The newer XDKs report PAUSED (2) while armed and preserve LOOPING (4).
    const uint32_t status = b.synchronized_loop ? (*b.synchronized_loop ? 6u : 2u)
                                               : (b.voice.playing() ? (b.voice.looping() ? 5u : 1u) : 0u);
    st(c, arg(c, 1), status);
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
            uint32_t bytes, uint32_t dirty_offset = kVoiceFlags) {
    const uint32_t a = arg(c, 0);
    uint32_t blk = 0;
    {
        Lock lock_(ds().m);
        blk = buffer(a, fn).block3d;
    }
    if (!blk) unmodelled(fn, "3D settings on a buffer made without DSBCAPS_CTRL3D (the original reads a null voice client)");
    for (uint32_t v : values) st(c, blk + offset, v), offset += 4;
    st(c, blk + dirty_offset, ld(c, blk + dirty_offset) | dirty);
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

void hit_and_run_set_buffer_3d(rt::Context& c) {
    constexpr const char* fn = "IDirectSoundBuffer_SetAllParameters";
    const uint32_t a = arg(c, 0), params = arg(c, 1), apply = arg(c, 2);
    if (!params || uint64_t(params) + 0x4C > c.mem_size) return ret(c, kDsInvalidParam, 12);
    const uint32_t block = [&] {
        Lock lock_(ds().m);
        return buffer(a, fn).block3d;
    }();
    if (!block) unmodelled(fn, "3D parameters on a buffer without DSBCAPS_CTRL3D");
    for (uint32_t offset = 4; offset < 0x4C; offset += 4) st(c, block + offset + 4, ld(c, params + offset));
    st(c, block + kPalSourceFlags, ld(c, block + kPalSourceFlags) | 0xFFFF0000);
    if (!(apply & 1)) commit_voice(c, a, block, 0);
    ret(c, kDsOk, 12);
}

void hit_and_run_set_buffer_3d_position(rt::Context& c) {
    set_3d(c, "IDirectSoundBuffer_SetPosition", 8, {arg(c, 1), arg(c, 2), arg(c, 3)},
           0x00010000, arg(c, 4), 20, kPalSourceFlags);
}

void hit_and_run_set_rolloff_curve(rt::Context& c) {
    constexpr const char* fn = "IDirectSoundBuffer_SetRolloffCurve";
    const uint32_t points = arg(c, 1), count = arg(c, 2);
    if ((count && !points) || uint64_t(points) + uint64_t(count) * 4 > c.mem_size)
        return ret(c, kDsInvalidParam, 16);
    set_3d(c, fn, 0x50, {points, count}, 0x01000000, arg(c, 3), 16, kPalSourceFlags);
}

void hit_and_run_set_i3dl2_source(rt::Context& c) {
    const uint32_t p = arg(c, 1);
    if (!p || uint64_t(p) + 36 > c.mem_size) return ret(c, kDsInvalidParam, 12);
    set_3d(c, "IDirectSoundBuffer_SetI3DL2Source", 0x80,
           {ld(c, p), ld(c, p + 4), ld(c, p + 8), ld(c, p + 12), ld(c, p + 16), ld(c, p + 20), ld(c, p + 24), ld(c, p + 28), ld(c, p + 32)},
           0x007F0000, arg(c, 2), 12, kPalSourceI3dl2);
}

// The alpha kit's own (XDK 3521).
void early_commit(rt::Context& c, uint32_t a) {
    uint32_t block;
    {
        Lock lock_(ds().m);
        catch_up();
        Buffer& b = buffer(a, "IDirectSoundBuffer");
        block = b.block3d;
        if (!block) {
            b.pitch = audio::pitch_for_rate(std::max(b.early_rate, 1u));
            apply_pitch(b);
            early_speakers(b);
        }
    }
    if (block) early_3d(c, a, block);
}
// (LPDIRECTSOUNDBUFFER, DWORD): 0 the format's own
void early_set_frequency(rt::Context& c) {
    const uint32_t a = arg(c, 0);
    {
        Lock lock_(ds().m);
        Buffer& b = buffer(a, "IDirectSoundBuffer_SetFrequency");
        b.early_rate = arg(c, 1) ? arg(c, 1) : b.voice.format().rate;
    }
    early_commit(c, a);
    ret(c, kDsOk, 8);
}
void early_set_volume(rt::Context& c) {
    const uint32_t a = arg(c, 0);
    {
        Lock lock_(ds().m);
        buffer(a, "IDirectSoundBuffer_SetVolume").early_volume = std::clamp(int32_t(arg(c, 1)), -20000, 20000);
    }
    early_commit(c, a);
    ret(c, kDsOk, 8);
}
// (LPDIRECTSOUNDBUFFER, {DWORD dwMixBinMask; LONG a volume for each of the
// six speakers}): a speaker the mask leaves out is silent (0x506470).
void early_set_mix_bin_volumes(rt::Context& c) {
    const uint32_t a = arg(c, 0), volumes = arg(c, 1);
    {
        Lock lock_(ds().m);
        Buffer& b = buffer(a, "IDirectSoundBuffer_SetMixBinVolumes");
        for (uint32_t bin = 0; bin < 6; ++bin)
            b.slot[bin] = ld(c, volumes) >> bin & 1 ? std::clamp(int32_t(ld(c, volumes + 4 + 4 * bin)), -10000, 10000) : -10000;
    }
    early_commit(c, a);
    ret(c, kDsOk, 8);
}
// One function for two methods, which the linker found alike: the listener's
// SetRolloffFactor and a buffer's SetMinDistance.
void early_rolloff_or_min_distance(rt::Context& c) {
    bool listener;
    {
        Lock lock_(ds().m);
        listener = ds().object && arg(c, 0) == ds().object;
    }
    listener ? set_rolloff_factor(c) : set_min_distance(c);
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
    {"IDirectSound_SetDistanceFactor", 12, set_distance_factor, 0x17DDF2},
    {"IDirectSound_SetDopplerFactor", 12, set_doppler_factor, 0x17DE16},
    {"IDirectSound_SetRolloffFactor", 12, set_rolloff_factor, 0x17DEB9},
    {"IDirectSound_SetOrientation", 32, set_orientation, 0x17DE3A},
    {"IDirectSound_SetPosition", 20, set_listener_position, 0x17DE84},
    {"IDirectSound_SetVelocity", 20, set_listener_velocity, 0x17DEDD},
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
    {"IDirectSoundBuffer_SetPosition", 20, set_position_3d, 0x17E043},
    {"IDirectSoundBuffer_SetVelocity", 20, set_velocity_3d, 0x17E078},
    {"IDirectSoundBuffer_SetMinDistance", 12, set_min_distance, 0x17E01F},
    {"IDirectSoundBuffer_SetMaxDistance", 12, set_max_distance, 0x17DFFB},
    {"IDirectSoundBuffer_SetConeAngles", 16, set_cone_angles, 0x17DF82},
    {"IDirectSoundBuffer_SetConeOrientation", 20, set_cone_orientation, 0x17DFA6},
    {"IDirectSoundBuffer_SetConeOutsideVolume", 12, set_cone_outside_volume, 0x17DFDB},
    {"IDirectSoundBuffer_SetI3DL2Source", 12, set_i3dl2_source, 0x17E135},
};

}  // namespace

void set_output_volume(float volume) {
    Lock lock_(ds().m);
    ds().volume = std::clamp(volume, 0.0f, 1.0f);
}

void set_output_sides(bool mono, float balance) {
    Lock lock_(ds().m);
    ds().mono = mono, ds().balance = std::clamp(balance, -1.0f, 1.0f);
}

void set_night_mode(bool on) {
    Lock lock_(ds().m);
    ds().night_mode = on;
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
        if (d.out)  // down to silence, not cut off (a tail of the layout playing: it may have changed since)
            if (const std::vector<float>& tail = d.gain.stop(); tail.size() == size_t(audio::OutputGain::kRamp) * d.out->channels())
                d.out->push(tail.data(), audio::OutputGain::kRamp);
    } else {
        d.epoch += host::clock::now() - d.paused_at;
        d.paused = false;
        if (d.out) d.out->prime();
    }
}

// The sound's device or layout changed in the settings menu: opened again at
// once (under the mixer's lock: a block is mixed whole for one layout). They
// took effect only at the next start.
// The game's 3D calculator follows (the lock held): it silences the back
// speakers for stereo, and the setting was read only as the sound started, so
// 5.1 chosen in the menu had no 3D sound behind the player until a restart.
static void speakers_changed() {
    DirectSound& d = ds();
    const bool surround = d.out->channels() == 6;
    if (surround == audio_surround()) return;
    set_audio_surround(surround);
    if (!d.mem) return;  // (no device yet: make_listener reads the setting)
    const rt::Mem guest{d.mem, d.mem_size};
    rt::st32(guest, d.apu + kApuSpeakerBlock + 8, surround ? 0x00010002u : 0u, 0);
    for (const auto& [addr, b] : d.buffers) {
        if (!b->block3d) continue;
        if (is_hit_and_run_layout()) {
            const uint32_t flags = rt::ld32(guest, b->block3d + 0x58, 0);
            rt::st32(guest, b->block3d + 0x58, (flags & ~1u) | (surround ? 1u : 0u), 0);
        } else {
            rt::st32(guest, b->block3d + kVoiceFlags, 0xFF, 0);  // worked out anew at the next commit
        }
    }
}
void set_audio_device(const std::string& device) {
    Lock lock_(ds().m);
    if (!ds().out) return;
    ds().out->select_device(device);
    speakers_changed();
}
void set_audio_channels(uint32_t channels) {
    Lock lock_(ds().m);
    if (!ds().out) return;
    ds().out->select_channels(channels);
    speakers_changed();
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
        qilin::log_out("qilin_run: audio: %d buffers playing, %d of them 3D;%s\n", playing, three_d, list.c_str());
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
        qilin::log_out("qilin_run: sound at %.0f s: %d voices playing, %llu frames mixed, peak %.3f; the device: %llu frames taken, "
                    "%llu dropped, %d queued, trim %.4f\n",
                    std::chrono::duration<double>(now - started).count(), playing, (unsigned long long)d.mixed, double(d.peak),
                    (unsigned long long)(d.out ? d.out->pushed() : 0), (unsigned long long)(d.out ? d.out->dropped() : 0),
                    d.out ? d.out->queued_frames() : -1, d.out ? double(d.out->trim()) : 0.0);
        std::fflush(stdout);
        d.peak = 0;
    }
}

void shutdown_dsound() { ds().stop(); }

static void init_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    {
        Lock lock_(ds().m);
        ds().forget();
        ds().dump_path = dump_wav;
        ds().out = out;
    }
    add_idle_hook(pump_audio);
}

void register_road_rage_e3_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kRoadRageE3Layout;
    init_dsound(dump_wav, out);
    register_hle(road_rage_e3::kDirectSoundCreate, "DirectSoundCreate", direct_sound_create);
    // The methods, where the two tables have them (kDirectSoundMethods, kSoundBufferMethods).
    register_hle(0x4FDDF0, "IDirectSound_AddRef", ds_add_ref);
    register_hle(0x4FDE30, "IDirectSound_Release", ds_release);
    register_hle(0x4FE0F0, "IDirectSound_CreateSoundBuffer", create_sound_buffer);
    register_hle(0x4FDC70, "IDirectSound_SetDistanceFactor", set_distance_factor);
    register_hle(0x4FDC90, "IDirectSound_SetDopplerFactor", set_doppler_factor);
    register_hle(0x4FDCB0, "IDirectSound_SetOrientation", set_orientation);
    register_hle(0x4FDCE0, "IDirectSound_SetPosition", set_listener_position);
    register_hle(0x4FF650, "IDirectSound_SetRolloffFactor or IDirectSoundBuffer_SetMinDistance", early_rolloff_or_min_distance);
    register_hle(0x4FDD10, "IDirectSound_SetVelocity", set_listener_velocity);
    register_hle(0x4FDD40, "IDirectSound_CommitDeferredSettings", commit_deferred_settings);
    register_hle(0x500390, "IDirectSoundBuffer_AddRef", buffer_add_ref);
    register_hle(0x4FF740, "IDirectSoundBuffer_Release", buffer_release);
    register_hle(0x4FFAD0, "IDirectSoundBuffer_Play", play);
    register_hle(0x4FFBD0, "IDirectSoundBuffer_Stop", stop);
    register_hle(0x4FF5C0, "IDirectSoundBuffer_GetStatus", get_status);
    register_hle(0x4FFD90, "IDirectSoundBuffer_GetCurrentPosition", get_current_position);
    register_hle(0x4FFEC0, "IDirectSoundBuffer_SetCurrentPosition", set_current_position);
    register_hle(0x4FF9B0, "IDirectSoundBuffer_SetBufferData", set_buffer_data);
    register_hle(0x4FFDE0, "IDirectSoundBuffer_Lock", lock_buffer);
    register_hle(0x500230, "IDirectSoundBuffer_SetFrequency", early_set_frequency);
    register_hle(0x4FF5E0, "IDirectSoundBuffer_SetVolume", early_set_volume);
    register_hle(0x500250, "IDirectSoundBuffer_SetMixBinVolumes", early_set_mix_bin_volumes);
    register_hle(0x4FF600, "IDirectSoundBuffer_SetConeAngles", set_cone_angles);
    register_hle(0x4FF620, "IDirectSoundBuffer_SetConeOrientation", set_cone_orientation);
    register_hle(0x500270, "IDirectSoundBuffer_SetConeOutsideVolume", set_cone_outside_volume);
    register_hle(0x500290, "IDirectSoundBuffer_SetMaxDistance", set_max_distance);
    register_hle(0x5002D0, "IDirectSoundBuffer_SetPosition", set_position_3d);
    register_hle(0x4FF670, "IDirectSoundBuffer_SetVelocity", set_velocity_3d);
}

void register_dark_summit_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kDarkSummitLayout;
    init_dsound(dump_wav, out);
    for (const DsFn& f : kDs)
        if (f.dark_summit_address) register_hle(f.dark_summit_address, f.name, f.fn);
}

namespace {

// What one release of Hit & Run has at its own addresses; the handlers are shared.
struct HitAndRunCall {
    uint32_t pal, usa;
    const char* name;
    HleFn fn;
};
constexpr HitAndRunCall kHitAndRunCalls[] = {
    {hit_and_run::kAudioCreate, hit_and_run_usa::kAudioCreate, "DirectSoundCreate", direct_sound_create},
    {hit_and_run::kAudioAddRef, hit_and_run_usa::kAudioAddRef, "IDirectSound_AddRef", ds_add_ref},
    {hit_and_run::kAudioRelease, hit_and_run_usa::kAudioRelease, "IDirectSound_Release", ds_release},
    {hit_and_run::kAudioDownloadEffectsImage, hit_and_run_usa::kAudioDownloadEffectsImage, "IDirectSound_DownloadEffectsImage", hit_and_run_download_effects_image},
    {hit_and_run::kAudioSetI3dl2Listener, hit_and_run_usa::kAudioSetI3dl2Listener, "IDirectSound_SetI3DL2Listener", set_i3dl2_listener},
    {hit_and_run::kAudioCommitDeferredSettings, hit_and_run_usa::kAudioCommitDeferredSettings, "IDirectSound_CommitDeferredSettings", commit_deferred_settings},
    {hit_and_run::kAudioSetDistanceFactor, hit_and_run_usa::kAudioSetDistanceFactor, "IDirectSound_SetDistanceFactor", set_distance_factor},
    {hit_and_run::kAudioSetDopplerFactor, hit_and_run_usa::kAudioSetDopplerFactor, "IDirectSound_SetDopplerFactor", set_doppler_factor},
    {hit_and_run::kAudioSetRolloffFactor, hit_and_run_usa::kAudioSetRolloffFactor, "IDirectSound_SetRolloffFactor", set_rolloff_factor},
    {hit_and_run::kAudioSetOrientation, hit_and_run_usa::kAudioSetOrientation, "IDirectSound_SetOrientation", set_orientation},
    {hit_and_run::kAudioSetPosition, hit_and_run_usa::kAudioSetPosition, "IDirectSound_SetPosition", set_listener_position},
    {hit_and_run::kAudioSetVelocity, hit_and_run_usa::kAudioSetVelocity, "IDirectSound_SetVelocity", set_listener_velocity},
    {hit_and_run::kAudioUseFullHrtf, hit_and_run_usa::kAudioUseFullHrtf, "DirectSoundUseFullHRTF", hit_and_run_use_full_hrtf},
    {hit_and_run::kAudioDoWork, hit_and_run_usa::kAudioDoWork, "DirectSoundDoWork", do_work},
    {hit_and_run::kAudioCreateSoundBuffer, hit_and_run_usa::kAudioCreateSoundBuffer, "IDirectSound_CreateSoundBuffer", create_sound_buffer},
    {hit_and_run::kAudioBufferAddRef, hit_and_run_usa::kAudioBufferAddRef, "IDirectSoundBuffer_AddRef", buffer_add_ref},
    {hit_and_run::kAudioBufferRelease, hit_and_run_usa::kAudioBufferRelease, "IDirectSoundBuffer_Release", buffer_release},
    {hit_and_run::kAudioBufferSetData, hit_and_run_usa::kAudioBufferSetData, "IDirectSoundBuffer_SetBufferData", set_buffer_data},
    {hit_and_run::kAudioBufferSetVolume, hit_and_run_usa::kAudioBufferSetVolume, "IDirectSoundBuffer_SetVolume", set_volume},
    {hit_and_run::kAudioBufferSetHeadroom, hit_and_run_usa::kAudioBufferSetHeadroom, "IDirectSoundBuffer_SetHeadroom", set_headroom},
    {hit_and_run::kAudioBufferSetMixBins, hit_and_run_usa::kAudioBufferSetMixBins, "IDirectSoundBuffer_SetMixBins", set_mix_bin_list},
    {hit_and_run::kAudioBufferSetMixBinVolumes, hit_and_run_usa::kAudioBufferSetMixBinVolumes, "IDirectSoundBuffer_SetMixBinVolumes", set_mix_bin_volume_list},
    {hit_and_run::kAudioBufferSetAllParameters, hit_and_run_usa::kAudioBufferSetAllParameters, "IDirectSoundBuffer_SetAllParameters", hit_and_run_set_buffer_3d},
    {hit_and_run::kAudioBufferSetPosition, hit_and_run_usa::kAudioBufferSetPosition, "IDirectSoundBuffer_SetPosition", hit_and_run_set_buffer_3d_position},
    {hit_and_run::kAudioBufferSetRolloffCurve, hit_and_run_usa::kAudioBufferSetRolloffCurve, "IDirectSoundBuffer_SetRolloffCurve", hit_and_run_set_rolloff_curve},
    {hit_and_run::kAudioBufferSetI3dl2Source, hit_and_run_usa::kAudioBufferSetI3dl2Source, "IDirectSoundBuffer_SetI3DL2Source", hit_and_run_set_i3dl2_source},
    {hit_and_run::kAudioBufferSetFrequency, hit_and_run_usa::kAudioBufferSetFrequency, "IDirectSoundBuffer_SetFrequency", set_frequency},
    {hit_and_run::kAudioBufferPlay, hit_and_run_usa::kAudioBufferPlay, "IDirectSoundBuffer_Play", play},
    {hit_and_run::kAudioBufferStop, hit_and_run_usa::kAudioBufferStop, "IDirectSoundBuffer_Stop", stop},
    {hit_and_run::kAudioBufferGetStatus, hit_and_run_usa::kAudioBufferGetStatus, "IDirectSoundBuffer_GetStatus", get_status},
    {hit_and_run::kAudioBufferGetCurrentPosition, hit_and_run_usa::kAudioBufferGetCurrentPosition, "IDirectSoundBuffer_GetCurrentPosition", get_current_position},
    {hit_and_run::kAudioBufferSetCurrentPosition, hit_and_run_usa::kAudioBufferSetCurrentPosition, "IDirectSoundBuffer_SetCurrentPosition", set_current_position},
    {hit_and_run::kAudioBufferLock, hit_and_run_usa::kAudioBufferLock, "IDirectSoundBuffer_Lock", lock_buffer},
    {hit_and_run::kAudioBufferUnlock, hit_and_run_usa::kAudioBufferUnlock, "IDirectSoundBuffer_Unlock", unlock_buffer},
};

}  // namespace

void register_hit_and_run_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kHitAndRunLayout;
    g_hit_and_run_spatial = &kPalSpatial;
    init_dsound(dump_wav, out);
    for (const HitAndRunCall& call : kHitAndRunCalls) register_hle(call.pal, call.name, call.fn);
}

void register_hit_and_run_usa_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kHitAndRunUsaLayout;
    g_hit_and_run_spatial = &kUsaSpatial;
    init_dsound(dump_wav, out);
    for (const HitAndRunCall& call : kHitAndRunCalls) register_hle(call.usa, call.name, call.fn);
}

void register_crash_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    namespace build = crash_tag_team_racing;
    g_layout = &kCrashLayout;
    init_dsound(dump_wav, out);
    register_hle(0x282937, "DirectSoundCreate", direct_sound_create);
    register_hle(0x280BE2, "IDirectSound_Release", ds_release);
    register_hle(build::kAudioDownloadEffectsImage, "IDirectSound_DownloadEffectsImage", download_radical_effects_image);
    register_hle(build::kAudioUseFullHrtf, "DirectSoundUseFullHRTF", crash_use_full_hrtf);
    register_hle(build::kAudioSetI3dl2Listener, "IDirectSound_SetI3DL2Listener", set_i3dl2_listener);
    register_hle(build::kAudioCommitDeferredSettings, "IDirectSound_CommitDeferredSettings", commit_deferred_settings);
    register_hle(0x281843, "DirectSoundDoWork", do_work);
    register_hle(0x28274D, "IDirectSound_CreateSoundBuffer", create_sound_buffer);
    register_hle(0x280BFD, "IDirectSoundBuffer_Release", buffer_release);
    register_hle(0x282183, "IDirectSoundBuffer_SetBufferData", set_buffer_data);
    register_hle(0x28172B, "IDirectSoundBuffer_SetVolume", set_volume);
    register_hle(0x281747, "IDirectSoundBuffer_SetHeadroom", set_headroom);
    register_hle(0x281C51, "IDirectSoundBuffer_SetMixBins", set_mix_bin_list);
    register_hle(0x281763, "IDirectSoundBuffer_SetMixBinVolumes", set_mix_bin_volume_list);
    register_hle(0x281C35, "IDirectSoundBuffer_SetFrequency", set_frequency);
    register_hle(0x28177F, "IDirectSoundBuffer_Play", play);
    register_hle(0x2817A3, "IDirectSoundBuffer_Stop", stop);
    register_hle(0x2817BB, "IDirectSoundBuffer_GetStatus", get_status);
    register_hle(0x2817D7, "IDirectSoundBuffer_GetCurrentPosition", get_current_position);
    register_hle(0x2817F7, "IDirectSoundBuffer_SetCurrentPosition", set_current_position);
    register_hle(0x281813, "IDirectSoundBuffer_Lock", lock_buffer);
    register_hle(0x280BF8, "IDirectSoundBuffer_Unlock", unlock_buffer);
}

void register_scarface_dsound(const std::string& dump_wav, platform::AudioOut* out) {
    g_layout = &kScarfaceLayout;
    init_dsound(dump_wav, out);
    register_hle(0x35FEA6, "DirectSoundCreate", direct_sound_create);
    register_hle(0x35E10B, "IDirectSound_Release", ds_release);
    register_hle(0x35EDB2, "DirectSoundDoWork", do_work);
    register_hle(scarface::kAudioDownloadEffectsImage, "IDirectSound_DownloadEffectsImage", download_radical_effects_image);
    register_hle(scarface::kAudioSetI3dl2Listener, "IDirectSound_SetI3DL2Listener", set_i3dl2_listener);
    register_hle(scarface::kAudioCommitDeferredSettings, "IDirectSound_CommitDeferredSettings", commit_deferred_settings);
    register_hle(scarface::kAudioSynchronizePlayback, "IDirectSound_SynchronizePlayback", synchronize_playback);
    register_hle(0x35FCBC, "IDirectSound_CreateSoundBuffer", create_sound_buffer);
    register_hle(0x35E126, "IDirectSoundBuffer_Release", buffer_release);
    register_hle(0x35F6F2, "IDirectSoundBuffer_SetBufferData", set_buffer_data);
    register_hle(0x35EC9A, "IDirectSoundBuffer_SetVolume", set_volume);
    register_hle(0x35ECB6, "IDirectSoundBuffer_SetHeadroom", set_headroom);
    register_hle(0x35F1C0, "IDirectSoundBuffer_SetMixBins", set_mix_bin_list);
    register_hle(0x35ECD2, "IDirectSoundBuffer_SetMixBinVolumes", set_mix_bin_volume_list);
    register_hle(0x35F1A4, "IDirectSoundBuffer_SetFrequency", set_frequency);
    register_hle(0x35ECEE, "IDirectSoundBuffer_Play", play);
    register_hle(0x35ED12, "IDirectSoundBuffer_Stop", stop);
    register_hle(0x35ED2A, "IDirectSoundBuffer_GetStatus", get_status);
    register_hle(0x35ED46, "IDirectSoundBuffer_GetCurrentPosition", get_current_position);
    register_hle(0x35ED66, "IDirectSoundBuffer_SetCurrentPosition", set_current_position);
    register_hle(0x35ED82, "IDirectSoundBuffer_Lock", lock_buffer);
    register_hle(0x35E121, "IDirectSoundBuffer_Unlock", unlock_buffer);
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
            qilin::log_error("qilin: DirectSound replacement %s pops %u argument bytes, this build's function %d\n", f.name, f.arg_bytes, pops);
            std::abort();
        }
        register_hle(s->address, f.name, f.fn);
    }
}

}  // namespace qilin::host
