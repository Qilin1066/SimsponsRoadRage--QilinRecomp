// Sound output, through SDL3: the mixer's 48 kHz float frames to the
// default playback device (docs/audio.md, "Output").
//
// The mixer runs on the audio clock (the host's steady clock), catching up
// whenever the game reaches DirectSound; what it mixes is queued here. The
// queue starts with a cushion of silence, so the device never runs dry
// between catch-ups, and its length is held there by trimming the
// playback rate a little (at most 0.5%, inaudible), which absorbs the
// drift between the device's clock and the host's.
#pragma once

#include "../audio_band_limit.hpp"
#include "../playing_device.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

struct SDL_AudioStream;

namespace qilin::platform {

// The calling thread ahead of ordinary ones: the mixer's, which misses its
// turn when every processor is busy, and the sound breaks up. High, not
// time-critical: after a stall the mixer catches up in one go, and that
// mustn't take the processor from the game outright. False if refused.
bool raise_mixer_priority();

// How much longer than usual the cushion is kept, by how often the device
// runs dry: kDryTimes within kDryWindowMs, and it grows by kGrowMs. After ten
// minutes of sound without a gap a step is taken back, so a few bad moments
// (a virus scan, an update) don't leave the sound late until the game is
// closed; where it has to grow again after that, twice as long the next time.
class GrownCushion {
public:
    static constexpr uint32_t kDryTimes = 3, kDryWindowMs = 10000, kGrowMs = 20, kMostGrownMs = 160;
    static constexpr uint64_t kCalmMs = 600'000, kMostCalmMs = 16 * kCalmMs;
    uint32_t ms() const { return steps_ * kGrowMs; }
    // The device ran dry at `now` (ms): whether the cushion grows.
    bool dry(uint64_t now);
    // So much was played since without a gap: whether it gets shorter.
    bool played(uint32_t frames, uint32_t rate);

private:
    uint32_t steps_ = 0, lately_ = 0;
    uint64_t since_ = 0, frames_ = 0, calm_ms_ = kCalmMs;
    bool taken_back_ = false;
};

class AudioOut {
public:
    AudioOut() = default;
    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;
    // Opens a playback device for `channels` channels at `rate`:
    // 2 (stereo) or 6 (5.1: front left, right, centre, LFE, back left,
    // right), or 0 for the device's own (6 where it has that many). False
    // (with a message printed) where there's no sound device; the game then
    // runs silent and retries during mixing.
    // `device` names a playback device (as playback_devices lists them).
    // An empty or unavailable selection uses the system's default. SDL
    // follows changes to that default. Retries keep the mixer's layout.
    // An active stream accepts repeated requests only for the same configuration.
    bool start(uint32_t rate, uint32_t channels, const std::string& device = {});
    // Another device or layout (as start's) from now on, for the settings
    // menu: opened at once, the old one playing until it has; retried during
    // mixing if it can't be. Not while a push is under way on another thread.
    void select_device(const std::string& device);
    void select_channels(uint32_t channels);
    // The playback devices' names, for the settings menu.
    static std::vector<std::string> playback_devices();
    // The names as listed, from the system's: two devices of one name (two
    // of the same headset) are "Name", "Name (2)", ... in the system's order,
    // so each can be chosen (the second was left out, and couldn't be).
    static std::vector<std::string> numbered_names(const std::vector<std::string>& system_names);
    // The cushion (ms) for a device that takes `frames` at a time at `rate`:
    // two of its turns and some room, where that is more than the usual one
    // (a Bluetooth headset's can be 40 ms and longer). 0: not known.
    static uint32_t cushion_for(uint32_t frames, uint32_t rate);
    // The usual one, 60 ms, by the player's choice (20-200), for every output
    // from its next look at the device on (a second).
    static void set_cushion(uint32_t ms);
    ~AudioOut();

    // Interleaved float frames, in the channel order given to start().
    void push(const float* frames, uint32_t count);

