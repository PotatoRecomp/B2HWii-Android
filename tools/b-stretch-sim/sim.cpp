// Host simulator for the output time stretcher (runtime/src/audio_stretcher.cpp): the game pushes 3 ms
// AI blocks from a wall-clock accumulator at pump times, as Audio_HLE_Tick does (150 ms cap, 16 blocks a
// pump), and the device pulls bursts (AAudio's callback, at 32 kHz or through the converter at 48 kHz).
// The reference stretcher (a git revision, renamed RefAudioStretcher) and the working tree's run on the
// same event streams: once with trimming off (output must be sample-identical wherever the reference had
// no gap) and once as shipped. The scenarios are models, not measurements: pump stretches, hitches,
// lumps, stalls, a slow game, and device clocks off by 150 ppm; the f4-* ones follow a Poco F4's steps/s
// log 10 s at a time (long frames without pumps, loads, the app leaving the screen; -calm without the
// last two).
// Build and run (Linux or WSL):  ./run.sh [reference revision=133a886]  [-v] [scenario]
// Columns: the stretcher's backlog (BufferedMs, as the latency line reads it) just before each push after
// 15 s, in ms (mean, 95th percentile, min, max, mean of the second half); gaps, skips, trims, pads and the
// silence the device played, summed over three seeds. GAPLOG=1 prints when each gap and trim happened.
#define AudioStretcher RefAudioStretcher
#define AudioRateConverter RefAudioRateConverter
#include "ref_audio_stretcher.h"
#undef AudioStretcher
#undef AudioRateConverter
#include "audio_stretcher.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

struct Scenario {
    const char* name;
    int devRate;         // device rate; 32000 = no converter
    int burst;           // device frames per callback
    double pumpMs;       // normal pump interval
    double noPumpMaxMs;  // per 16.7 ms frame, a stretch without pumps of U(0, this)
    double hitchEveryS;  // a hitch every ~this many seconds (0 = none)
    double hitchMinMs, hitchMaxMs;
    double lumpMinMs, lumpMaxMs;  // > 0: pumps only every U(min, max) ms (slow phone)
    double stallEveryS;  // a long stall (300 ms) every ~this (0 = none)
    double slowFrom, slowTo, slowRate;  // seconds; game audio at slowRate of real time in [from, to)
    double seconds;
    double ppm = 50.0;   // device clock against the wall clock
    // Frame model from a log (nullptr: 60 fps): the game's steps/s for each 10 s, cycled. A frame is 16.7 ms
    // or, often enough to make that rate, a long one of 22-36 ms, of which longNoPump of it runs without
    // a pump (a busy game thread); short frames keep noPumpMax.
    const float* steps = nullptr;
    int stepsLen = 0;
    double longNoPumpMin = 0, longNoPumpMax = 0;
    double loadEveryS = 0, loadMinMs = 0, loadMaxMs = 0;  // loading stalls: no pumps
    double pauseEveryS = 0, pauseMs = 0;  // the app in the background: no pulls either, the game back up to 60 ms later
    bool pollCap = false;  // a pump's delta capped at 100 ms (ConsumeAudioPollDeltaMicros)
};

struct Result {
    double meanMs = 0, minMs = 1e9, maxMs = 0, p95 = 0;
    uint64_t gaps = 0, skips = 0, trims = 0, pads = 0;
    uint64_t hash = 1469598103934665603ull;
    double silentMs = 0;
    float minTempo = 9, maxTempo = 0;
    double lateMeanMs = 0;  // second half
};

