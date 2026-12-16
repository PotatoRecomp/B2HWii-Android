#include "audio_backend.h"

#include "runtime_log.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

// The in-app recorder (aurora/lib/recorder.cpp): hears every block the output plays, at the game's rate.
// A relaxed load and a return while nothing records.
extern "C" void aurora_recorder_audio(const int16_t* frames, uint32_t count, uint32_t sampleRate);

namespace {

// BASARA_AUDIO_STRETCH=0: push straight into SDL's queue (the old path, no time stretching).
bool StretchWanted() {
    const char* value = std::getenv("BASARA_AUDIO_STRETCH");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

// BASARA_AUDIO_TRIM=0: the stretcher keeps its whole start cushion at full speed (64-82 ms behind on the
// phones of 2026-12-15) instead of trimming it to what the last seconds needed.
bool TrimWanted() {
    const char* value = std::getenv("BASARA_AUDIO_TRIM");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

// BASARA_AUDIO_TRIM_MS=n: the margin trimming keeps above the lowest the backlog ran, before half its
// spread is added (8 ms; 0-100).
float TrimMarginWantedMs() {
    const char* value = std::getenv("BASARA_AUDIO_TRIM_MS");
    const float ms = value != nullptr ? static_cast<float>(std::atof(value)) : 8.0f;
    return std::clamp(ms, 0.0f, 100.0f);
}

// BASARA_AUDIO_TRIM_START_MS=n: margin added at the start of a session and worn off at 1 ms a minute of
// clean play (12 ms; 0-64; 0 = trim to the base margin from the first trim on, as before).
float TrimStartWantedMs() {
    const char* value = std::getenv("BASARA_AUDIO_TRIM_START_MS");
    const float ms = value != nullptr ? static_cast<float>(std::atof(value)) : 12.0f;
    return std::clamp(ms, 0.0f, 64.0f);
}

// BASARA_AUDIO_QUICK_RESTART=0: a trimmed backlog that ran dry waits for a whole start cushion again
// (74 ms or more) instead of restarting at the level it was trimmed to.
bool QuickRestartWanted() {
    const char* value = std::getenv("BASARA_AUDIO_QUICK_RESTART");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

// No pull from the device for this long while the game is pushing audio: the output was lost (on
// Android AAudio reports AAUDIO_ERROR_DISCONNECTED on a route change and may stay silent).
constexpr uint64_t kStalledPullMs = 1500;
constexpr uint64_t kReopenIntervalMs = 3000;

#if defined(__ANDROID__)
// BASARA_AUDIO_API=sdl: the stretched output goes through SDL's AAudio backend (the old path).
bool DirectAAudioWanted() {
    const char* value = std::getenv("BASARA_AUDIO_API");
    return value == nullptr || std::strcmp(value, "sdl") != 0;
}

// BASARA_AUDIO_DEVICE_RATE=0: AAudio at the game's 32 kHz (1.0.6 and before), not the device's own rate.
bool DeviceRateWanted() {
    const char* value = std::getenv("BASARA_AUDIO_DEVICE_RATE");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

// A/B variants for phones refused the low-latency path even at their own rate (vivo I2405, SM8735: "none"
// at 48 kHz, 95 ms in the device). AOSP's fast-track test (rate equal to the output's, a fast mixer, a free
// fast slot) is met by the device-rate open, and a large capacity does not fail it, so the cause is on the
// phone's side: a vendor route for game audio, its fast slots taken, or no shared MMAP. Defaults unchanged.
// BASARA_AUDIO_USAGE=media: AAUDIO_USAGE_MEDIA instead of GAME, which some vendors route through their own
// game-sound processing.
aaudio_usage_t UsageWanted() {
    const char* value = std::getenv("BASARA_AUDIO_USAGE");
    return value != nullptr && std::strcmp(value, "media") == 0 ? AAUDIO_USAGE_MEDIA : AAUDIO_USAGE_GAME;
}

// BASARA_AUDIO_EXCLUSIVE=1: the low-latency opens ask for an exclusive stream (MMAP straight to the device,
// past the mixer and its fast slots); AAudio falls back to shared on its own. Screen recordings may then
// be silent, as with BASARA_AUDIO_RECORDABLE's reason.
bool ExclusiveWanted() {
    const char* value = std::getenv("BASARA_AUDIO_EXCLUSIVE");
    return value != nullptr && std::strcmp(value, "1") == 0;
}

// BASARA_AUDIO_CAPACITY=n: the buffer capacity asked, in frames (4096; 0 leaves it to AAudio).
int32_t CapacityWanted() {
    const char* value = std::getenv("BASARA_AUDIO_CAPACITY");
    return value != nullptr ? std::clamp(std::atoi(value), 0, 16384) : 4096;
}

// BASARA_AUDIO_BURSTS=n: the device buffer it starts at, in bursts (2; 1-8). 1 takes a burst off the
// latency (20 ms on the 640-frame "none" path) and grows back by itself on an underrun.
int32_t BurstsWanted() {
    const char* value = std::getenv("BASARA_AUDIO_BURSTS");
    return value != nullptr ? std::clamp(std::atoi(value), 1, 8) : 2;
}

// BASARA_AUDIO_KEEP_BUFFER=0: a device buffer the system enlarged on its own stays enlarged (as before).
bool KeepBufferWanted() {
    const char* value = std::getenv("BASARA_AUDIO_KEEP_BUFFER");
    return value == nullptr || std::strcmp(value, "0") != 0;
}

const char* PerfModeName(aaudio_performance_mode_t mode) {
    switch (mode) {
    case AAUDIO_PERFORMANCE_MODE_LOW_LATENCY: return "low latency";
    case AAUDIO_PERFORMANCE_MODE_POWER_SAVING: return "power saving";
    default: return "none";
    }
}
#endif

} // namespace

AudioBackend& AudioBackend::Instance() {
    static AudioBackend instance;
    return instance;
}

float AudioBackend::EffectiveGainLocked() const {
    return m_muted ? 0.0f : m_masterVolume;
}

void AudioBackend::ApplyGainLocked() {
    m_gain.store(EffectiveGainLocked(), std::memory_order_relaxed);
    if (m_stream && !SDL_SetAudioStreamGain(m_stream, EffectiveGainLocked())) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_SetAudioStreamGain failed: " << SDL_GetError() << std::endl;
    }
}

void AudioBackend::SetMasterVolume(float volume) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_masterVolume = std::clamp(volume, 0.0f, 1.0f);
    ApplyGainLocked();
}

void AudioBackend::SetMuted(bool muted) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_muted = muted;
    ApplyGainLocked();
}

void SDLCALL AudioBackend::PullCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int) {
    if (additionalAmount <= 0) {
        return;
    }
    auto* self = static_cast<AudioBackend*>(userdata);
    const size_t frames = (static_cast<size_t>(additionalAmount) + 3) / 4;
    self->m_pullBuffer.resize(frames * 2);
    self->PullStretched(self->m_pullBuffer.data(), frames);
    aurora_recorder_audio(self->m_pullBuffer.data(), static_cast<uint32_t>(frames), self->m_sampleRate);
    SDL_PutAudioStreamData(stream, self->m_pullBuffer.data(), static_cast<int>(frames * 4));
}

