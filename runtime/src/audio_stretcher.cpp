#include "audio_stretcher.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kMinTempo = 0.15f;
constexpr float kMaxTempo = 2.5f;
// Per 20 ms segment: about 100 ms to follow a change in the game's speed. The guest pushes in
// VI-batched bursts, so the backlog swings by a frame's worth of audio even at full speed; the dead
// band keeps those swings at tempo 1 (no splices at all).
constexpr float kTempoSmoothing = 0.2f;
// The game's audio rate (input per real time) is measured over the last two seconds: a slow phone
// (OPPO A54) delivers in lumps up to 250 ms apart, which swung a 400 ms average past the dead band at
// full speed, and the tempo went 0.8-1.24 in 40% of its full-rate seconds (heard as a warble in movies).
constexpr int64_t kRateWindowMs = 2000;
// The backlog the decisions read, averaged over about 200 ms: between two lumps it drains by a whole
// lump, and acting on that swing stretched audio that was arriving at full rate.
constexpr float kBacklogSmoothing = 0.1f;
// The largest lump lately is held for about 15 s: on a slow phone the long ones come every several
// seconds, and a cushion that shrank in between ran dry at the next (OPPO A54 movies).
constexpr float kBurstDecay = 0.999f;
// A phone whose lumps are hitches (a load, a long frame) holds its cushion only about a second past one: held for
// 15 s, one load on a Poco X6 kept the sound 140-165 ms behind the picture (1.0.7-dev18test2, the latency line).
// Lumps over two segments (40 ms) counted with a 4 s memory: about one every 2.7 s or more is a slow phone's
// regular delivery (OPPO A54: lumps 70-250 ms apart), which keeps the long hold.
constexpr float kBurstFastDecay = 0.98f;
constexpr float kLumpDecay = 0.995f;
constexpr float kRegularLumps = 1.5f;
constexpr float kPullDecay = 0.995f;
constexpr float kTempoDeadBand = 0.12f;
// Trimming: the start cushion (need + 40 ms or more) stays forever at tempo 1, since input and output
// then run at the same rate: 64-82 ms of the 95-113 ms the sound trailed the game on a garnet whose
// AAudio path added only 30 ms (the latency line, 2026-12-15). Twenty seconds of tempo-1 play show the
// lowest the backlog ran (hitches, lumps, device bursts all in it); what stayed above that plus the
// margin (8 ms by default, and half the spread between the calmest second and the worst) is spliced
// out, once a second at most (shorter windows kept trimming deeper as a hitch left them, and the next
// one ran dry). A gap in a trimmed backlog adds 12 ms to the margin (up to 64), which wears off at 1 ms a
// minute, but only when the input came back before an untrimmed backlog would have run dry too: on a Poco
// F4 (pgo5 logs, 2026-12-15) the gaps that taught the margin 24 ms each came with loads (150-660 ms
// without a pump) and the app leaving the screen, which no margin bridges, and the sound stayed ~80 ms
// behind for the rest of the session. A session also starts with 12 ms more margin
// (BASARA_AUDIO_TRIM_START_MS), worn off the same way: the first 20 s are menus, smoother than any
// battle, and the first long frame of the first battle ran a backlog trimmed to them dry.
constexpr size_t kSlackSeconds = 20;
constexpr int64_t kLearnedStepMs = 12;
constexpr int64_t kLearnedMaxMs = 64;
constexpr int64_t kLearnedWearSeconds = 60;

int16_t ToSample(float value) {
    return static_cast<int16_t>(std::clamp(std::lround(value), -32768L, 32767L));
}

} // namespace