template <typename S, typename C>
Result Run(const Scenario& sc, uint32_t seed, bool verbose, int trim = -1, float margin = 8.0f) {
    S st;
    C conv;
    if constexpr (requires { st.SetTrim(true, 1.0f); }) {
        if (trim >= 0) st.SetTrim(trim != 0, margin);
    }
    st.Reset(32000);
    const bool convert = sc.devRate != 32000;
    if (convert) conv.Reset(32000, sc.devRate);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> U(0.0, 1.0);

    const double devPeriod = static_cast<double>(sc.burst) / (sc.devRate * (1.0 + sc.ppm * 1e-6));
    double nextPull = 0.05;
    double t = 0.0;
    double nextPump = 0.0;
    double acc = 0.0;
    double lastPump = 0.0;
    double frameStart = 0.0;
    double noPumpFrom = 0.0, noPumpTo = 0.0;
    double nextHitch = sc.hitchEveryS > 0 ? sc.hitchEveryS * (0.5 + U(rng)) : 1e30;
    double nextStall = sc.stallEveryS > 0 ? sc.stallEveryS * (0.5 + U(rng)) : 1e30;
    double nextLoad = sc.loadEveryS > 0 ? sc.loadEveryS * (0.5 + U(rng)) : 1e30;
    double nextPause = sc.pauseEveryS > 0 ? sc.pauseEveryS * (0.5 + U(rng)) : 1e30;
    double frameLen = 1 / 60.0;
    double hitchUntil = -1;
    uint64_t sampleIndex = 0;
    std::vector<int16_t> block(96 * 2), pull, convIn;
    std::vector<double> samples;
    double lateSum = 0;
    size_t lateN = 0;
    Result r;
    auto signal = [&](uint64_t i, int ch) {
        const double x = i / 32000.0;
        const double v = 6000 * std::sin(2 * M_PI * 220 * x + ch) + 4000 * std::sin(2 * M_PI * 331 * x) * std::sin(2 * M_PI * 0.7 * x) +
                         2500 * std::sin(2 * M_PI * 997 * x + 0.3 * ch);
        return static_cast<int16_t>(v);
    };
    uint64_t silentFrames = 0;
    uint32_t lastGaps = 0, lastTrims = 0;
    while (t < sc.seconds) {
        // next event
        const double tn = std::min(nextPull, nextPump);
        t = tn;
        if (t == nextPull && t >= nextPause) {
            // The app leaves the screen: the output pauses, the game stops; back, the output restarts
            // first and the game follows within 60 ms.
            const double len = sc.pauseMs / 1000.0 * (0.8 + 0.4 * U(rng));
            nextPull = t + len;
            hitchUntil = std::max(hitchUntil, t + len + 0.06 * U(rng));
            nextPause = t + sc.pauseEveryS * (0.5 + U(rng));
            if constexpr (requires { st.Interrupted(); }) st.Interrupted();
            continue;
        }
        if (t == nextPull) {
            size_t want = sc.burst;
            if (convert) {
                pull.resize(want * 2);
                const size_t need = conv.InputNeeded(want);
                if (need > 0) {
                    convIn.resize(need * 2);
                    st.Pull(convIn.data(), need);
                    conv.Push(convIn.data(), need);
                }
                conv.Convert(pull.data(), want);
            } else {
                pull.resize(want * 2);
                st.Pull(pull.data(), want);
            }
            for (size_t i = 0; i < want; ++i) silentFrames += (pull[i * 2] == 0 && pull[i * 2 + 1] == 0);
            if constexpr (requires { st.GapsTotal(); }) {
                // GAPLOG=1: when each gap and trim happened, the backlog and margin then.
                static const bool gapLog = std::getenv("GAPLOG") != nullptr;
                if (gapLog && (st.GapsTotal() != lastGaps || st.TrimsTotal() != lastTrims)) {
                    std::printf("    seed %u t=%7.2f %s backlog %5.1f ms margin %4.1f ms (gaps %u trims %u)\n", seed, t,
                                st.GapsTotal() != lastGaps ? "GAP " : "trim", st.BufferedMs(), st.TrimMarginMs(),
                                st.GapsTotal(), st.TrimsTotal());
                    lastGaps = st.GapsTotal();
                    lastTrims = st.TrimsTotal();
                }
            }
            for (size_t i = 0; i < want * 2; ++i) r.hash = (r.hash ^ static_cast<uint16_t>(pull[i])) * 1099511628211ull;
            nextPull += devPeriod;
            continue;
        }
        // a pump
        if (t >= frameStart + frameLen) {
            frameStart += frameLen;
            double len = 0;
            if (sc.steps != nullptr) {
                const double mean = 1.0 / sc.steps[static_cast<int>(frameStart / 10.0) % sc.stepsLen];
                const double p = std::clamp((mean - 1 / 60.0) / (0.029 - 1 / 60.0), 0.0, 1.0);
                if (U(rng) < p) {
                    frameLen = 0.022 + 0.014 * U(rng);
                    len = frameLen * (sc.longNoPumpMin + U(rng) * (sc.longNoPumpMax - sc.longNoPumpMin));
                } else {
                    frameLen = 1 / 60.0;
                    len = U(rng) * sc.noPumpMaxMs / 1000.0;
                }
            } else {
                len = U(rng) * sc.noPumpMaxMs / 1000.0;
            }
            noPumpFrom = frameStart + U(rng) * (frameLen - len);
            noPumpTo = noPumpFrom + len;
        }
        bool pumps = true;
        if (t >= noPumpFrom && t < noPumpTo) pumps = false;
        if (t >= nextHitch) {
            hitchUntil = t + (sc.hitchMinMs + U(rng) * (sc.hitchMaxMs - sc.hitchMinMs)) / 1000.0;
            nextHitch = t + sc.hitchEveryS * (0.5 + U(rng));
        }
        if (t >= nextStall) {
            hitchUntil = t + 0.3;
            nextStall = t + sc.stallEveryS * (0.5 + U(rng));
        }
        if (t >= nextLoad) {
            hitchUntil = std::max(hitchUntil, t + (sc.loadMinMs + U(rng) * (sc.loadMaxMs - sc.loadMinMs)) / 1000.0);
            nextLoad = t + sc.loadEveryS * (0.5 + U(rng));
        }
        if (t < hitchUntil) pumps = false;
        if (pumps) {
            double dt = t - lastPump;
            lastPump = t;
            if (sc.pollCap) dt = std::min(dt, 0.1);
            if (t >= sc.slowFrom && t < sc.slowTo) dt *= sc.slowRate;
            acc = std::min(acc + dt, 0.150);
            int blocks = 0;
            while (acc >= 0.003 && blocks < 16) {
                acc -= 0.003;
                ++blocks;
                for (int i = 0; i < 96; ++i) {
                    block[i * 2] = signal(sampleIndex, 0);
                    block[i * 2 + 1] = signal(sampleIndex, 1);
                    ++sampleIndex;
                }
                const double ms = st.BufferedMs();
                if (t > 15.0) {
                    samples.push_back(ms);
                    if (t > sc.seconds / 2) { lateSum += ms; ++lateN; }
                }
                st.Push(block.data(), 96);
            }
        }
        if (sc.lumpMaxMs > 0) {
            nextPump = t + (sc.lumpMinMs + U(rng) * (sc.lumpMaxMs - sc.lumpMinMs)) / 1000.0;
        } else {
            nextPump = t + sc.pumpMs / 1000.0 * (0.7 + 0.6 * U(rng));
        }
        if (verbose && static_cast<int>(t) != static_cast<int>(t - 0.001) && static_cast<int>(t) % 5 == 0) {
            const auto s = st.TakeStats();
            std::printf("  t=%3.0f backlog %.1f ms, gaps %u skips %u tempo %.2f-%.2f\n", t, st.BufferedMs(), s.gaps,
                        s.skips, s.minTempo, s.maxTempo);
            r.gaps += s.gaps;
            r.skips += s.skips;
            if constexpr (requires { s.trims; }) { r.trims += s.trims; r.pads += s.pads; }
        }
    }
    const auto s = st.TakeStats();
    r.gaps += s.gaps;
    r.skips += s.skips;
    if constexpr (requires { s.trims; }) { r.trims += s.trims; r.pads += s.pads; }
    double sum = 0;
    for (double v : samples) { sum += v; r.minMs = std::min(r.minMs, v); r.maxMs = std::max(r.maxMs, v); }
    r.meanMs = samples.empty() ? 0 : sum / samples.size();
    std::sort(samples.begin(), samples.end());
    r.p95 = samples.empty() ? 0 : samples[samples.size() * 95 / 100];
    r.lateMeanMs = lateN ? lateSum / lateN : 0;
    r.silentMs = silentFrames * 1000.0 / sc.devRate;
    return r;
}

