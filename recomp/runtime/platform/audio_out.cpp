#include "audio_out.hpp"
#include "log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace qilin::platform {

namespace {
constexpr uint32_t kCushionMs = 60;     // queued ahead of the device: two of the game's 30 Hz frames, with room
constexpr float kMaxTrim = 0.005f;      // the most the playback rate is trimmed by, either way
constexpr uint64_t kDeviceCheckMs = 1000;
constexpr uint32_t kFade = 240;         // frames the sound comes in over from silence after a device opens: 5 ms
// Run dry this many times within kDryWindowMs, the cushion grows by kGrowMs, to at most kMostGrownMs.
constexpr uint32_t kDryTimes = 3, kDryWindowMs = 10000, kGrowMs = 20, kMostGrownMs = 160;
// SDL's subsystem reference counts are shared with the game menu.
std::mutex audio_subsystem_mutex;

SDL_AudioDeviceID find_playback_device(const std::string& device) {
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
    std::vector<std::string> names;
    std::vector<SDL_AudioDeviceID> named;
    for (int i = 0; ids && i < count; ++i)
        if (const char* name = SDL_GetAudioDeviceName(ids[i]); name && *name) names.emplace_back(name), named.push_back(ids[i]);
    SDL_free(ids);
    const std::vector<std::string> listed = AudioOut::numbered_names(names);
    const auto it = std::find(listed.begin(), listed.end(), device);
    return it == listed.end() ? 0 : named[size_t(it - listed.begin())];
}

bool still_connected(SDL_AudioDeviceID id) {
    int count = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&count);
    if (!ids) return true;  // Enumeration failed. Let the stream report any interruption.
    const bool found = std::find(ids, ids + count, id) != ids + count;
    SDL_free(ids);
    return found;
}
}  // namespace

std::atomic<int> AudioOut::refuse_opens{0};

std::vector<std::string> AudioOut::playback_devices() {
    std::vector<std::string> names;
    const std::lock_guard lock(audio_subsystem_mutex);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return names;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName(ids[i]); name && *name) names.emplace_back(name);
        SDL_free(ids);
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return numbered_names(names);
}

std::vector<std::string> AudioOut::numbered_names(const std::vector<std::string>& system_names) {
    std::vector<std::string> listed;
    listed.reserve(system_names.size());
    for (size_t i = 0; i < system_names.size(); ++i) {
        const auto k = std::count(system_names.begin(), system_names.begin() + std::ptrdiff_t(i) + 1, system_names[i]);
        listed.push_back(k == 1 ? system_names[i] : system_names[i] + " (" + std::to_string(k) + ")");
    }
    return listed;
}

bool AudioOut::start(uint32_t rate, uint32_t channels, const std::string& device) {
    if (!rate || rate > 384000 || (channels != 0 && channels != 2 && channels != 6)) return false;
    if (stream_) return rate == rate_ && (!channels || channels == channels_) && device == device_;
    rate_ = rate;
    asked_channels_ = channels;
    channels_ = channels ? channels : 2;
    device_ = device;
    target_frames_ = std::max(rate * kCushionMs / 1000, 1u);
    fallback_on_retry_ = false;
    rejected_device_id_ = 0;
    discard_ = 0;
    return open(channels == 0);
}

void AudioOut::select_device(const std::string& device) {
    if (!rate_ || device == device_) return;
    device_ = device;
    reopen();
}
void AudioOut::select_channels(uint32_t channels) {
    if (!rate_ || channels == asked_channels_ || (channels != 0 && channels != 2 && channels != 6)) return;
    asked_channels_ = channels;
    reopen();
}
void AudioOut::reopen() {
    if (retry_) {  // a retry under way is for what was chosen before
        retry_->thread.join();
        if (retry_->stream) SDL_DestroyAudioStream(retry_->stream);
        audio_initialized_ = audio_initialized_ || retry_->initialized;
        retry_.reset();
    }
    // What earlier failures led to is no guide to what was chosen now.
    fallback_on_retry_ = false;
    rejected_device_id_ = 0;
    retrying_quietly_ = false;
    discard_ = 0;
    const uint32_t playing = channels_;
    if (asked_channels_) channels_ = asked_channels_;
    if (open(asked_channels_ == 0)) return;
    // Nothing opened: the old stream takes only the old layout's frames.
    if (channels_ != playing) close_device();
    // Else it plays on, and push tries what was chosen again every second: a
    // change to the system's default was otherwise only made at the next start.
    leftover_ = stream_ != nullptr;
}