void AudioBackend::PullStretched(int16_t* out, size_t frames) {
    {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        m_stretcher.Pull(out, frames);
    }
    m_lastPullMs.store(SDL_GetTicks(), std::memory_order_relaxed);
}

#if defined(__ANDROID__)
// The low-latency path at the device's rate: the stretcher's output, converted. The recorder hears it
// before the conversion, at the game's rate like every other path. Only the data callback calls this.
void AudioBackend::PullConverted(int16_t* out, size_t frames) {
    size_t pulled = 0;
    {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        pulled = m_converter.InputNeeded(frames);
        if (pulled > 0) {
            m_convertIn.resize(pulled * 2);
            m_stretcher.Pull(m_convertIn.data(), pulled);
            m_converter.Push(m_convertIn.data(), pulled);
        }
        m_converter.Convert(out, frames);
    }
    m_lastPullMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    if (pulled > 0) {
        aurora_recorder_audio(m_convertIn.data(), static_cast<uint32_t>(pulled), m_sampleRate);
    }
}

aaudio_data_callback_result_t AudioBackend::AAudioData(AAudioStream*, void* userdata, void* audioData,
                                                       int32_t numFrames) {
    auto* self = static_cast<AudioBackend*>(userdata);
    if (audioData == nullptr || numFrames <= 0) {
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    auto* out = static_cast<int16_t*>(audioData);
    if (self->m_deviceRate != 0) {
        self->PullConverted(out, static_cast<size_t>(numFrames));
    } else {
        self->PullStretched(out, static_cast<size_t>(numFrames));
        aurora_recorder_audio(out, static_cast<uint32_t>(numFrames), self->m_sampleRate);
    }
    const float gain = self->m_gain.load(std::memory_order_relaxed);
    if (gain < 0.999f) {
        const size_t samples = static_cast<size_t>(numFrames) * 2;
        for (size_t i = 0; i < samples; ++i) {
            out[i] = static_cast<int16_t>(static_cast<float>(out[i]) * gain);
        }
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

// Runs on an AAudio thread, where the stream must not be closed: the game thread's next push reopens
// it (a disconnect is a route change: headphones, Bluetooth, or the device taken back by the system).
void AudioBackend::AAudioError(AAudioStream*, void* userdata, aaudio_result_t error) {
    auto* self = static_cast<AudioBackend*>(userdata);
    if (error == AAUDIO_ERROR_DISCONNECTED) {
        self->m_aaudioLost.store(true, std::memory_order_release);
    }
}

bool AudioBackend::TryOpenAAudioLocked(aaudio_performance_mode_t mode, bool deviceRate) {
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || builder == nullptr) {
        return false;
    }
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setPerformanceMode(builder, mode);
    const bool exclusive = mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY && ExclusiveWanted();
    AAudioStreamBuilder_setSharingMode(builder, exclusive ? AAUDIO_SHARING_MODE_EXCLUSIVE : AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    // deviceRate: no rate asked, so the stream opens at the device's own (OpenAAudioLocked).
    if (!deviceRate) {
        AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(m_sampleRate));
    }
    AAudioStreamBuilder_setChannelCount(builder, 2);
    const aaudio_usage_t usage = UsageWanted();
    AAudioStreamBuilder_setUsage(builder, usage);
    // No fixed callback size (ARMSX2): AAudio calls back with the device's native bursts, so the
    // output drains the stretcher as the device consumes instead of in large adapter-sized lumps.
    if (const int32_t capacity = CapacityWanted(); capacity > 0) {
        AAudioStreamBuilder_setBufferCapacityInFrames(builder, capacity);
    }
    AAudioStreamBuilder_setDataCallback(builder, &AudioBackend::AAudioData, this);
    AAudioStreamBuilder_setErrorCallback(builder, &AudioBackend::AAudioError, this);
    AAudioStream* stream = nullptr;
    aaudio_result_t res = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (res != AAUDIO_OK || stream == nullptr) {
        RT_LOGF(RT_TAG_AUDIO, "AAudio open (%s) failed: %s\n", PerfModeName(mode), AAudio_convertResultToText(res));
        return false;
    }
    if (AAudioStream_getChannelCount(stream) != 2 || AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_I16) {
        RT_LOGF(RT_TAG_AUDIO, "AAudio opened %d channels, format %d: not usable\n",
                AAudioStream_getChannelCount(stream), static_cast<int>(AAudioStream_getFormat(stream)));
        AAudioStream_close(stream);
        return false;
    }
    const int32_t rate = AAudioStream_getSampleRate(stream);
    if (deviceRate && (AAudioStream_getPerformanceMode(stream) != AAUDIO_PERFORMANCE_MODE_LOW_LATENCY || rate <= 0)) {
        RT_LOGF(RT_TAG_AUDIO, "AAudio at the device rate (%d Hz): %s, not low latency (%s, burst %d, usage %s); "
                "staying at %u Hz\n", rate, PerfModeName(AAudioStream_getPerformanceMode(stream)),
                AAudioStream_getSharingMode(stream) == AAUDIO_SHARING_MODE_EXCLUSIVE ? "exclusive" : "shared",
                AAudioStream_getFramesPerBurst(stream), usage == AAUDIO_USAGE_MEDIA ? "media" : "game", m_sampleRate);
        AAudioStream_close(stream);
        m_deviceRateRefused = true;
        return false;
    }
    // Set before the stream starts: the data callback reads it without a lock.
    m_deviceRate = rate != static_cast<int32_t>(m_sampleRate) ? rate : 0;
    if (m_deviceRate != 0) {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        m_converter.Reset(m_sampleRate, static_cast<uint32_t>(m_deviceRate));
    }
    m_aaudio = stream;
    m_aaudioLost.store(false, std::memory_order_release);
    m_lastPullMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    if (!m_background) {
        res = AAudioStream_requestStart(stream);
        if (res != AAUDIO_OK) {
            RT_LOGF(RT_TAG_AUDIO, "AAudio start (%s) failed: %s\n", PerfModeName(mode),
                    AAudio_convertResultToText(res));
            CloseAAudioLocked();
            return false;
        }
    }
    // The device buffer starts at two bursts (BASARA_AUDIO_BURSTS), the latency of the SDL path before it
    // (the default is the whole 4096-frame capacity: 128 ms at 32 kHz, audibly late), and grows a burst
    // per underrun.
    const int32_t burst = AAudioStream_getFramesPerBurst(stream);
    if (burst > 0) {
        AAudioStream_setBufferSizeInFrames(stream, burst * BurstsWanted());
    }
    m_bufferWanted = AAudioStream_getBufferSizeInFrames(stream);
    m_lastXruns = AAudioStream_getXRunCount(stream);
    RT_LOGF(RT_TAG_AUDIO, "AAudio output: %d Hz, %s (asked %s), %s%s, burst %d, buffer %d of %d frames, usage %s\n",
            AAudioStream_getSampleRate(stream), PerfModeName(AAudioStream_getPerformanceMode(stream)),
            PerfModeName(mode),
            AAudioStream_getSharingMode(stream) == AAUDIO_SHARING_MODE_EXCLUSIVE ? "exclusive" : "shared",
            exclusive ? " (asked exclusive)" : "", AAudioStream_getFramesPerBurst(stream),
            AAudioStream_getBufferSizeInFrames(stream), AAudioStream_getBufferCapacityInFrames(stream),
            usage == AAUDIO_USAGE_MEDIA ? "media" : "game");
    if (m_deviceRate != 0) {
        RT_LOGF(RT_TAG_AUDIO, "AAudio: the game's %u Hz converted to the device's %d Hz for the low-latency path\n",
                m_sampleRate, m_deviceRate);
    }
    return true;
}

// Low latency first; some devices refuse the fast path at start (ARMSX2 saw Adreno phones fail the
// start with a disconnect), so retry once, then fall back to the shared slow path. A reopen keeps the
// mode that worked.
bool AudioBackend::OpenAAudioLocked() {
    // The device's own rate first: at the game's 32 kHz every phone so far was refused the
    // low-latency path ("none (asked low latency)") and played through the normal mixer, its sound
    // well behind the picture. Opened but refused again: the 32 kHz path below, as before.
    m_deviceRate = 0;
    if (m_aaudioMode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY && DeviceRateWanted()) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            m_deviceRateRefused = false;
            if (TryOpenAAudioLocked(AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, true)) {
                return true;
            }
            if (m_deviceRateRefused) {
                break;
            }
            SDL_Delay(60);
        }
        m_deviceRate = 0;
    }
    const aaudio_performance_mode_t modes[] = {AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, AAUDIO_PERFORMANCE_MODE_NONE};
    for (const aaudio_performance_mode_t mode : modes) {
        if (mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY && m_aaudioMode != mode) {
            continue;
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (TryOpenAAudioLocked(mode)) {
                m_aaudioMode = mode;
                return true;
            }
            SDL_Delay(60);
        }
    }
    RT_LOG(RT_TAG_AUDIO) << "AAudio: every open failed, audio is silent" << std::endl;
    return false;
}