    // Before a mixer catch-up: after a long stall, discard stale output and
    // play only the last cushion of newly mixed frames. Captures are separate.
    void prepare_catch_up(uint64_t frames);
    // Silence up to the cushion, where the queue has run short of it: when
    // the mix starts (DirectSoundCreate, seconds after the device opened)
    // and resumes after a pause, so the first blocks after don't arrive at
    // an empty queue and crackle while the slow trim rebuilds it.
    void prime();

    uint32_t channels() const { return channels_; }
    // Whether the sound goes where start or select_device last said, or to the
    // default device in its place: not while there is none, nor while the
    // device before plays on because nothing could be opened at the change.
    bool settled() const { return stream_ && !leftover_; }
    // For the tests: this many more openings of a device fail.
    static std::atomic<int> refuse_opens;
    // For the sound log: frames queued for the device (-1 if unknown), and
    // the playback-rate trim.
    int queued_frames() const;
    float trim() const { return ratio_; }
    // Frames given to the device's queue so far, and frames dropped because
    // output was unavailable, its queue was full, or a catch-up was stale.
    uint64_t pushed() const { return pushed_; }
    uint64_t dropped() const { return dropped_; }
    // How often the device ran out of sound while it played.
    uint64_t ran_dry() const { return dry_; }

private:
    bool open(bool auto_layout);
    void reopen();
    bool open_device(uint32_t id, bool auto_layout);
    static ::SDL_AudioStream* make_stream(uint32_t id, bool auto_layout, uint32_t rate, uint32_t& channels, bool quiet);
    bool adopt(::SDL_AudioStream* stream, uint32_t id, uint32_t channels);
    void retry_aside(bool named_only = false);
    // A device being opened on a thread of its own (retry_aside).
    struct Retry {
        std::thread thread;
        std::atomic<bool> done{false};
        std::string device;
        uint32_t rate = 0, channels = 2, id = 0, rejected = 0;
        bool initialized = false, default_first = false;
        bool named_only = false;  // the chosen device is back, the default playing meanwhile
        ::SDL_AudioStream* stream = nullptr;
        void run();
    };
    std::unique_ptr<Retry> retry_;
    uint32_t fade_in_ = 0;           // frames still to fade in, after a device opened
    std::vector<float> faded_;
    AudioBandLimit band_limit_;      // for a device of a low rate, on the samples as they are queued
    bool flowing_ = false;           // frames have gone to this stream: an empty queue now is a dry device
    GrownCushion grown_;
    uint32_t base_ms_ = 60;          // the cushion before what it has grown by (cushion_for)
    uint64_t dry_ = 0;
    uint64_t coming_ = 0;            // frames the catch-up under way has still to push
    bool note_dry(uint64_t now, uint32_t count);
    void follow_device();
    void set_target();
    void close_device();
    void failed();
    uint64_t retry_at_ = 0;
    // When sound was last pushed, since when the device has taken none, and the frames then queued.
    uint64_t pushed_at_ = 0, still_since_ = 0;
    uint32_t left_ = 0;
    uint64_t next_device_check_ = 0, next_format_check_ = 0;
    uint32_t selected_device_id_ = 0;
    uint32_t rejected_device_id_ = 0;
    bool leftover_ = false;  // stream_ is the device from before a change that opened nothing: still to be left
    uint32_t leftover_tries_ = 0;  // how often that was tried again: ever more rarely
    bool audio_initialized_ = false;
    bool fallback_on_retry_ = false;
    bool retrying_quietly_ = false;  // a retry has failed: the next ones aren't logged until one succeeds
    std::string device_;
    PlayingDevice card_;  // the device's format, as its own thread last had it
    ::SDL_AudioStream* stream_ = nullptr;
    uint32_t rate_ = 0, channels_ = 0;
    uint32_t asked_channels_ = 0;  // 0: the device's own
    uint32_t target_frames_ = 0;  // the cushion held queued
    float ratio_ = 1.0f;
    uint64_t pushed_ = 0, dropped_ = 0;
    uint64_t discard_ = 0;
};

}  // namespace qilin::platform