bool AudioOut::open(bool auto_layout) {
    retry_at_ = SDL_GetTicks() + kDeviceCheckMs;
    if (!audio_initialized_) {
        const std::lock_guard lock(audio_subsystem_mutex);
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            if (!retrying_quietly_) qilin::log_out("qilin_run: no sound (SDL: %s); still trying every second\n", SDL_GetError());
            retrying_quietly_ = true;
            return false;
        }
        audio_initialized_ = true;
    }
    const SDL_AudioDeviceID system_default = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    // After an active named device fails, give the default one recovery attempt
    // before trying the selected one again. An open failure also tries the default.
    const bool try_default_first = fallback_on_retry_;
    fallback_on_retry_ = false;
    if (try_default_first && open_device(system_default, auto_layout)) return true;
    if (!device_.empty()) {
        const SDL_AudioDeviceID id = find_playback_device(device_);
        if (id) {
            if (open_device(id, auto_layout)) return true;
            rejected_device_id_ = id;
        }
        if (!try_default_first && !retrying_quietly_)
            qilin::log_out("qilin_run: the selected sound device (%s) is unavailable; trying the system's default\n",
                        device_.c_str());
    }
    if (!try_default_first && open_device(system_default, auto_layout)) return true;
    // With no device to play on (unplugged, or the sound service stopped),
    // the retries every second would log the same failure each time.
    if (!retrying_quietly_) qilin::log_out("qilin_run: no sound device yet; still trying every second\n");
    retrying_quietly_ = true;
    return false;
}

bool AudioOut::open_device(uint32_t id, bool auto_layout) {
    uint32_t channels = channels_;
    SDL_AudioStream* stream = make_stream(id, auto_layout, rate_, channels, retrying_quietly_);
    return stream && adopt(stream, id, channels);
}

// A stream on the device `id`, not yet started: the layout given in
// `channels` (that of the mix once it has produced frames: a reopened device
// takes the same, whatever the new one's own), or the device's own.
SDL_AudioStream* AudioOut::make_stream(uint32_t id, bool auto_layout, uint32_t rate, uint32_t& channels, bool quiet) {
    SDL_AudioSpec dev{};
    const bool known = SDL_GetAudioDeviceFormat(id, &dev, nullptr);
    if (auto_layout) channels = known && dev.channels >= 6 ? 6 : 2;
    // A small device buffer, about 10 ms: the cushion queued here already
    // covers the time between catch-ups, so a big one only adds delay. Counted
    // in the device's own frames: 512 were under 3 ms of a 192 kHz device.
    const int buffer = 512 * (known ? std::clamp(dev.freq / 48000, 1, 8) : 1);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(buffer).c_str());
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = int(channels);
    spec.freq = int(rate);
    if (refuse_opens.load() > 0 && refuse_opens.fetch_sub(1) > 0) return nullptr;
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(id, &spec, nullptr, nullptr);
    if (!stream && !quiet) qilin::log_out("qilin_run: can't open the playback device (%s)\n", SDL_GetError());
    return stream;
}

bool AudioOut::adopt(SDL_AudioStream* stream, uint32_t id, uint32_t channels) {
    const std::vector<float> silence(size_t(target_frames_) * channels, 0.0f);
    if (!SDL_PutAudioStreamData(stream, silence.data(), int(silence.size() * sizeof(float))) ||
        !SDL_ResumeAudioStreamDevice(stream)) {
        if (!retrying_quietly_) qilin::log_out("qilin_run: can't start the playback device (%s)\n", SDL_GetError());
        SDL_DestroyAudioStream(stream);
        return false;
    }
    // Keep the existing stream until its replacement has opened and started.
    close_device();
    stream_ = stream;
    retrying_quietly_ = false;
    channels_ = channels;
    ratio_ = 1.0f;
    full_since_ = 0;
    fade_in_ = kFade;  // (a device opened again mid-sound: no step into it)
    flowing_ = false;
    const bool uses_default = id == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    selected_device_id_ = uses_default ? 0 : id;
    if (!uses_default) rejected_device_id_ = 0;
    next_device_check_ = SDL_GetTicks() + kDeviceCheckMs;
    const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream_));
    qilin::log_out("qilin_run: sound: %u Hz, %u channels, to %s%s\n", rate_, channels, name ? name : "the default device",
                uses_default ? " (the system's default: followed if it changes)" : " (as the settings say)");
    return true;
}