// How far the sound is behind the game, logged 10 s after the first push and then every minute:
// what the device holds (AAudio's timestamp: frames written and not yet heard, which includes a
// Bluetooth headset's delay where the system reports it) plus the stretcher's backlog.
void AudioBackend::LogLatencyLocked() {
    const uint64_t now = SDL_GetTicks();
    if (m_aaudio == nullptr || m_background) {
        return;
    }
    if (m_nextLatencyLogMs == 0) {
        m_nextLatencyLogMs = now + 10000;
    }
    if (now < m_nextLatencyLogMs) {
        return;
    }
    m_nextLatencyLogMs = now + 60000;
    int64_t position = 0;
    int64_t timeNs = 0;
    const int32_t rate = AAudioStream_getSampleRate(m_aaudio);
    if (rate <= 0 || AAudioStream_getTimestamp(m_aaudio, CLOCK_MONOTONIC, &position, &timeNs) != AAUDIO_OK) {
        return;
    }
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const int64_t nowNs = static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
    const double heard = static_cast<double>(position) + static_cast<double>(nowNs - timeNs) * rate / 1e9;
    const double deviceMs = (static_cast<double>(AAudioStream_getFramesWritten(m_aaudio)) - heard) * 1000.0 / rate;
    float stretchMs = 0.0f;
    float marginMs = 0.0f;
    uint32_t gaps = 0;
    uint32_t trims = 0;
    uint32_t quick = 0;
    {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        stretchMs = m_stretcher.BufferedMs();
        marginMs = m_stretcher.TrimMarginMs();
        gaps = m_stretcher.GapsTotal();
        trims = m_stretcher.TrimsTotal();
        quick = m_stretcher.QuickRestartsTotal();
    }
    // Gaps and trims since the last line: a trimmed backlog that still runs dry shows as gaps here (the
    // quick ones restarted at its margin), and its margin grows when an untrimmed one would have lasted
    // (BASARA_AUDIO_TRIM=0, BASARA_AUDIO_TRIM_MS=n, BASARA_AUDIO_TRIM_START_MS=n and
    // BASARA_AUDIO_QUICK_RESTART=0 to compare).
    RT_LOGF(RT_TAG_AUDIO, "latency: sound about %.0f ms behind the game (device %.0f ms, stretcher %.0f ms), %s at %d Hz, "
            "buffer %d frames; stretcher %u gaps (%u quick), %u trims, margin %.0f ms\n", deviceMs + stretchMs,
            deviceMs, stretchMs, PerfModeName(AAudioStream_getPerformanceMode(m_aaudio)), rate,
            AAudioStream_getBufferSizeInFrames(m_aaudio), gaps >= m_latencyGaps ? gaps - m_latencyGaps : gaps,
            quick >= m_latencyQuick ? quick - m_latencyQuick : quick,
            trims >= m_latencyTrims ? trims - m_latencyTrims : trims, marginMs);
    m_latencyGaps = gaps;
    m_latencyTrims = trims;
    m_latencyQuick = quick;
}