void AudioStretcher::Reset(uint32_t sampleRate) {
    m_rate = sampleRate;
    m_hop = std::max<int64_t>(1, sampleRate * 20 / 1000);
    m_overlap = std::max<int64_t>(1, sampleRate * 6 / 1000);
    m_search = std::max<int64_t>(1, sampleRate * 8 / 1000);
    // A segment reads up to m_search past the analysis position, and the overlap after it stays in the
    // buffer so running dry can always fade out instead of cutting off.
    m_need = m_search + m_hop + m_overlap;
    m_target = sampleRate * 40 / 1000;
    m_maxBacklog = sampleRate / 2;
    m_in.clear();
    m_nominal = 0.0;
    m_cont = 0;
    m_playing = false;
    m_tempo = 1.0f;
    m_inputRate = 1.0f;
    m_rateHops.assign(static_cast<size_t>(std::max<int64_t>(1, kRateWindowMs * sampleRate / 1000 / m_hop)), m_hop);
    m_rateAt = 0;
    m_rateSum = m_hop * static_cast<int64_t>(m_rateHops.size());  // full rate until measured
    m_avgBacklog = 0.0f;
    m_pushedFrames = 0;
    m_burstPeak = 0.0f;
    m_burstFast = 0.0f;
    m_lumpRate = 0.0f;
    m_pullPeak = 0.0f;
    m_draining = false;
    m_out.clear();
    m_outPos = 0;
    m_stats = {};
    m_statsFresh = true;
    m_passLeft = 0;
    m_bucketSegments = std::max<int64_t>(1, sampleRate / m_hop);
    m_trimMin = std::max<int64_t>(1, sampleRate * 4 / 1000);
    m_trimLearned = static_cast<int64_t>(static_cast<float>(sampleRate) * m_trimStartMs / 1000.0f);
    m_trimmed = false;
    m_slackMins.assign(kSlackSeconds, 0);
    ForgetSlack();
    m_sinceTrim = 0;
    m_cleanSegments = 0;
    m_trimSpread = 0;
    m_trimDebt = 0;
    m_lessonPending = false;
    m_lessonDebt = 0;
    m_lessonDry = 0;
    m_noLessons = 0;
    m_quickRestart = false;
    m_gapsTotal = 0;
    m_trimsTotal = 0;
    m_quickRestartsTotal = 0;
    SetTrim(m_trimEnabled, m_trimMarginMs, m_trimStartMs, m_quickRestartEnabled);
}

void AudioStretcher::SetTrim(bool enabled, float marginMs, float startMs, bool quickRestart) {
    m_trimEnabled = enabled;
    m_trimMarginMs = std::max(0.0f, marginMs);
    m_trimStartMs = std::max(0.0f, startMs);
    m_quickRestartEnabled = quickRestart;
    m_trimBase = static_cast<int64_t>(static_cast<float>(m_rate) * m_trimMarginMs / 1000.0f);
}

float AudioStretcher::TrimMarginMs() const {
    return m_rate == 0 ? 0.0f
                       : static_cast<float>(m_trimBase + m_trimLearned) * 1000.0f / static_cast<float>(m_rate);
}

void AudioStretcher::ForgetSlack() {
    m_slackFilled = 0;
    m_slackAt = 0;
    m_slackNow = INT64_MAX;
    m_slackSegments = 0;
}

// Called by Pull while playing: the input past the continuation plus the output made, less the overlap a
// fade-out keeps and this pull, is what could have been missing without a gap.
void AudioStretcher::NoteSlack(size_t frameCount) {
    if (!m_playing) {
        return;
    }
    const int64_t made = static_cast<int64_t>((m_out.size() - m_outPos) / 2);
    const int64_t slack = made + static_cast<int64_t>(m_in.size() / 2) - m_cont - m_overlap -
                          static_cast<int64_t>(frameCount);
    m_slackNow = std::min(m_slackNow, slack);
}

// A segment starts: tempo-1 segments count toward the seconds the slack is judged over, a splice (the
// tempo at work) starts them over.
void AudioStretcher::NextSlackBucket(bool passthrough) {
    if (!passthrough) {
        ForgetSlack();
        return;
    }
    ++m_sinceTrim;
    if (m_trimLearned > 0 && ++m_cleanSegments >= kLearnedWearSeconds * m_bucketSegments) {
        m_cleanSegments = 0;
        m_trimLearned = std::max<int64_t>(0, m_trimLearned - m_rate / 1000);
    }
    if (++m_slackSegments < m_bucketSegments) {
        return;
    }
    m_slackMins[m_slackAt] = m_slackNow;
    m_slackAt = (m_slackAt + 1) % m_slackMins.size();
    m_slackFilled = std::min(m_slackFilled + 1, m_slackMins.size());
    m_slackNow = INT64_MAX;
    m_slackSegments = 0;
}