// A retry while the game plays: the system can take half a second and more
// to open a device (a Bluetooth headset, a driver waking up), and push runs
// under the mixer's lock, so the game stood still for as long every second
// while there was no sound. A thread of its own opens it; push takes the
// stream once it's there, and drops the frames meanwhile, as before.
// `named_only`: the chosen device has come back while the default plays, which
// goes on until the chosen one has opened, and stays if it can't be.
void AudioOut::retry_aside(bool named_only) {
    if (retry_) {
        if (!retry_->done.load(std::memory_order_acquire)) return;
        const std::unique_ptr<Retry> r = std::move(retry_);
        r->thread.join();
        audio_initialized_ = audio_initialized_ || r->initialized;
        if (r->rejected) rejected_device_id_ = r->rejected;
        retry_at_ = SDL_GetTicks() + kDeviceCheckMs;
        if (r->stream && adopt(r->stream, r->id, r->channels)) return;
        if (r->named_only) rejected_device_id_ = r->rejected ? r->rejected : r->id;
        if (!stream_) retrying_quietly_ = true;
        return;
    }
    auto r = std::make_unique<Retry>();
    r->device = device_, r->rate = rate_, r->channels = channels_, r->named_only = named_only;
    r->initialized = audio_initialized_, r->default_first = !named_only && fallback_on_retry_;
    if (!named_only) fallback_on_retry_ = false;
    Retry* job = r.get();
    try {
        r->thread = std::thread([job] { job->run(); });
    } catch (const std::system_error&) {  // no thread to be had: the old way
        if (named_only) {
            if (const SDL_AudioDeviceID id = find_playback_device(device_); id && !open_device(id, false)) rejected_device_id_ = id;
            return;
        }
        retry_at_ = SDL_GetTicks() + kDeviceCheckMs;
        fallback_on_retry_ = job->default_first;
        open(false);
        return;
    }
    retry_ = std::move(r);
}

void AudioOut::Retry::run() {
    if (!initialized) {
        const std::lock_guard lock(audio_subsystem_mutex);
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            done.store(true, std::memory_order_release);
            return;
        }
        initialized = true;
    }
    const auto attempt = [&](SDL_AudioDeviceID which) {
        uint32_t ch = channels;
        if (SDL_AudioStream* made = make_stream(which, false, rate, ch, true)) {
            stream = made, id = which, channels = ch;
            return true;
        }
        return false;
    };
    const SDL_AudioDeviceID system_default = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!(default_first && attempt(system_default))) {
        bool opened = false;
        if (!device.empty())
            if (const SDL_AudioDeviceID named = find_playback_device(device)) {
                opened = attempt(named);
                if (!opened) rejected = named;
            }
        if (!opened && !default_first && !named_only) attempt(system_default);
    }
    done.store(true, std::memory_order_release);
}