// Device underruns since the last look, each growing the device buffer a burst (it starts at two). Run
// from the push path every half second: from the fps log alone (TakeStats), only BASARA_LOG_FPS builds
// ever grew it, and an underrunning phone otherwise crackled at two bursts for the whole session.
void AudioBackend::CountXrunsLocked() {
    if (m_aaudio == nullptr) {
        return;
    }
    // A buffer larger than this side set, with no underrun to grow it and no reopen: the system resized it
    // (vivo I2405, Android 17, pgo6: 1280 -> 4096 frames mid-battle, the sound 35 -> 185 ms in the device
    // for the rest of the session). Set back; a route that needs more underruns and grows it below.
    if (const int32_t size = AAudioStream_getBufferSizeInFrames(m_aaudio);
        m_bufferWanted > 0 && size > m_bufferWanted && KeepBufferWanted()) {
        const int32_t back = AAudioStream_setBufferSizeInFrames(m_aaudio, m_bufferWanted);
        if (m_bufferResets++ < 8) {
            RT_LOGF(RT_TAG_AUDIO, "AAudio: the system enlarged the device buffer to %d frames; set back to %d "
                    "(BASARA_AUDIO_KEEP_BUFFER=0 keeps it)\n", size, back);
        }
    }
    const int32_t xruns = AAudioStream_getXRunCount(m_aaudio);
    const uint32_t fresh = xruns > m_lastXruns ? static_cast<uint32_t>(xruns - m_lastXruns) : 0;
    m_lastXruns = xruns;
    if (fresh == 0) {
        return;
    }
    m_statXruns += fresh;
    const int32_t burst = AAudioStream_getFramesPerBurst(m_aaudio);
    const int32_t size = AAudioStream_getBufferSizeInFrames(m_aaudio);
    const int32_t grown = AAudioStream_setBufferSizeInFrames(m_aaudio, size + std::max(burst, 1));
    if (grown > size) {
        m_bufferWanted = grown;
        RT_LOGF(RT_TAG_AUDIO, "AAudio: %u underruns, device buffer %d -> %d frames\n", fresh, size, grown);
    }
}