// At the start of a tempo-1 segment: splice out what the last seconds never needed, a crossfade from the
// continuation into the best-matching start at most that far ahead, keeping the fade-out overlap after it.
bool AudioStretcher::Trim() {
    if (!m_trimEnabled || m_slackFilled < m_slackMins.size() || m_sinceTrim < m_bucketSegments) {
        return false;
    }
    // Half the spread between the calmest second and the worst on top of the margin: a phone whose
    // hitches already reach that deep keeps more against the next, a steady one keeps little.
    int64_t lowest = m_slackNow;
    int64_t calmest = INT64_MIN;
    for (const int64_t slack : m_slackMins) {
        lowest = std::min(lowest, slack);
        calmest = std::max(calmest, slack);
    }
    const int64_t room = static_cast<int64_t>(m_in.size() / 2) - m_cont - 2 * m_overlap;
    const int64_t spread = (calmest - lowest) / 2;
    const int64_t want = std::min(lowest - m_trimBase - m_trimLearned - spread, room);
    if (want < m_trimMin) {
        return false;
    }
    m_trimSpread = spread;
    const int64_t hi = m_cont + want;
    Splice(FindSplice(std::max(m_cont + want / 2, hi - 2 * m_search), hi));
    m_trimmed = true;
    ++m_stats.trims;
    ++m_trimsTotal;
    return true;
}

// The other way, for a trimmed backlog whose last second ran below half its margin (a device clock a little
// faster than the game's, or the margin spent on a hitch): repeat up to the search radius, the history
// Compact always keeps behind the continuation, so the margin comes back without a gap.
bool AudioStretcher::Pad() {
    if (!m_trimmed || m_slackFilled == 0 || m_sinceTrim < m_bucketSegments) {
        return false;
    }
    const int64_t margin = m_trimBase + m_trimLearned;
    const int64_t latest = m_slackMins[(m_slackAt + m_slackMins.size() - 1) % m_slackMins.size()];
    const int64_t want = std::min(margin - latest, m_search);
    if (latest * 2 >= margin || want < m_trimMin || m_cont < want ||
        m_cont + m_overlap > static_cast<int64_t>(m_in.size() / 2)) {
        return false;
    }
    const int64_t lo = m_cont - want;
    Splice(FindSplice(lo, lo + want / 2));
    ++m_stats.pads;
    return true;
}

// Crossfades the continuation into input frame c over the overlap and carries on from there; the seconds
// judged keep counting as if the input had always been that much shorter (or longer).
void AudioStretcher::Splice(int64_t c) {
    const size_t start = m_out.size();
    m_out.resize(start + static_cast<size_t>(m_overlap) * 2);
    for (int64_t i = 0; i < m_overlap; ++i) {
        const float w = (static_cast<float>(i) + 0.5f) / static_cast<float>(m_overlap);
        for (int ch = 0; ch < 2; ++ch) {
            const float value = m_in[(m_cont + i) * 2 + ch] * (1.0f - w) + m_in[(c + i) * 2 + ch] * w;
            m_out[start + i * 2 + ch] = ToSample(value);
        }
    }
    const int64_t skipped = c - m_cont;
    m_trimDebt = std::max<int64_t>(0, m_trimDebt + skipped);
    for (int64_t& slack : m_slackMins) {
        slack -= skipped;
    }
    if (m_slackNow != INT64_MAX) {
        m_slackNow -= skipped;
    }
    m_cont = c + m_overlap;
    m_nominal = static_cast<double>(m_cont);
    m_passLeft = m_hop - m_overlap;
    m_sinceTrim = 0;
}

// Copies the tempo-1 segment in progress as far as the input goes, keeping the overlap a fade-out needs
// (a whole segment and its overlap used to be required at once: a gap when input was a little short).
bool AudioStretcher::CarryOn() {
    const int64_t frames =
        std::min(m_passLeft, static_cast<int64_t>(m_in.size() / 2) - m_overlap - m_cont);
    if (frames <= 0) {
        return false;
    }
    m_out.insert(m_out.end(), m_in.begin() + m_cont * 2, m_in.begin() + (m_cont + frames) * 2);
    m_cont += frames;
    m_nominal = static_cast<double>(m_cont);
    m_passLeft -= frames;
    return true;
}