AudioOut::~AudioOut() {
    if (retry_) {
        retry_->thread.join();
        if (retry_->stream) SDL_DestroyAudioStream(retry_->stream);
        audio_initialized_ = audio_initialized_ || retry_->initialized;
        retry_.reset();
    }
    close_device();
    if (audio_initialized_) {
        const std::lock_guard lock(audio_subsystem_mutex);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void AudioOut::close_device() {
    leftover_ = false;
    if (!stream_) return;
    SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
}
void AudioOut::failed() {
    qilin::log_out("qilin_run: sound output interrupted (%s); retrying in one second\n", SDL_GetError());
    fallback_on_retry_ = selected_device_id_ != 0;
    if (selected_device_id_) rejected_device_id_ = selected_device_id_;
    close_device();
    retry_at_ = SDL_GetTicks() + kDeviceCheckMs;
}

void AudioOut::prime() {
    const int queued = queued_frames();
    if (queued < 0 || uint32_t(queued) >= target_frames_) return;
    const std::vector<float> silence(size_t(target_frames_ - uint32_t(queued)) * channels_, 0.0f);
    if (!SDL_PutAudioStreamData(stream_, silence.data(), int(silence.size() * sizeof(float)))) failed();
}

int AudioOut::queued_frames() const {
    if (!stream_) return -1;
    const int bytes = SDL_GetAudioStreamQueued(stream_);
    return bytes < 0 ? -1 : bytes / int(channels_ * sizeof(float));
}

void AudioOut::prepare_catch_up(uint64_t frames) {
    discard_ = 0;
    const uint32_t cushion = target_frames_;
    if (!cushion || frames <= uint64_t(cushion) * 4) return;
    discard_ = frames - cushion;
    if (!stream_) return;
    const int queued = SDL_GetAudioStreamQueued(stream_);
    if (queued < 0) { failed(); return; }
    if (!SDL_ClearAudioStream(stream_) || !SDL_SetAudioStreamFrequencyRatio(stream_, 1.0f)) { failed(); return; }
    dropped_ += uint32_t(queued) / (channels_ * uint32_t(sizeof(float)));
    flowing_ = false;  // (emptied on purpose: not the device running dry)
    ratio_ = 1.0f;
    full_since_ = 0;
}

void AudioOut::push(const float* frames, uint32_t count) {
    if (!count) return;
    if (!frames) {
        discard_ -= std::min<uint64_t>(discard_, count);
        dropped_ += count;
        return;
    }
    if (discard_) {
        const uint32_t skip = uint32_t(std::min<uint64_t>(discard_, count));
        discard_ -= skip;
        dropped_ += skip;
        frames += size_t(skip) * channels_;
        count -= skip;
        if (!count) return;
    }
    const uint64_t now = SDL_GetTicks();
    if (rate_ && (retry_ || (!stream_ && now >= retry_at_))) retry_aside();
    if (stream_ && !retry_ && leftover_ && now >= next_device_check_) {
        next_device_check_ = now + kDeviceCheckMs;
        retry_aside();
    } else if (stream_ && !retry_ && !device_.empty() && now >= next_device_check_) {
        next_device_check_ = now + kDeviceCheckMs;
        if (selected_device_id_) {
            // SDL can retain a removed device's logical stream and accept samples.
            if (!still_connected(selected_device_id_)) {
                SDL_SetError("the selected playback device was disconnected");
                failed();
                rejected_device_id_ = 0;
            }
        } else {
            // Recover the explicit selection after a device reappears. A device
            // that is still present after a failure waits for a fresh connection.
            // (Opened aside: a headset takes half a second, and the frame stood
            // still for it here.)
            const auto id = find_playback_device(device_);
            if (!id) rejected_device_id_ = 0;
            else if (id != rejected_device_id_) retry_aside(true);
        }
    }
    if (!stream_) { dropped_ += count; return; }
    // Bound ordinary queue growth if the device falls behind. Long mixer
    // stalls discard obsolete frames through prepare_catch_up instead.
    const int before = SDL_GetAudioStreamQueued(stream_);
    if (before < 0) { dropped_ += count; failed(); return; }
    const uint32_t queued_frames = before > 0 ? uint32_t(before) / (channels_ * uint32_t(sizeof(float))) : 0;
    const uint32_t limit = target_frames_ * 4, room = queued_frames < limit ? limit - queued_frames : 0;
    if (!room) {
        if (!full_since_) full_since_ = now;
        else if (now - full_since_ >= 1000) {
            dropped_ += count;
            SDL_SetError("playback device stopped consuming samples"); failed(); return;
        }
    } else full_since_ = 0;
    if (count > room) dropped_ += count - room, frames += size_t(count - room) * channels_, count = room;
    if (!count) return;
    // The device ran out of sound (a slow computer, a mixer held up): a few
    // times in a short while, the cushion grows, so the crackle doesn't go on
    // for as long as the game is played.
    if (flowing_ && queued_frames == 0) {
        if (now - dry_since_ > kDryWindowMs) dry_since_ = now, dries_ = 0;
        if (++dries_ >= kDryTimes && grown_ms_ < kMostGrownMs) {
            grown_ms_ += kGrowMs;
            dries_ = 0;
            target_frames_ = std::max(rate_ * (kCushionMs + grown_ms_) / 1000, 1u);
            qilin::log_out("qilin_run: the sound device ran short; keeping %u ms of sound queued for it\n", kCushionMs + grown_ms_);
        }
    }
    flowing_ = true;
    if (fade_in_) {
        faded_.assign(frames, frames + size_t(count) * channels_);
        for (uint32_t i = 0; i < count && fade_in_; ++i, --fade_in_) {
            const float g = 1.0f - float(fade_in_) / float(kFade + 1);
            for (uint32_t ch = 0; ch < channels_; ++ch) faded_[size_t(i) * channels_ + ch] *= g;
        }
        frames = faded_.data();
    }
    if (!SDL_PutAudioStreamData(stream_, frames, int(size_t(count) * channels_ * sizeof(float)))) {
        dropped_ += count; failed(); return;
    }
    pushed_ += count;
    // Hold the queue at the cushion: a longer queue plays a little faster,
    // a shorter one a little slower. The trim moves slowly, so it follows the
    // clocks' drift, not each catch-up's step.
    const int queued_bytes = SDL_GetAudioStreamQueued(stream_);
    if (queued_bytes < 0) { failed(); return; }
    const float queued = float(queued_bytes) / float(channels_ * sizeof(float));
    const float error = (queued - float(target_frames_)) / float(target_frames_);
    const float want = 1.0f + std::clamp(error * 0.01f, -kMaxTrim, kMaxTrim);
    ratio_ += (want - ratio_) * 0.05f;
    if (!SDL_SetAudioStreamFrequencyRatio(stream_, ratio_)) failed();
}

}  // namespace qilin::platform