void AudioBackend::CloseAAudioLocked() {
    if (m_aaudio != nullptr) {
        AAudioStream_requestStop(m_aaudio);
        AAudioStream_close(m_aaudio);
        m_aaudio = nullptr;
    }
}
#endif

bool AudioBackend::OpenOutputLocked() {
#if defined(__ANDROID__)
    if (m_useAAudio) {
        if (OpenAAudioLocked()) {
            return true;
        }
        RT_LOG(RT_TAG_AUDIO) << "AAudio unusable: falling back to SDL audio" << std::endl;
        m_useAAudio = false;
    }
#endif
    m_stream = OpenStreamLocked(m_spec);
    return m_stream != nullptr;
}

void AudioBackend::CloseOutputLocked() {
#if defined(__ANDROID__)
    CloseAAudioLocked();
#endif
    if (m_stream) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
}

// The app leaving the screen pauses the output, so a backgrounded game does not keep the device
// playing silence (and awake); coming back restarts it, or reopens it when the system took the
// device away in the meantime (ARMSX2 issues #333/#825).
void AudioBackend::SetBackgroundLocked(bool background) {
    if (m_background == background) {
        return;
    }
    m_background = background;
#if defined(__ANDROID__)
    if (!m_useAAudio) {
        return;
    }
    if (background) {
        if (m_aaudio != nullptr && AAudioStream_requestPause(m_aaudio) != AAUDIO_OK) {
            AAudioStream_requestStop(m_aaudio);
        }
        return;
    }
    m_lastPullMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    if (m_aaudio == nullptr || m_aaudioLost.load(std::memory_order_acquire) ||
        AAudioStream_requestStart(m_aaudio) != AAUDIO_OK) {
        RT_LOG(RT_TAG_AUDIO) << "AAudio: restart after background failed, reopening" << std::endl;
        CloseAAudioLocked();
        OpenAAudioLocked();
    }
    OutputRestartedLocked();
#endif
}