void AudioStretcher::Push(const int16_t* frames, size_t frameCount) {
    m_in.insert(m_in.end(), frames, frames + frameCount * 2);
    m_pushedFrames += static_cast<int64_t>(frameCount);
    if (m_lessonPending) {
        // The input is back: had the backlog not been trimmed, would it have lasted? Then the margin was too
        // thin for this phone; otherwise it was a drought nothing would have bridged (a load, a stopped game).
        m_lessonPending = false;
        if (m_lessonDry < m_lessonDebt) {
            m_trimLearned = std::min(m_trimLearned + m_rate * kLearnedStepMs / 1000, m_rate * kLearnedMaxMs / 1000);
            m_cleanSegments = 0;
        }
    }
}

void AudioStretcher::Interrupted() {
    m_lessonPending = false;
    m_noLessons = m_rate;
}

float AudioStretcher::Mono(int64_t frame) const {
    return static_cast<float>(m_in[frame * 2]) + static_cast<float>(m_in[frame * 2 + 1]);
}

// The start in [lo, hi] whose first m_overlap frames best continue the last segment (normalized
// cross-correlation with the frames that would have followed it).
int64_t AudioStretcher::FindSplice(int64_t lo, int64_t hi) const {
    const int64_t span = hi - lo + m_overlap;
    std::vector<float> mono(static_cast<size_t>(span));
    for (int64_t i = 0; i < span; ++i) {
        mono[i] = Mono(lo + i);
    }
    std::vector<float> ref(static_cast<size_t>(m_overlap));
    for (int64_t i = 0; i < m_overlap; ++i) {
        ref[i] = Mono(m_cont + i);
    }
    float energy = 0.0f;
    for (int64_t i = 0; i < m_overlap; ++i) {
        energy += mono[i] * mono[i];
    }
    int64_t best = m_cont >= lo && m_cont <= hi ? m_cont : lo;
    float bestScore = -1e30f;
    for (int64_t c = 0; c <= hi - lo; ++c) {
        if (c > 0) {
            const float out = mono[c - 1], in = mono[c + m_overlap - 1];
            energy = std::max(0.0f, energy - out * out + in * in);
        }
        float dot = 0.0f;
        for (int64_t i = 0; i < m_overlap; ++i) {
            dot += ref[i] * mono[c + i];
        }
        const float score = dot / std::sqrt(energy + 1.0f);
        if (score > bestScore) {
            bestScore = score;
            best = lo + c;
        }
    }
    return best;
}

void AudioStretcher::SilentSegment() {
    const size_t start = m_out.size();
    m_out.resize(start + static_cast<size_t>(m_hop) * 2, 0);
    const int64_t inFrames = static_cast<int64_t>(m_in.size() / 2);
    if (m_playing && m_cont + m_overlap <= inFrames) {
        // Fade out what would have come next instead of cutting the waveform off.
        for (int64_t i = 0; i < m_overlap; ++i) {
            const float w = 1.0f - (static_cast<float>(i) + 0.5f) / static_cast<float>(m_overlap);
            m_out[start + i * 2] = ToSample(m_in[(m_cont + i) * 2] * w);
            m_out[start + i * 2 + 1] = ToSample(m_in[(m_cont + i) * 2 + 1] * w);
        }
    }
    if (m_playing) {
        ++m_stats.gaps;
        ++m_gapsTotal;
        m_nominal = static_cast<double>(std::min(m_cont, inFrames));  // resume where it stopped
        // A trimmed backlog ran dry: it restarts at its margin rather than after a whole cushion, and whether
        // the margin was too thin is known once input comes back (Push).
        m_quickRestart = m_trimmed;
        if (m_trimmed && m_noLessons <= 0) {
            m_lessonPending = true;
            m_lessonDebt = m_trimDebt;
            m_lessonDry = 0;
        }
    }
    m_playing = false;
    m_passLeft = 0;
    m_trimmed = false;
    ForgetSlack();
}