// MARGIN=ms: the trim margin (BASARA_AUDIO_TRIM_MS); TRIMONLY=1: only the trimming run.
static float g_margin = 8.0f;
// Steps/s of each 10 s on a Poco F4, pgo5 logs of 2026-12-15: 18-53 (menus, then a battle at 31-60 steps/s,
// frameskip off, GX thread on) and 19-11 (GX thread off, battles mostly at 60 steps/s with 11-12 ms of game
// thread a frame).
static const float kF4Munch[] = {60.1f, 60.1f, 60.1f, 59.2f, 57.8f, 60.0f, 55.7f, 45.2f, 54.9f, 54.3f, 47.9f, 46.0f,
                                 49.1f, 32.1f, 40.0f, 46.8f, 51.0f, 55.3f, 57.7f, 49.9f, 57.6f, 46.9f, 38.0f, 55.1f,
                                 54.2f, 54.9f, 50.1f, 53.0f, 32.2f, 31.3f, 41.6f, 37.0f, 46.0f, 41.2f, 55.6f, 33.5f,
                                 48.4f, 38.7f, 35.2f, 57.3f, 59.8f, 60.0f, 59.9f, 54.4f, 42.3f, 52.6f, 37.7f, 45.1f};
static const float kF4GxOff[] = {58.2f, 58.7f, 60.1f, 60.1f, 60.1f, 59.6f, 54.4f, 60.0f, 45.1f, 59.4f,
                                 60.1f, 58.0f, 54.4f, 40.5f, 59.5f, 59.6f, 60.1f, 60.1f};
