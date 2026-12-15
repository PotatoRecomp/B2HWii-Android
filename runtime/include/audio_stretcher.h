#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Time stretching for the host output (WSOLA, stereo int16): the device pulls audio at its own rate,
// the game pushes it at the rate it runs. When the game runs slower than real time the output tempo
// follows it down instead of running dry between blocks (the crackle on slow phones); when it catches
// up in a burst the tempo rises instead of dropping blocks. At full speed the tempo is exactly 1 and
// the samples pass through untouched. Not thread-safe: the caller locks.
class AudioStretcher {
public:
    void Reset(uint32_t sampleRate);
    // Full-speed trimming (on unless set off): a backlog that the last seconds never needed is spliced out
    // down to marginMs (plus half how unevenly it ran) above the lowest it ran, so the sound is not held a
    // whole start cushion behind. startMs more margin at the start wears off as play stays clean;
    // quickRestart lets a trimmed backlog that ran dry restart at its margin instead of a whole cushion.
    // Takes effect at the next Reset.
    void SetTrim(bool enabled, float marginMs, float startMs = 12.0f, bool quickRestart = true);
    void Push(const int16_t* frames, size_t frameCount);
    // Writes exactly frameCount stereo frames (silence while there is too little input).
    void Pull(int16_t* out, size_t frameCount);
    // The output was stopped and is starting again (the app back on screen, a reopened device): the game may
    // follow a little later, and a gap meanwhile says nothing about the margin.
    void Interrupted();

    struct Stats {
        uint32_t gaps = 0;   // segments played as silence because input ran out
        uint32_t skips = 0;  // jumps forward over a backlog too long to catch up on
        uint32_t trims = 0;  // splices over a full-speed backlog the last seconds never needed
        uint32_t pads = 0;   // splices repeating a few ms to keep a trimmed backlog's margin
        uint32_t quickRestarts = 0;  // restarts after a trimmed backlog ran dry, at its margin, not a full cushion
        float minBacklogMs = -1.0f;
        float minTempo = 0.0f;
        float maxTempo = 0.0f;
        float playedMs = 0.0f;
    };
    Stats TakeStats();
    // What a push waits before it is heard from the stretcher: the backlog past the analysis position
    // plus the output made but not yet pulled, in ms at the game's rate.
    float BufferedMs() const;
    // The margin trimming keeps now (its base plus what gaps since taught it), in ms.
    float TrimMarginMs() const;
    // Gaps and trims since Reset (TakeStats leaves these alone: the latency line reads them).
    uint32_t GapsTotal() const { return m_gapsTotal; }
    uint32_t TrimsTotal() const { return m_trimsTotal; }
    uint32_t QuickRestartsTotal() const { return m_quickRestartsTotal; }

private:
    bool MakeSegment();
    bool CarryOn();
    void SilentSegment();
    void Compact();
    float Mono(int64_t frame) const;
    int64_t FindSplice(int64_t lo, int64_t hi) const;
    void NoteSlack(size_t frameCount);
    void NextSlackBucket(bool passthrough);
    void ForgetSlack();
    bool Trim();
    bool Pad();
    void Splice(int64_t c);

    uint32_t m_rate = 0;
    int64_t m_hop = 0;      // output frames per segment
    int64_t m_overlap = 0;  // crossfade frames
    int64_t m_search = 0;   // splice search radius, frames
    int64_t m_need = 0;     // input past the analysis position needed for one segment
    int64_t m_target = 0;   // backlog (beyond m_need) held at tempo 1
    int64_t m_maxBacklog = 0;

    std::vector<int16_t> m_in;  // interleaved stereo, frame 0 = oldest kept
    double m_nominal = 0.0;     // analysis position
    int64_t m_cont = 0;         // natural continuation of the last segment
    int64_t m_passLeft = 0;     // frames of the current tempo-1 segment not copied out yet
    bool m_playing = false;
    float m_tempo = 1.0f;
    float m_inputRate = 1.0f;  // input frames per output frame, over the last two seconds
    std::vector<int64_t> m_rateHops;  // input frames of each of the last segments (two seconds' worth)
    size_t m_rateAt = 0;
    int64_t m_rateSum = 0;
    float m_avgBacklog = 0.0f;   // input frames past the analysis position, averaged over the bursts
    int64_t m_pushedFrames = 0;  // since the last segment
    bool m_draining = false;     // a backlog left over from a load being played off at tempo > 1
    float m_burstPeak = 0.0f;    // largest input between two segments lately, frames
    float m_burstFast = 0.0f;    // the same, held about a second (a phone whose lumps are hitches)
    float m_lumpRate = 0.0f;     // lumps over two segments, with a 4 s memory
    float m_pullPeak = 0.0f;     // largest output request lately (device burst), frames