bool AudioStretcher::MakeSegment() {
    const int64_t inFrames = static_cast<int64_t>(m_in.size() / 2);
    int64_t backlog = inFrames - static_cast<int64_t>(m_nominal);
    bool resync = false;
    if (backlog > m_maxBacklog) {
        m_nominal = static_cast<double>(inFrames - m_need - m_target);
        backlog = m_need + m_target;
        resync = true;
        ++m_stats.skips;
        m_trimmed = false;
        m_trimDebt = 0;
    }
    const float backlogMs = static_cast<float>(backlog) * 1000.0f / static_cast<float>(m_rate);
    m_stats.minBacklogMs = m_stats.minBacklogMs < 0.0f ? backlogMs : std::min(m_stats.minBacklogMs, backlogMs);
    m_avgBacklog = resync ? static_cast<float>(backlog)
                          : m_avgBacklog + (static_cast<float>(backlog) - m_avgBacklog) * kBacklogSmoothing;

    m_rateSum += m_pushedFrames - m_rateHops[m_rateAt];
    m_rateHops[m_rateAt] = m_pushedFrames;
    m_rateAt = (m_rateAt + 1) % m_rateHops.size();
    m_inputRate = static_cast<float>(m_rateSum) / static_cast<float>(m_hop * static_cast<int64_t>(m_rateHops.size()));
    // The largest burst lately (held about 15 s, kBurstDecay): at 30 fps a G99 delivers full-rate audio
    // in lumps big enough to drain a 40 ms cushion between them.
    m_burstPeak = std::max(static_cast<float>(m_pushedFrames), m_burstPeak * kBurstDecay);
    m_burstFast = std::max(static_cast<float>(m_pushedFrames), m_burstFast * kBurstFastDecay);
    m_lumpRate = m_lumpRate * kLumpDecay + (m_pushedFrames > 2 * m_hop ? 1.0f : 0.0f);
    const float burstPeak = m_lumpRate >= kRegularLumps ? m_burstPeak : m_burstFast;
    m_pushedFrames = 0;
    // Between two bursts the backlog drains by about one burst whatever the speed, and a slow game
    // pushes bigger ones (several frames of audio at once): hold a deeper cushion when it runs slow.
    // 40 ms at full speed (less delay behind the picture), the old 60 once the game runs slow.
    const float base = m_inputRate < 1.0f - kTempoDeadBand ? static_cast<float>(m_rate) * 0.06f
                                                           : static_cast<float>(m_target);
    const int64_t cushion = std::min<int64_t>(
        m_maxBacklog / 2,
        static_cast<int64_t>(std::max(base *
                                          std::clamp(1.0f + (1.0f - m_inputRate) * 1.5f, 1.0f, 2.0f),
                                      std::max(burstPeak, m_pullPeak) * 1.25f)));

    if (!m_playing) {
        // Start (or restart after running dry) only with a full backlog, so a slow game does not
        // flicker between sound and silence. A trimmed backlog that ran dry while the game kept its full
        // rate restarts at the level it was trimmed to (its margin, half its spread, a pull and the two
        // overlaps): a lump a little longer than the margin then costs that much silence, not the 74 ms or
        // more of a whole cushion.
        const bool quick = m_quickRestart && m_trimEnabled && m_quickRestartEnabled &&
                           std::fabs(m_inputRate - 1.0f) < kTempoDeadBand;
        const int64_t quickLevel = 2 * m_overlap + static_cast<int64_t>(m_pullPeak) + m_trimBase + m_trimLearned +
                                   m_trimSpread;
        if (backlog < (quick ? std::min(quickLevel, m_need + cushion) : m_need + cushion)) {
            SilentSegment();
            return false;
        }
        // The game is back (after a load, say): taken at full rate, and the average starts from here.
        ForgetSlack();
        std::fill(m_rateHops.begin(), m_rateHops.end(), m_hop);
        m_rateSum = m_hop * static_cast<int64_t>(m_rateHops.size());
        m_avgBacklog = static_cast<float>(backlog);
        const int64_t c = static_cast<int64_t>(m_nominal);
        m_quickRestart = false;
        if (quick && backlog < m_need + cushion) {
            // The fade-in now, the rest of the segment as input allows (CarryOn), trimmed from the start.
            const size_t start = m_out.size();
            m_out.resize(start + static_cast<size_t>(m_overlap) * 2);
            for (int64_t i = 0; i < m_overlap; ++i) {
                const float w = (static_cast<float>(i) + 0.5f) / static_cast<float>(m_overlap);
                m_out[start + i * 2] = ToSample(m_in[(c + i) * 2] * w);
                m_out[start + i * 2 + 1] = ToSample(m_in[(c + i) * 2 + 1] * w);
            }
            m_cont = c + m_overlap;
            m_nominal = static_cast<double>(m_cont);
            m_passLeft = m_hop - m_overlap;
            m_playing = true;
            m_trimmed = true;
            m_trimDebt = m_need + cushion - backlog;
            ++m_stats.quickRestarts;
            ++m_quickRestartsTotal;
            CarryOn();
            return true;
        }
        m_trimDebt = 0;
        const size_t start = m_out.size();
        m_out.resize(start + static_cast<size_t>(m_hop) * 2);
        for (int64_t i = 0; i < m_hop; ++i) {
            const float w = i < m_overlap ? (static_cast<float>(i) + 0.5f) / static_cast<float>(m_overlap) : 1.0f;
            m_out[start + i * 2] = ToSample(m_in[(c + i) * 2] * w);
            m_out[start + i * 2 + 1] = ToSample(m_in[(c + i) * 2 + 1] * w);
        }
        m_cont = c + m_hop;
        m_nominal = static_cast<double>(m_cont);
        m_playing = true;  // m_tempo kept: a slow game restarts at its own pace
        return true;
    }

    // Follow the game's rate, corrected toward a full cushion.
    const float rawFill = static_cast<float>(backlog - m_need) / static_cast<float>(cushion);
    const float fill = std::clamp(rawFill, 0.5f, 2.0f);
    // Whether to stretch at all is judged on the averaged backlog: between two lumps it drains by a
    // whole lump, and acting on that swing stretched audio that was arriving at full rate.
    const float avgFill = (m_avgBacklog - static_cast<float>(m_need)) / static_cast<float>(cushion);
    // At full speed the bursts alone swing the fill by half a cushion or more (a movie on a G81 decodes
    // a picture every other frame): leave those at tempo 1, the stretching was audible as a warble.
    // A backlog past 1.4 cushions (left over from a load) is drained back to about one, instead of
    // sitting there with the voice late behind the picture. The backlog dips half a lump below its
    // average before the next lump: lumps longer than two segments (a slow phone's, 70-250 ms on an
    // OPPO A54) raise its average by their excess, which is no backlog to drain.
    const float halfBurst = 0.5f * burstPeak / static_cast<float>(cushion);
    const float excess = 0.5f * std::max(0.0f, burstPeak - 2.0f * static_cast<float>(m_hop)) / static_cast<float>(cushion);
    if (avgFill >= 1.4f + excess) {
        m_draining = true;
    } else if (avgFill <= 1.05f + excess) {
        m_draining = false;
    }
    // A trimmed backlog sits below what a splice needs to stretch, and the slack it was trimmed to says
    // it is enough at full speed: tempo 1, also while it has no room for a splice (a game slower than
    // real time then runs it dry, and the start below rebuilds the cushion). With room again and the
    // game off its full rate, or past a whole cushion (a catch-up), the rules here apply again.
    if (m_trimmed && (backlog >= m_need + cushion ||
                      (backlog >= m_need && std::fabs(m_inputRate - 1.0f) >= kTempoDeadBand))) {
        m_trimmed = false;
        if (backlog >= m_need + cushion) {
            m_trimDebt = 0;
        }
    }
    if (m_trimmed) {
        m_tempo = 1.0f;
    }
    // Tempo 1 only while that dip still clears the segment's need.
    const bool fullSpeed = m_trimmed || (std::fabs(m_inputRate - 1.0f) < kTempoDeadBand &&
                                         avgFill > std::max(0.3f, halfBurst + 0.15f) && !m_draining);
    const float raw = fullSpeed ? 1.0f : std::clamp(m_inputRate * fill, kMinTempo, kMaxTempo);
    m_tempo += (raw - m_tempo) * kTempoSmoothing;
    const float tempo = std::fabs(m_tempo - 1.0f) < kTempoDeadBand ? 1.0f : m_tempo;
    if (m_statsFresh) {
        m_stats.minTempo = m_stats.maxTempo = tempo;
        m_statsFresh = false;
    }
    m_stats.minTempo = std::min(m_stats.minTempo, tempo);
    m_stats.maxTempo = std::max(m_stats.maxTempo, tempo);

    const size_t start = m_out.size();
    if (tempo == 1.0f && !resync) {
        // Full speed: carry straight on, sample for sample, as far as the input goes (CarryOn; Pull
        // finishes the segment as more arrives), after a trim if the last seconds allow one.
        NextSlackBucket(true);
        m_passLeft = m_hop;
        // A trim leaves at least its margin of slack for this pull, so the crossfade a splice wrote may be
        // all it needs.
        const bool spliced = Trim() || Pad();
        if (!CarryOn() && !spliced) {
            SilentSegment();
            return false;
        }
        return true;
    }
    NextSlackBucket(false);
    m_trimmed = false;

    const int64_t a = static_cast<int64_t>(m_nominal);
    const int64_t lo = std::max<int64_t>(0, a - m_search);
    const int64_t hi = a + m_search;
    if (hi + m_hop + m_overlap > inFrames) {
        SilentSegment();
        return false;
    }
    const int64_t c = FindSplice(lo, hi);
    m_out.resize(start + static_cast<size_t>(m_hop) * 2);
    for (int64_t i = 0; i < m_hop; ++i) {
        for (int ch = 0; ch < 2; ++ch) {
            float value = m_in[(c + i) * 2 + ch];
            if (i < m_overlap) {
                const float w = (static_cast<float>(i) + 0.5f) / static_cast<float>(m_overlap);
                value = m_in[(m_cont + i) * 2 + ch] * (1.0f - w) + value * w;
            }
            m_out[start + i * 2 + ch] = ToSample(value);
        }
    }
    m_cont = c + m_hop;
    m_nominal += static_cast<double>(tempo) * static_cast<double>(m_hop);
    return true;
}