// The output starts pulling again before the game pushes (the game resumes at its next retrace): a gap
// then is no sign of a thin trim margin.
void AudioBackend::OutputRestartedLocked() {
    if (m_stretch) {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        m_stretcher.Interrupted();
    }
}

bool SDLCALL AudioBackend::LifecycleWatch(void* userdata, SDL_Event* event) {
    auto* self = static_cast<AudioBackend*>(userdata);
    if (event->type == SDL_EVENT_DID_ENTER_BACKGROUND || event->type == SDL_EVENT_WILL_ENTER_FOREGROUND) {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        if (self->m_initialized) {
            self->SetBackgroundLocked(event->type == SDL_EVENT_DID_ENTER_BACKGROUND);
        }
    }
    return true;
}

SDL_AudioStream* AudioBackend::OpenStreamLocked(const SDL_AudioSpec& spec) {
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                                        m_stretch ? &AudioBackend::PullCallback : nullptr, this);
    if (!stream) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_OpenAudioDeviceStream failed: " << SDL_GetError() << std::endl;
        return nullptr;
    }

    if (!SDL_ResumeAudioStreamDevice(stream)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_ResumeAudioStreamDevice failed: " << SDL_GetError() << std::endl;
        SDL_DestroyAudioStream(stream);
        return nullptr;
    }

    if (!SDL_SetAudioStreamGain(stream, EffectiveGainLocked())) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_SetAudioStreamGain failed: " << SDL_GetError() << std::endl;
        SDL_DestroyAudioStream(stream);
        return nullptr;
    }
    m_lastPullMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    return stream;
}

bool AudioBackend::EnsureInitializedLocked(uint32_t sampleRate, uint32_t channels) {
    if (m_initialized && m_sampleRate == sampleRate && m_channels == channels) {
        return true;
    }

    CloseOutputLocked();

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: " << SDL_GetError() << std::endl;
        return false;
    }

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = static_cast<int>(channels);
    spec.freq = static_cast<int>(sampleRate);

    m_stretch = channels == 2 && StretchWanted();
    if (m_stretch) {
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        m_stretcher.SetTrim(TrimWanted(), TrimMarginWantedMs(), TrimStartWantedMs(), QuickRestartWanted());
        m_stretcher.Reset(sampleRate);
    }
#if defined(__ANDROID__)
    m_useAAudio = m_stretch && DirectAAudioWanted();
    // Recording-friendly (ARMSX2): low latency can take the MMAP path, which writes past the mixer a
    // screen recording taps, so the video is silent with no error anywhere. None stays on the mixer.
    if (const char* rec = std::getenv("BASARA_AUDIO_RECORDABLE"); rec != nullptr && std::strcmp(rec, "1") == 0) {
        m_aaudioMode = AAUDIO_PERFORMANCE_MODE_NONE;
        RT_LOG(RT_TAG_AUDIO) << "recording-friendly audio: performance mode none" << std::endl;
    }