static Scenario LogScenario(const char* name, const float* steps, int n, double noPumpMax, double longMin,
                            double longMax, double loadEvery, double pauseEvery) {
    Scenario s{name, 48000, 192, 1.0, noPumpMax, 0, 0, 0, 0, 0, 0, 0, 0, 1, 600};
    s.steps = steps;
    s.stepsLen = n;
    s.longNoPumpMin = longMin;
    s.longNoPumpMax = longMax;
    s.loadEveryS = loadEvery;
    s.loadMinMs = 150;
    s.loadMaxMs = 660;
    s.pauseEveryS = pauseEvery;
    s.pauseMs = 2700;
    s.pollCap = true;
    return s;
}
int main(int argc, char** argv) {
    if (const char* m = std::getenv("MARGIN")) g_margin = std::atof(m);
    const bool verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
    const char* only = argc > 2 && argv[2][0] ? argv[2] : nullptr;
    // name, devRate, burst, pumpMs, noPumpMax, hitchEvery, hitchMin, hitchMax, lumpMin, lumpMax, stallEvery,
    // slowFrom, slowTo, slowRate, seconds
    const Scenario scenarios[] = {
        {"garnet-ll48", 48000, 192, 1.0, 6.0, 2.0, 15, 35, 0, 0, 0, 0, 0, 1, 120},
        {"vivo-none32", 32000, 640, 1.0, 6.0, 2.0, 15, 35, 0, 0, 0, 0, 0, 1, 120},
        {"v2109-lumpy", 48000, 256, 1.0, 0, 0, 0, 0, 5, 40, 0, 0, 0, 1, 120},
        {"smooth-ll48", 48000, 192, 1.0, 2.0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 120},
        {"g85-rec1365", 32000, 1365, 1.0, 6.0, 2.0, 15, 35, 0, 0, 0, 0, 0, 1, 120},
        {"stalls-ll48", 48000, 192, 1.0, 6.0, 2.0, 15, 35, 0, 0, 20, 0, 0, 1, 120},
        {"slow80-ll48", 48000, 192, 1.0, 6.0, 2.0, 15, 35, 0, 0, 0, 40, 80, 0.8, 120},
        {"oppo-lumps", 48000, 192, 1.0, 0, 0, 0, 0, 70, 250, 0, 0, 0, 1, 120},
        {"bighitch-ll48", 48000, 192, 1.0, 6.0, 6.0, 40, 70, 0, 0, 0, 0, 0, 1, 120},
        {"rarehitch-ll48", 48000, 192, 1.0, 4.0, 25.0, 30, 50, 0, 0, 0, 0, 0, 1, 300},
        {"rarehitch-vivo", 32000, 640, 1.0, 4.0, 25.0, 30, 50, 0, 0, 0, 0, 0, 1, 300},
        {"mid-ll48", 48000, 192, 1.0, 10.0, 3.0, 8, 20, 0, 0, 0, 0, 0, 1, 120},
        {"fastdev-ll48", 48000, 192, 1.0, 4.0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 600, 150.0},
        {"slowdev-ll48", 48000, 192, 1.0, 4.0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 600, -150.0},
        {"fastdev-vivo", 32000, 640, 1.0, 4.0, 3.0, 8, 20, 0, 0, 0, 0, 0, 1, 600, 150.0},
        LogScenario("f4-munch", kF4Munch, 48, 8.0, 0.3, 0.8, 150, 300),
        LogScenario("f4-munch-calm", kF4Munch, 48, 8.0, 0.3, 0.8, 0, 0),
        LogScenario("f4-gxoff", kF4GxOff, 18, 14.0, 0.5, 0.9, 150, 300),
        LogScenario("f4-gxoff-calm", kF4GxOff, 18, 14.0, 0.5, 0.9, 0, 0),
    };
    std::printf("%-14s %-6s %7s %7s %7s %7s %7s %5s %5s %5s %5s %8s\n", "scenario", "ver", "mean", "p95", "min", "max",
                "late", "gaps", "skips", "trims", "pads", "silentms");
    for (const Scenario& sc : scenarios) {
        if (only && std::string(only) != sc.name) continue;
        uint64_t refHash[8] = {};
        const int firstVer = std::getenv("TRIMONLY") ? 2 : 0;
        for (int ver = firstVer; ver < 3; ++ver) {
            Result total{};
            const int seeds = 3;
            double mean = 0, p95 = 0, mn = 1e9, mx = 0, late = 0, silent = 0;
            uint64_t gaps = 0, skips = 0, trims = 0, pads = 0;
            bool same = true;
            for (int seed = 1; seed <= seeds; ++seed) {
                const Result r = ver == 0 ? Run<RefAudioStretcher, RefAudioRateConverter>(sc, seed, verbose)
                                          : Run<AudioStretcher, AudioRateConverter>(sc, seed, verbose, ver == 1 ? 0 : 1, g_margin);
                if (ver == 0) refHash[seed] = r.hash; else same = same && r.hash == refHash[seed];
                trims += r.trims; pads += r.pads;
                mean += r.meanMs / seeds; p95 += r.p95 / seeds; late += r.lateMeanMs / seeds;
                mn = std::min(mn, r.minMs); mx = std::max(mx, r.maxMs);
                gaps += r.gaps; skips += r.skips; silent += r.silentMs;
            }
            std::printf("%-14s %-6s %7.1f %7.1f %7.1f %7.1f %7.1f %5llu %5llu %5llu %5llu %8.0f %s\n", sc.name,
                        ver == 0 ? "ref" : ver == 1 ? "notrim" : "trim", mean, p95, mn, mx, late,
                        (unsigned long long)gaps, (unsigned long long)skips, (unsigned long long)trims, (unsigned long long)pads, silent,
                        ver == 0 ? "" : same ? "same-output" : "differs");
        }
    }
}