void AudioStretcher::Compact() {
    const int64_t keepFrom = std::min(m_cont, static_cast<int64_t>(m_nominal) - m_search);
    if (keepFrom <= static_cast<int64_t>(m_rate / 4)) {
        return;
    }
    m_in.erase(m_in.begin(), m_in.begin() + keepFrom * 2);
    m_cont -= keepFrom;
    m_nominal -= static_cast<double>(keepFrom);
}

void AudioStretcher::Pull(int16_t* out, size_t frameCount) {
    if (m_rate == 0) {
        std::fill(out, out + frameCount * 2, int16_t{0});
        return;
    }
    // A device on the shared (non low-latency) path pulls a large burst at once (1365 frames = 43 ms
    // at 32 kHz on a Helio G85 with Recording-Friendly Audio). A cushion smaller than one pull runs
    // dry inside it and restarts from silence every few pulls: crackle. Size the cushion to it.
    m_pullPeak = std::max(static_cast<float>(frameCount), m_pullPeak * kPullDecay);
    NoteSlack(frameCount);
    if (m_lessonPending) {
        m_lessonDry += static_cast<int64_t>(frameCount);
    }
    if (m_noLessons > 0) {
        m_noLessons -= static_cast<int64_t>(frameCount);
    }
    while ((m_out.size() - m_outPos) / 2 < frameCount) {
        if (m_passLeft > 0) {
            if (!CarryOn()) {
                // Ran dry inside a tempo-1 segment.
                SilentSegment();
            }
        } else {
            MakeSegment();
        }
        Compact();
    }
    std::copy(m_out.begin() + m_outPos, m_out.begin() + m_outPos + frameCount * 2, out);
    m_outPos += frameCount * 2;
    if (m_outPos * 2 > m_out.size()) {
        m_out.erase(m_out.begin(), m_out.begin() + m_outPos);
        m_outPos = 0;
    }
    m_stats.playedMs += static_cast<float>(frameCount) * 1000.0f / static_cast<float>(m_rate);
}