#endif
    RT_LOGF(RT_TAG_AUDIO, "output %u Hz, %s, %s\n", sampleRate,
            m_stretch ? "time stretching on" : "time stretching off (BASARA_AUDIO_STRETCH=0)",
            m_useAAudio ? "AAudio direct" : "SDL audio");

    m_spec = spec;
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_gain.store(EffectiveGainLocked(), std::memory_order_relaxed);
    if (!OpenOutputLocked()) {
        return false;
    }
    m_initialized = true;
    return true;
}

bool AudioBackend::Init(uint32_t sampleRate, uint32_t channels) {
    // Added outside m_mutex: SDL calls the watch under its own lock, and the watch takes m_mutex.
    if (!m_watching) {
        m_watching = SDL_AddEventWatch(&AudioBackend::LifecycleWatch, this);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    return EnsureInitializedLocked(sampleRate, channels);
}

void AudioBackend::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    CloseOutputLocked();
    if (m_initialized) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    m_initialized = false;
    m_sampleRate = 0;
    m_channels = 0;
    m_reportedDroppedBlock = false;
    m_convertBuffer.clear();
}

uint32_t AudioBackend::QueueLimitBytesLocked() const {
    // A cap, not a target: the queue normally sits near 70 ms. A slow phone (Helio G99 in a
    // crowded battle) hands over audio in bursts, and a 120 ms cap dropped dozens of blocks a second.
    constexpr uint32_t queueMs = 200;

    const uint64_t bytesPerSecond = static_cast<uint64_t>(m_spec.freq) *
                                    static_cast<uint64_t>(m_spec.channels) *
                                    sizeof(int16_t);
    return static_cast<uint32_t>((bytesPerSecond * queueMs) / 1000u);
}

bool AudioBackend::QueueHasCapacityLocked(int incomingBytes) {
    if (!m_stream) {
        return false;
    }
    const int queued = SDL_GetAudioStreamQueued(m_stream);
    if (queued < 0) {
        return true;
    }
    ++m_statPushes;
    m_statEmpty += queued == 0 ? 1 : 0;
    m_statMinQueued = m_statMinQueued < 0 ? queued : std::min(m_statMinQueued, queued);
    const uint32_t maxQueued = QueueLimitBytesLocked();
    if (static_cast<uint64_t>(queued) + static_cast<uint64_t>(std::max(incomingBytes, 0)) > maxQueued) {
        ++m_statDropped;
        // Match Dolphin's FIFO overflow behavior: preserve the continuous audio
        // already queued and discard the new block.  Clearing SDL's entire
        // stream creates an audible discontinuity (the severe crackle seen when
        // VI-batched DMA briefly outran playback).
        // A drop is audible; report the first one so it is not invisible.
        if (!m_reportedDroppedBlock) {
            m_reportedDroppedBlock = true;
            RT_LOG(RT_TAG_AUDIO) << "output queue full (" << queued << "/" << maxQueued
                      << " bytes); dropping blocks to preserve continuity" << std::endl;
        }
        return false;
    }
    m_statPushedBytes += static_cast<uint64_t>(std::max(incomingBytes, 0));
    return true;
}

void AudioBackend::ReopenIfStalledLocked() {
    if (m_background) {
        return;  // paused on purpose: nothing pulls
    }
    const uint64_t now = SDL_GetTicks();
#if defined(__ANDROID__)
    if (m_useAAudio && m_aaudioLost.load(std::memory_order_acquire) && now - m_lastReopenMs >= 500) {
        m_lastReopenMs = now;
        ++m_statReopens;
        RT_LOG(RT_TAG_AUDIO) << "AAudio output disconnected: reopening" << std::endl;
        CloseAAudioLocked();
        OpenAAudioLocked();
        OutputRestartedLocked();
        return;
    }
#endif
    // The audio thread can store a pull time later than `now`: never subtract past zero.
    const uint64_t lastPull = m_lastPullMs.load(std::memory_order_relaxed);
    if (now <= lastPull || now - lastPull < kStalledPullMs || now - m_lastReopenMs < kReopenIntervalMs) {
        return;
    }
    m_lastReopenMs = now;
    ++m_statReopens;
    RT_LOGF(RT_TAG_AUDIO, "output stalled (no pull for %llu ms): reopening the audio device\n",
            static_cast<unsigned long long>(now - lastPull));
    CloseOutputLocked();
    OpenOutputLocked();
    OutputRestartedLocked();
}