    // Trimming. Slack: what a pull left over past the overlap kept for a fade-out, i.e. how much
    // input could have been missing without a gap; its lowest per second of tempo-1 play is kept for
    // the last few seconds, and a lowest above the margin is input never needed.
    bool m_trimEnabled = true;
    float m_trimMarginMs = 8.0f;       // before half the spread of the seconds judged is added
    float m_trimStartMs = 12.0f;       // more margin at the start (as learned, worn off the same way)
    bool m_quickRestartEnabled = true;
    int64_t m_trimBase = 0;            // margin kept, frames
    int64_t m_trimMin = 0;             // smallest splice worth making, frames
    int64_t m_bucketSegments = 1;      // segments a second
    int64_t m_trimLearned = 0;         // added after a gap in a trimmed backlog, wears off
    bool m_trimmed = false;            // the backlog was trimmed below what stretching needs
    std::vector<int64_t> m_slackMins;  // lowest slack of each of the last seconds
    size_t m_slackFilled = 0;          // seconds of tempo-1 play in m_slackMins since the last reset
    size_t m_slackAt = 0;
    int64_t m_slackNow = 0;            // lowest slack of the second in progress
    int64_t m_slackSegments = 0;       // segments in the second in progress
    int64_t m_sinceTrim = 0;           // segments since the last trim or pad
    int64_t m_cleanSegments = 0;       // trimmed segments since the last gap (wears m_trimLearned off)
    int64_t m_trimSpread = 0;          // the half spread the last trim kept on top of the margin, frames
    // What trimming (and a quick restart) took off the backlog the untrimmed rules would hold, frames. A gap
    // teaches the margin only when the input came back within it: a drought longer than that (a load, the
    // game stopped) would have run the whole cushion dry as well.
    int64_t m_trimDebt = 0;
    bool m_lessonPending = false;      // a trimmed backlog ran dry, judged when input comes back
    int64_t m_lessonDebt = 0;          // m_trimDebt when it ran dry
    int64_t m_lessonDry = 0;           // output frames pulled since
    int64_t m_noLessons = 0;           // output frames left during which a gap teaches nothing (Interrupted)
    bool m_quickRestart = false;       // the last gap ran a trimmed backlog dry: restart at its margin

    std::vector<int16_t> m_out;
    size_t m_outPos = 0;

    Stats m_stats;
    bool m_statsFresh = true;
    uint32_t m_gapsTotal = 0;
    uint32_t m_trimsTotal = 0;
    uint32_t m_quickRestartsTotal = 0;
};

// Sample rate conversion for the host output (stereo int16, windowed sinc, 32 taps): the game mixes at
// 32 kHz, and only the device's own rate (48 kHz on the phones so far) gets AAudio's low-latency path.
// Adds half the filter (16 input frames, 0.5 ms). Not thread-safe: the caller locks.
class AudioRateConverter {
public:
    void Reset(uint32_t inRate, uint32_t outRate);
    // Input frames Push must add before Convert can write frameCount output frames.
    size_t InputNeeded(size_t frameCount) const;
    void Push(const int16_t* frames, size_t frameCount);
    // Writes frameCount frames; silence for any it has no input for.
    void Convert(int16_t* out, size_t frameCount);

private:
    static constexpr int kHalfTaps = 16;
    static constexpr int kPhases = 128;
    std::vector<float> m_table;  // kPhases + 1 rows of 2 * kHalfTaps taps, each row summing to 1
    std::vector<float> m_in;     // interleaved stereo, frame 0 = oldest kept
    double m_pos = 0.0;          // input position of the next output frame
    double m_step = 1.0;         // input frames per output frame
};