AudioStretcher::Stats AudioStretcher::TakeStats() {
    Stats stats = m_stats;
    m_stats = {};
    m_statsFresh = true;
    return stats;
}

float AudioStretcher::BufferedMs() const {
    if (m_rate == 0) {
        return 0.0f;
    }
    const double backlog = static_cast<double>(m_in.size() / 2) - m_nominal;
    const double made = static_cast<double>((m_out.size() - m_outPos) / 2);
    return static_cast<float>((std::max(0.0, backlog) + made) * 1000.0 / m_rate);
}

void AudioRateConverter::Reset(uint32_t inRate, uint32_t outRate) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr int taps = 2 * kHalfTaps;
    m_step = static_cast<double>(inRate) / static_cast<double>(outRate);
    // A little under the lower Nyquist: 14.7 kHz for 32 -> 48 kHz (flat to 13 kHz).
    const double cutoff = 0.92 * std::min(1.0, 1.0 / m_step);
    m_table.assign(static_cast<size_t>(kPhases + 1) * taps, 0.0f);
    for (int p = 0; p <= kPhases; ++p) {
        const double frac = static_cast<double>(p) / kPhases;
        double row[taps];
        double sum = 0.0;
        for (int t = 0; t < taps; ++t) {
            // Tap t reads input frame floor(pos) + t - kHalfTaps + 1, x frames from the output position.
            const double x = static_cast<double>(t - kHalfTaps + 1) - frac;
            const double w = x / kHalfTaps;
            const double window = std::fabs(w) >= 1.0 ? 0.0
                                                     : 0.42 + 0.5 * std::cos(kPi * w) + 0.08 * std::cos(2.0 * kPi * w);
            const double arg = kPi * cutoff * x;
            row[t] = (x == 0.0 ? 1.0 : std::sin(arg) / arg) * window;
            sum += row[t];
        }
        for (int t = 0; t < taps; ++t) {
            m_table[static_cast<size_t>(p) * taps + t] = static_cast<float>(row[t] / sum);
        }
    }
    // A silent history before the first input, so the first output frame is the first input frame.
    m_in.assign(static_cast<size_t>(kHalfTaps) * 2, 0.0f);
    m_pos = kHalfTaps;
}