bool AudioBackend::PushFramesLocked(const int16_t* frames, size_t frameCount) {
    const int lenBytes = static_cast<int>(frameCount * 2 * sizeof(int16_t));
    if (m_stretch) {
        ReopenIfStalledLocked();
#if defined(__ANDROID__)
        LogLatencyLocked();
        if (const uint64_t now = SDL_GetTicks(); now >= m_nextXrunCheckMs) {
            m_nextXrunCheckMs = now + 500;
            CountXrunsLocked();
        }
#endif
        std::lock_guard<std::mutex> lock(m_stretchMutex);
        m_stretcher.Push(frames, frameCount);
        ++m_statPushes;
        m_statPushedBytes += static_cast<uint64_t>(lenBytes);
        return true;
    }
    if (!QueueHasCapacityLocked(lenBytes)) {
        return true;
    }
    if (!SDL_PutAudioStreamData(m_stream, frames, lenBytes)) {
        RT_LOG(RT_TAG_AUDIO) << "SDL_PutAudioStreamData failed: " << SDL_GetError() << std::endl;
        return false;
    }
    return true;
}

AudioBackend::Stats AudioBackend::TakeStats() {
    std::lock_guard<std::mutex> lock(m_mutex);
    Stats stats;
    const double bytesPerMs = m_spec.freq * m_spec.channels * sizeof(int16_t) / 1000.0;
    stats.stretching = m_stretch;
    stats.pushes = m_statPushes;
    stats.reopens = m_statReopens;
#if defined(__ANDROID__)
    CountXrunsLocked();
    stats.xruns = m_statXruns;
    m_statXruns = 0;
#endif
    if (m_stretch) {
        std::lock_guard<std::mutex> stretchLock(m_stretchMutex);
        const AudioStretcher::Stats s = m_stretcher.TakeStats();
        stats.empty = s.gaps;
        stats.dropped = s.skips;
        stats.minQueuedMs = s.minBacklogMs;
        stats.playedMs = s.playedMs;
        stats.minTempo = s.minTempo;
        stats.maxTempo = s.maxTempo;
        if (bytesPerMs > 0) {
            stats.pushedMs = static_cast<float>(m_statPushedBytes / bytesPerMs);
        }
    } else {
        stats.empty = m_statEmpty;
        stats.dropped = m_statDropped;
        if (bytesPerMs > 0) {
            stats.minQueuedMs = m_statMinQueued < 0 ? -1.0f : static_cast<float>(m_statMinQueued / bytesPerMs);
            stats.pushedMs = static_cast<float>(m_statPushedBytes / bytesPerMs);
        }
    }
    m_statPushes = m_statEmpty = m_statDropped = m_statReopens = 0;
    m_statMinQueued = -1;
    m_statPushedBytes = 0;
    return stats;
}

bool AudioBackend::PushWiiAiSamplesBE16(const uint8_t* data, size_t bytes) {
    if (!data || bytes == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized) {
        return false;
    }

    const size_t sampleCount = bytes / sizeof(int16_t);
    if (sampleCount == 0) {
        return false;
    }

    if (m_convertBuffer.size() < sampleCount) {
        m_convertBuffer.resize(sampleCount);
    }

    const size_t frameCount = sampleCount / 2;
    for (size_t frame = 0; frame < frameCount; ++frame) {
        const size_t rightOffset = frame * 4;
        const size_t leftOffset = rightOffset + 2;
        const uint16_t right = static_cast<uint16_t>(data[rightOffset]) << 8 |
                               static_cast<uint16_t>(data[rightOffset + 1]);
        const uint16_t left = static_cast<uint16_t>(data[leftOffset]) << 8 |
                              static_cast<uint16_t>(data[leftOffset + 1]);
        m_convertBuffer[frame * 2] = static_cast<int16_t>(left);
        m_convertBuffer[frame * 2 + 1] = static_cast<int16_t>(right);
    }

    return PushFramesLocked(m_convertBuffer.data(), frameCount);
}

bool AudioBackend::PushSamplesLE16(const int16_t* samples, size_t sampleCount) {
    if (!samples || sampleCount == 0) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized) {
        return false;
    }

    return PushFramesLocked(samples, sampleCount / 2);
}