size_t AudioRateConverter::InputNeeded(size_t frameCount) const {
    if (frameCount == 0) {
        return 0;
    }
    const double last = m_pos + static_cast<double>(frameCount - 1) * m_step;
    const int64_t need = static_cast<int64_t>(last) + kHalfTaps + 1;
    const int64_t have = static_cast<int64_t>(m_in.size() / 2);
    return need > have ? static_cast<size_t>(need - have) : 0;
}

void AudioRateConverter::Push(const int16_t* frames, size_t frameCount) {
    const size_t at = m_in.size();
    m_in.resize(at + frameCount * 2);
    for (size_t i = 0; i < frameCount * 2; ++i) {
        m_in[at + i] = static_cast<float>(frames[i]);
    }
}

void AudioRateConverter::Convert(int16_t* out, size_t frameCount) {
    constexpr int taps = 2 * kHalfTaps;
    const int64_t have = static_cast<int64_t>(m_in.size() / 2);
    for (size_t i = 0; i < frameCount; ++i) {
        const int64_t base = static_cast<int64_t>(m_pos);
        if (m_table.empty() || base + kHalfTaps >= have) {
            std::fill(out + i * 2, out + frameCount * 2, int16_t{0});
            break;
        }
        const double phase = (m_pos - static_cast<double>(base)) * kPhases;
        const int p = std::min(static_cast<int>(phase), kPhases - 1);
        const float mix = static_cast<float>(phase - p);
        const float* c0 = &m_table[static_cast<size_t>(p) * taps];
        const float* c1 = c0 + taps;
        const float* src = &m_in[static_cast<size_t>(base - kHalfTaps + 1) * 2];
        float left = 0.0f;
        float right = 0.0f;
        for (int t = 0; t < taps; ++t) {
            const float c = c0[t] + (c1[t] - c0[t]) * mix;
            left += src[t * 2] * c;
            right += src[t * 2 + 1] * c;
        }
        out[i * 2] = ToSample(left);
        out[i * 2 + 1] = ToSample(right);
        m_pos += m_step;
    }
    // Drop the input no later output frame reads, in chunks so the erase stays rare.
    const int64_t drop = static_cast<int64_t>(m_pos) - kHalfTaps + 1;
    if (drop >= 4096) {
        m_in.erase(m_in.begin(), m_in.begin() + drop * 2);
        m_pos -= static_cast<double>(drop);
    }
}
