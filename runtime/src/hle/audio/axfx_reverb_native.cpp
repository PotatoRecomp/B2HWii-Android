// A native AXFX ReverbHi (Dolby Pro Logic II, four channels) for Basara. The game registers the thunk
// func_80376250 as its AX aux callback; the thunk is a tail call to func_803773E0, the hottest
// translated function in the game: 6.5 % of all the work in the PGO profile of 2026-12-04 and a
// quarter of all the translated game code. The translated version emulates every Gekko
// single-precision operation (a double round trip, the 25-bit fmuls operand rounding, the FPSCR[NI]
// flush check, big-endian loads and stores through the checked flat-memory helpers). This one runs the
// same network (pre-delay, three combs, two all-passes, damping and a per-channel all-pass for L, R,
// Ls and Rs, the early-reflection taps added back, then the Pro Logic II mix) in host float math on
// host pointers. It is SB3Utage's native AXFX ReverbHiExp (same runtime, same proof) fitted to
// Basara's older four-channel callback: the per-channel network is the same, operation for operation;
// Basara's callback has a fourth channel, never writes the input into the early-reflection line (it
// only reads it), and mixes each channel with the sum of the other three times 1/3.
//
// It is meant to give the translated original's bits exactly, not just an inaudibly close result.
// The guest code uses only fmuls, fadds and fsubs (no fused multiply-adds) on single-precision
// values, and for each of those one host float operation rounds exactly as the translated
// double-then-narrow sequence does: a product of two floats is exact in double, so narrowing it
// rounds once; a sum of two floats rounded to double and then to float equals the float sum
// (53 >= 2*24+2 bits) and is exact whenever it is subnormal; and on the game thread FPCR.FZ
// mirrors FPSCR[NI] and flushes before rounding, as the translated flush check does. So Run below
// does the guest's operations in the guest's order, one float operation for each guest fmuls,
// fadds or fsubs, and this file is compiled without fast math and without contraction
// (MKW_PPC_SEMANTIC_RUNTIME_SOURCES in runtime/CMakeLists.txt), because a fused multiply-add or a
// reassociated sum would round differently. Only NaN payloads could still differ (quieting and
// operand order), and reverb audio carries no NaNs. BASARA_REVERB_COMPARE=1 checks all of this on
// the device.
//
// The effect's state stays in guest memory in the game's own layout, so the two versions never
// disagree about it. A block whose buffers are not plain guest RAM, or whose indices are out of
// range, runs the translated original instead.
//
// This one runs unless BASARA_REVERB_NATIVE=0 (env.txt) or BASARA_NO_COUCH_FASTPATHS is set, which
// keep the game's own translated reverb and install nothing; network and deterministic (lockstep)
// play keep it too. BASARA_REVERB_COMPARE=1 runs both on every block from the same input, keeps the
// translated result, and logs once a second how many output samples and delay-line words differ bit
// for bit.
#include "axfx_reverb_native.h"

#include "abi_bridge.h"
#include "det_clock.h"
#include "memory.h"
#include "netplay_session.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// The runtime's unity batches build with -ffast-math, which would contract and reassociate the
// float operations below and lose the bit-exactness without a sound. Refuse to build that way.
#if defined(__FAST_MATH__)
#error "axfx_reverb_native.cpp needs -fno-fast-math -ffp-contract=off (MKW_PPC_SEMANTIC_RUNTIME_SOURCES)"
#endif
#if defined(__clang__)
// Next to -ffp-contract=off: keeps the front end from forming fused multiply-adds should the
// option ever fall back to clang's default (on). It cannot stop -ffp-contract=fast, which fuses in
// the back end whatever the pragmas say; fast math, which implies it, is refused above.
#pragma clang fp contract(off)
#endif

// The translated original (generated/build_shards/base_common): the fallback, and the reference
// the compare mode checks against.
extern "C" void func_803773E0(CpuContext* ctx);

namespace AxfxReverbNative {
namespace {

// The callback(AXFX_BUFFERUPDATE* r3, reverb state* r4). The thunk is a single tail call with the
// same registers, and nothing reaches either address but through the indirect dispatch tables or the
// thunk itself (no static caller of the thunk, only the thunk calls the callback; checked in the
// translated shards 2026-12-15), so redirecting both catches every call.
constexpr uint32_t kCallbackThunk = 0x80376250u;
constexpr uint32_t kCallback = 0x803773E0u;
constexpr int kChannels = 4;               // L, R, Ls, Rs (the guest's mtctr 4)
constexpr uint32_t kSamplesPerBlock = 96;  // one 3 ms AX frame at 32 kHz (the guest loops r30 < 96)
constexpr uint32_t kStateBytes = 0x178;    // the state fields the callback uses
constexpr uint32_t kFlagsOffset = 0x13C;
// The callback reads its constants from .sdata2 through r2 (the SDA2 base 0x8066B100, so
// 0x80668C34..0x80668C40 and 0x80668C48): 0.0, 1.0, the tail scale 0.6, the mix scale 1/3, and the
// double 2^52 + 2^31 its int-to-float idiom subtracts. They are read the same way here, every block,
// so the two versions cannot disagree about them.
constexpr int32_t kZeroOffset = -0x24CC, kOneOffset = -0x24C8, kCrossOffset = -0x24C4, kMixOffset = -0x24C0,
                  kIntToFloatOffset = -0x24B8;

uint32_t Load32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}
void Store32(uint8_t* p, uint32_t v) {
    v = __builtin_bswap32(v);
    std::memcpy(p, &v, 4);
}
float LoadF(const uint8_t* p) {
    const uint32_t bits = Load32(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
void StoreF(uint8_t* p, float f) {
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    Store32(p, bits);
}
// fctiwz through the translated code's own helper (PPC_Fctiwz): toward zero, saturating, NaN to
// INT32_MIN. The guest converts the double of a single-precision product, which is what this is.
uint32_t ToInt(float v) {
    return static_cast<uint32_t>(PpcClampIntegerWordInline(static_cast<double>(v)));
}

// A guest array of `count` 32-bit entries as a host pointer, or nullptr.
uint8_t* Host(uint32_t guest, uint32_t count) {
    if (guest == 0 || count == 0 || !Memory::Contains(guest, static_cast<size_t>(count) * 4)) return nullptr;
    return Memory::GetPointer(guest, static_cast<size_t>(count) * 4);
}

struct Constants {
    float zero = 0, one = 1, cross = 0, mix = 0;
};

bool LoadConstants(uint32_t r2, Constants& k) {
    const auto at = [r2](int32_t offset) { return r2 + static_cast<uint32_t>(offset); };
    uint32_t bits[4], magicHi = 0, magicLo = 0;
    if (!Memory::TryRead32(at(kZeroOffset), bits[0]) || !Memory::TryRead32(at(kOneOffset), bits[1]) ||
        !Memory::TryRead32(at(kCrossOffset), bits[2]) || !Memory::TryRead32(at(kMixOffset), bits[3]) ||
        !Memory::TryRead32(at(kIntToFloatOffset), magicHi) || !Memory::TryRead32(at(kIntToFloatOffset) + 4, magicLo)) {
        return false;
    }
    // The guest converts a sample s as (double)(0x43300000 : s ^ 0x80000000) minus this double, then
    // rounds to single. With CodeWarrior's 2^52 + 2^31 the difference is exactly (double)s, so the
    // result is (float)s, which is what Run computes; any other value runs the translated original.
    if (magicHi != 0x43300000u || magicLo != 0x80000000u) return false;
    std::memcpy(&k.zero, &bits[0], 4);
    std::memcpy(&k.one, &bits[1], 4);
    std::memcpy(&k.cross, &bits[2], 4);
    std::memcpy(&k.mix, &bits[3], 4);
    return true;
}

// What the compare mode does with a range: output samples (integers), delay-line samples
// (floats), or the state struct (indices, lengths, the lowpass memories).
enum class RangeKind { State, Output, Line };

// Everything one block reads and writes, as host pointers into guest RAM.
struct Buffers {
    uint8_t* state = nullptr;
    uint8_t* in[kChannels] = {};
    uint8_t* busIn[kChannels] = {};
    uint8_t* busOut[kChannels] = {};
    uint32_t earlyLen = 0, preLen = 0, combLen[3] = {}, apLen[2] = {}, lastLen[kChannels] = {};
    uint8_t *early[kChannels] = {}, *pre[kChannels] = {}, *comb[kChannels][3] = {}, *ap[kChannels][2] = {},
            *last[kChannels] = {};

    // For BASARA_REVERB_COMPARE: every range a block may write, with its kind and a name for the log.
    // The early-reflection lines are only read; they are listed so a stray write would show.
    template <typename F>
    void ForEachRange(F&& f) const {
        f(state, kStateBytes, RangeKind::State, "state", -1, -1);
        for (int ch = 0; ch < kChannels; ++ch) {
            f(in[ch], kSamplesPerBlock * 4, RangeKind::Output, "output", ch, -1);
            if (busOut[ch] != nullptr) f(busOut[ch], kSamplesPerBlock * 4, RangeKind::Output, "bus output", ch, -1);
            f(early[ch], earlyLen * 4, RangeKind::Line, "early", ch, -1);
            if (pre[ch] != nullptr) f(pre[ch], preLen * 4, RangeKind::Line, "pre-delay", ch, -1);
            for (int k = 0; k < 3; ++k) f(comb[ch][k], combLen[k] * 4, RangeKind::Line, "comb", ch, k);
            for (int k = 0; k < 2; ++k) f(ap[ch][k], apLen[k] * 4, RangeKind::Line, "all-pass", ch, k);
            f(last[ch], lastLen[ch] * 4, RangeKind::Line, "last all-pass", ch, -1);
        }
    }
};

// False when anything a block would touch is not plain guest RAM, or an index is out of range: the
// caller then runs the translated original instead. `r` is the state (the guest's r4). The state's
// layout, as func_803773E0 reads it:
//   +0x00 early-reflection line a channel, +0x10/+0x14/+0x18 its three tap indices, +0x1C its length,
//   +0x24..+0x2C the tap gains; +0x30 pre-delay line a channel, +0x40 index, +0x44 length (0: none);
//   +0x4C three comb lines a channel (12 bytes a channel), +0x7C indices, +0x88 lengths, +0xA0 gains;
//   +0xAC two all-pass lines a channel (8 bytes a channel), +0xCC indices, +0xD4 lengths;
//   +0xE4 the last all-pass line a channel, +0xF4 its index, +0x104 its length; +0x124 the all-pass
//   coefficient; +0x128 the lowpass memory a channel; +0x138 damping; +0x13C flags; +0x15C the mix
//   amount; +0x164 the tail amount; +0x168/+0x16C the bus input/output buffer lists (0: none);
//   +0x170/+0x174 the output and bus output gains.
bool Gather(uint32_t r, const uint32_t inGuest[kChannels], Buffers& b) {
    uint8_t* R = Memory::Contains(r, kStateBytes) ? Memory::GetPointer(r, kStateBytes) : nullptr;
    if (R == nullptr) return false;
    b.state = R;
    for (int ch = 0; ch < kChannels; ++ch) {
        if ((b.in[ch] = Host(inGuest[ch], kSamplesPerBlock)) == nullptr) return false;
    }
    const uint32_t busInGuest = Load32(R + 0x168), busOutGuest = Load32(R + 0x16C);
    for (int ch = 0; ch < kChannels; ++ch) {
        uint32_t p = 0;
        if (busInGuest != 0 && (!Memory::TryRead32(busInGuest + 4 * ch, p) || (b.busIn[ch] = Host(p, kSamplesPerBlock)) == nullptr)) return false;
        if (busOutGuest != 0 && (!Memory::TryRead32(busOutGuest + 4 * ch, p) || (b.busOut[ch] = Host(p, kSamplesPerBlock)) == nullptr)) return false;
    }
    b.earlyLen = Load32(R + 0x1C);
    b.preLen = Load32(R + 0x44);
    for (int k = 0; k < 3; ++k) b.combLen[k] = Load32(R + 0x88 + 4 * k);
    for (int k = 0; k < 2; ++k) b.apLen[k] = Load32(R + 0xD4 + 4 * k);
    for (int ch = 0; ch < kChannels; ++ch) {
        b.lastLen[ch] = Load32(R + 0x104 + 4 * ch);
        if ((b.early[ch] = Host(Load32(R + 0x00 + 4 * ch), b.earlyLen)) == nullptr) return false;
        if (b.preLen != 0 && (b.pre[ch] = Host(Load32(R + 0x30 + 4 * ch), b.preLen)) == nullptr) return false;
        for (int k = 0; k < 3; ++k) {
            if ((b.comb[ch][k] = Host(Load32(R + 0x4C + 12 * ch + 4 * k), b.combLen[k])) == nullptr) return false;
        }
        for (int k = 0; k < 2; ++k) {
            if ((b.ap[ch][k] = Host(Load32(R + 0xAC + 8 * ch + 4 * k), b.apLen[k])) == nullptr) return false;
        }
        if ((b.last[ch] = Host(Load32(R + 0xE4 + 4 * ch), b.lastLen[ch])) == nullptr) return false;
        if (Load32(R + 0xF4 + 4 * ch) >= b.lastLen[ch]) return false;
    }
    for (int k = 0; k < 3; ++k) {
        if (Load32(R + 0x10 + 4 * k) >= b.earlyLen || Load32(R + 0x7C + 4 * k) >= b.combLen[k]) return false;
    }
    if (Load32(R + 0xCC) >= b.apLen[0] || Load32(R + 0xD0) >= b.apLen[1]) return false;
    if (b.preLen != 0 && Load32(R + 0x40) >= b.preLen) return false;
    return true;
}

// One block. Each float operation stands for one guest fmuls, fadds or fsubs, in the guest's order
// and with the guest's operand order (which matters only for NaN payloads); the comments name the
// guest instructions of func_803773E0. The guest re-reads the coefficients, indices and lowpass
// memories from the state for every sample; nothing in a block writes them but the callback itself,
// so keeping them in locals reads the same values.
void Run(const Buffers& buffers, const Constants& k) {
    const Buffers b = buffers;  // a local copy, so the byte stores below cannot alias its pointers
    uint8_t* R = b.state;
    uint32_t earlyIdx[3] = {Load32(R + 0x10), Load32(R + 0x14), Load32(R + 0x18)};
    uint32_t preIdx = Load32(R + 0x40);
    uint32_t combIdx[3] = {Load32(R + 0x7C), Load32(R + 0x80), Load32(R + 0x84)};
    uint32_t apIdx[2] = {Load32(R + 0xCC), Load32(R + 0xD0)};
    uint32_t lastIdx[kChannels];
    float lowpass[kChannels];
    for (int ch = 0; ch < kChannels; ++ch) {
        lastIdx[ch] = Load32(R + 0xF4 + 4 * ch);
        lowpass[ch] = LoadF(R + 0x128 + 4 * ch);
    }
    // 0x80377484..0x803774B8, once a call.
    const float damping = LoadF(R + 0x138);
    const float undamped = k.one - damping;          // fsubs f4, f0 (1.0), f1
    const float cross = k.cross * LoadF(R + 0x164);  // fmuls f5, f5 (0.6), f3
    const float mix = k.mix * LoadF(R + 0x15C);      // fmuls f6, f2 (1/3), f0
    const float allpass = LoadF(R + 0x124);
    const float tap[3] = {LoadF(R + 0x24), LoadF(R + 0x28), LoadF(R + 0x2C)};
    const float combCoef[3] = {LoadF(R + 0xA0), LoadF(R + 0xA4), LoadF(R + 0xA8)};
    const float gain = LoadF(R + 0x170), busGain = LoadF(R + 0x174);

    for (uint32_t i = 0; i < kSamplesPerBlock; ++i) {
        float out[kChannels];
        for (int ch = 0; ch < kChannels; ++ch) {
            // 0x803774DC..0x80377534: the input plus the bus input (an integer add), converted
            // through the double magic, which is exactly (float)sample.
            uint32_t sample = Load32(b.in[ch] + 4 * i);
            if (b.busIn[ch] != nullptr) sample = sample + Load32(b.busIn[ch] + 4 * i);
            const float x = static_cast<float>(static_cast<int32_t>(sample));
            // 0x80377538: the early-reflection taps (the line is only read here).
            const uint8_t* e = b.early[ch];
            const float e0 = LoadF(e + 4 * earlyIdx[0]);
            const float e1 = LoadF(e + 4 * earlyIdx[1]);
            const float e2 = LoadF(e + 4 * earlyIdx[2]);
            const float p0 = tap[0] * e0;        // fmuls f8, f9, f8
            const float p1 = tap[1] * e1;        // fmuls f2, f7, f2
            const float p2 = tap[2] * e2;        // fmuls f7, f9, f7
            const float p01 = p0 + p1;           // fadds f2, f8, f2
            const float reflections = p2 + p01;  // fadds f2, f7, f2
            // 0x8037758C: the pre-delay line, when it has a length (0x803775A4 otherwise).
            float delayed = x;
            if (b.pre[ch] != nullptr) {
                delayed = LoadF(b.pre[ch] + 4 * preIdx);
                StoreF(b.pre[ch] + 4 * preIdx, x);
            }
            // 0x803775A8: three combs, summed from the guest's 0.0 constant (a load, not a literal:
            // 0.0 + -0.0 is +0.0).
            float acc = k.zero;
            for (int c = 0; c < 3; ++c) {
                uint8_t* slot = b.comb[ch][c] + 4 * combIdx[c];
                const float v = LoadF(slot);
                const float fed = v * combCoef[c];  // fmuls f7, f8, f7
                acc = acc + v;                      // fadds f10, f10, f8
                StoreF(slot, delayed + fed);        // fadds f7, f9, f7
            }
            // 0x80377618: two all-passes in series, one coefficient.
            float a = acc;
            for (int c = 0; c < 2; ++c) {
                uint8_t* slot = b.ap[ch][c] + 4 * apIdx[c];
                const float v = LoadF(slot);
                const float vScaled = v * allpass;  // fmuls f7, f8, f3 / f7, f9, f3
                const float t = a + vScaled;        // fadds f7, f10, f7 / f7, f8, f7
                StoreF(slot, t);
                const float tScaled = t * allpass;  // fmuls f7, f7, f3 / f8, f7, f3
                a = v - tScaled;                    // fsubs f8, f8, f7 / f8, f9, f8
            }
            // 0x8037765C: damping, a one-pole lowpass on the all-pass output.
            const float damped = damping * lowpass[ch];  // fmuls f7, f1, f7
            const float kept = undamped * a;             // fmuls f8, f4, f8
            lowpass[ch] = kept + damped;                 // fadds f9, f8, f7
            // 0x80377674: the channel's own all-pass.
            uint8_t* slot = b.last[ch] + 4 * lastIdx[ch];
            const float v = LoadF(slot);
            const float vScaled = v * allpass;      // fmuls f7, f8, f3
            const float t = lowpass[ch] + vScaled;  // fadds f7, f9, f7
            StoreF(slot, t);
            const float tScaled = t * allpass;  // fmuls f7, f7, f3
            const float tail = v - tScaled;     // fsubs f7, f8, f7
            if (++lastIdx[ch] >= b.lastLen[ch]) lastIdx[ch] = 0;
            // 0x803776B8: the tail amount, plus the early reflections.
            const float scaled = tail * cross;  // fmuls f7, f7, f5
            out[ch] = scaled + reflections;     // fadds f2, f7, f2
        }
        // 0x803776E4: Pro Logic II, each channel plus the other three times the mix amount.
        const float s12 = out[1] + out[2];         // fadds f7, f31, f13
        const float s02 = out[0] + out[2];         // fadds f2, f10, f13
        const float s01 = out[0] + out[1];         // fadds f11, f10, f31
        const float s312 = out[3] + s12;           // fadds f7, f12, f7
        const float s302 = out[3] + s02;           // fadds f8, f12, f2
        const float s301 = out[3] + s01;           // fadds f30, f12, f11
        const float m0 = s312 * mix;               // fmuls f9, f7, f6
        const float m1 = s302 * mix;               // fmuls f8, f8, f6
        const float mixed0 = out[0] + m0;          // fadds f10, f10, f9
        const float mixed1 = out[1] + m1;          // fadds f9, f31, f8
        const float m2 = s301 * mix;               // fmuls f7, f30, f6
        const float mixed2 = out[2] + m2;          // fadds f8, f13, f7
        const float s201 = out[2] + s01;           // fadds f7, f13, f11
        const float m3 = s201 * mix;               // fmuls f7, f7, f6
        const float mixed3 = out[3] + m3;          // fadds f7, f12, f7
        const float mixed[kChannels] = {mixed0, mixed1, mixed2, mixed3};
        // The gains and fctiwz, all four outputs first and then the bus outputs, as the guest
        // stores them.
        for (int ch = 0; ch < kChannels; ++ch) Store32(b.in[ch] + 4 * i, ToInt(mixed[ch] * gain));
        for (int ch = 0; ch < kChannels; ++ch) {
            if (b.busOut[ch] != nullptr) Store32(b.busOut[ch] + 4 * i, ToInt(mixed[ch] * busGain));
        }
        // 0x8037784C..0x80377954: every index steps and wraps at its length (the three taps at the
        // early line's one length).
        for (int c = 0; c < 3; ++c) {
            if (++earlyIdx[c] >= b.earlyLen) earlyIdx[c] = 0;
        }
        if (b.preLen != 0 && ++preIdx >= b.preLen) preIdx = 0;
        for (int c = 0; c < 3; ++c) {
            if (++combIdx[c] >= b.combLen[c]) combIdx[c] = 0;
        }
        for (int c = 0; c < 2; ++c) {
            if (++apIdx[c] >= b.apLen[c]) apIdx[c] = 0;
        }
    }

    for (int c = 0; c < 3; ++c) {
        Store32(R + 0x10 + 4 * c, earlyIdx[c]);
        Store32(R + 0x7C + 4 * c, combIdx[c]);
    }
    if (b.preLen != 0) Store32(R + 0x40, preIdx);
    Store32(R + 0xCC, apIdx[0]);
    Store32(R + 0xD0, apIdx[1]);
    for (int ch = 0; ch < kChannels; ++ch) {
        Store32(R + 0xF4 + 4 * ch, lastIdx[ch]);
        StoreF(R + 0x128 + 4 * ch, lowpass[ch]);
    }
}

bool g_compare = false;

// BASARA_REVERB_COMPARE: both versions on every block from the same input. The native block runs
// first on the live data and its result is copied aside; the input is put back, the translated
// original runs, and its result is the one the game keeps. Every word either version may write is
// then compared bit for bit, so a single differing rounding shows, and the next block starts again
// from the translated result (a difference never carries over into the next comparison).
using Clock = std::chrono::steady_clock;

struct CompareStats {
    Clock::time_point windowStart{};
    uint32_t blocks = 0, fallbacks = 0;
    uint64_t outputWords = 0, outputDiffs = 0, lineDiffs = 0, stateDiffs = 0;
    double largestOutputDiff = 0;
    uint64_t nativeNanos = 0, translatedNanos = 0;
    uint64_t totalBlocks = 0, totalDiffBlocks = 0;
    uint32_t detailsLogged = 0;
};
CompareStats g_stats;
std::vector<uint8_t> g_before, g_native;

// One line a second. The times are rough: the translated run finds the data in the cache after
// the snapshot copies, the native one does not.
void LogCompareWindow() {
    const Clock::time_point now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - g_stats.windowStart).count();
    if (seconds < 1.0) return;
    if (g_stats.blocks + g_stats.fallbacks != 0) {
        const bool same = g_stats.outputDiffs == 0 && g_stats.lineDiffs == 0 && g_stats.stateDiffs == 0;
        const double perBlock = g_stats.blocks != 0 ? 1e-3 / g_stats.blocks : 0.0;
        RT_LOGF(RT_TAG_AUDIO,
                "reverb compare: %.1f s, %u blocks (%u ran only the translated original): %llu of %llu "
                "output samples differ (largest by %.0f), %llu delay-line and %llu state words differ: %s "
                "(%llu of %llu blocks differed since start); native %.1f us, translated %.1f us a block\n",
                seconds, g_stats.blocks, g_stats.fallbacks, static_cast<unsigned long long>(g_stats.outputDiffs),
                static_cast<unsigned long long>(g_stats.outputWords), g_stats.largestOutputDiff,
                static_cast<unsigned long long>(g_stats.lineDiffs), static_cast<unsigned long long>(g_stats.stateDiffs),
                same ? "bit-identical" : "DIFFERENT", static_cast<unsigned long long>(g_stats.totalDiffBlocks),
                static_cast<unsigned long long>(g_stats.totalBlocks), g_stats.nativeNanos * perBlock,
                g_stats.translatedNanos * perBlock);
    }
    const uint64_t totalBlocks = g_stats.totalBlocks, totalDiffBlocks = g_stats.totalDiffBlocks;
    const uint32_t detailsLogged = g_stats.detailsLogged;
    g_stats = CompareStats{};
    g_stats.windowStart = now;
    g_stats.totalBlocks = totalBlocks;
    g_stats.totalDiffBlocks = totalDiffBlocks;
    g_stats.detailsLogged = detailsLogged;
}

void Compare(const Buffers& b, const Constants& k, CpuContext* ctx) {
    size_t total = 0;
    b.ForEachRange([&](uint8_t*, uint32_t n, RangeKind, const char*, int, int) { total += n; });
    g_before.resize(total);
    g_native.resize(total);
    size_t at = 0;
    b.ForEachRange([&](uint8_t* p, uint32_t n, RangeKind, const char*, int, int) {
        std::memcpy(g_before.data() + at, p, n);
        at += n;
    });
    const Clock::time_point nativeStart = Clock::now();
    Run(b, k);
    const Clock::time_point nativeEnd = Clock::now();
    at = 0;
    b.ForEachRange([&](uint8_t* p, uint32_t n, RangeKind, const char*, int, int) {
        std::memcpy(g_native.data() + at, p, n);
        std::memcpy(p, g_before.data() + at, n);
        at += n;
    });
    const Clock::time_point translatedStart = Clock::now();
    func_803773E0(ctx);
    const Clock::time_point translatedEnd = Clock::now();

    at = 0;
    bool differed = false;
    b.ForEachRange([&](uint8_t* p, uint32_t n, RangeKind kind, const char* name, int ch, int index) {
        const uint8_t* mine = g_native.data() + at;
        at += n;
        if (kind == RangeKind::Output) g_stats.outputWords += n / 4;
        if (std::memcmp(p, mine, n) == 0) return;
        for (uint32_t o = 0; o + 4 <= n; o += 4) {
            const uint32_t translated = Load32(p + o), native = Load32(mine + o);
            if (translated == native) continue;
            differed = true;
            if (kind == RangeKind::Output) {
                ++g_stats.outputDiffs;
                const double d = std::fabs(double(int32_t(translated)) - double(int32_t(native)));
                g_stats.largestOutputDiff = std::max(g_stats.largestOutputDiff, d);
            } else if (kind == RangeKind::Line) {
                ++g_stats.lineDiffs;
            } else {
                ++g_stats.stateDiffs;
            }
            // The first few differences in full, to find the operation that rounds differently.
            if (g_stats.detailsLogged < 8) {
                ++g_stats.detailsLogged;
                char where[48];
                if (ch < 0) {
                    std::snprintf(where, sizeof(where), "%s +0x%X", name, o);
                } else if (index < 0) {
                    std::snprintf(where, sizeof(where), "%s, channel %d, word %u", name, ch, o / 4);
                } else {
                    std::snprintf(where, sizeof(where), "%s %d, channel %d, word %u", name, index, ch, o / 4);
                }
                RT_LOGF(RT_TAG_AUDIO, "reverb compare: block %llu, %s: translated 0x%08X, native 0x%08X\n",
                        static_cast<unsigned long long>(g_stats.totalBlocks), where, translated, native);
            }
        }
    });
    ++g_stats.blocks;
    ++g_stats.totalBlocks;
    if (differed) ++g_stats.totalDiffBlocks;
    g_stats.nativeNanos += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(nativeEnd - nativeStart).count());
    g_stats.translatedNanos += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(translatedEnd - translatedStart).count());
    LogCompareWindow();
}

// The translated original, for a block the native code does not take.
void RunTranslated(CpuContext* ctx, const char* why) {
    func_803773E0(ctx);
    if (g_compare) {
        ++g_stats.fallbacks;
        LogCompareWindow();
        return;
    }
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        RT_LOGF(RT_TAG_AUDIO, "reverb: a block ran the translated original (%s); logged once\n", why);
    }
}

// The callback: r3 = AXFX_BUFFERUPDATE (the L, R, Ls and Rs aux buffers), r4 = the reverb state the
// game registered with it, r2 = the SDA2 base. It writes no guest register; the caller of an aux
// callback expects none back.
void Callback(CpuContext* ctx) {
    const uint32_t update = ctx->gpr[3], state = ctx->gpr[4];
    uint32_t flags = 0;
    if (!Memory::TryRead32(state + kFlagsOffset, flags)) {
        RunTranslated(ctx, "the state is not in guest RAM");
        return;
    }
    // 0x80377404: a non-zero flag word (the effect was just set up or switched) skips the block and
    // clears its bit 1. This is the guest's only early return.
    if (flags != 0) {
        Memory::Write32(state + kFlagsOffset, flags & ~2u);
        return;
    }
    uint32_t in[kChannels] = {};
    for (int ch = 0; ch < kChannels; ++ch) {
        if (!Memory::TryRead32(update + 4 * ch, in[ch])) {
            RunTranslated(ctx, "the buffer list is not in guest RAM");
            return;
        }
    }
    Constants k;
    if (!LoadConstants(ctx->gpr[2], k)) {
        RunTranslated(ctx, "unexpected .sdata2 constants");
        return;
    }
    Buffers b;
    if (!Gather(state, in, b)) {
        RunTranslated(ctx, "a buffer outside plain guest RAM or an index out of range");
        return;
    }
    if (g_compare) {
        Compare(b, k, ctx);
        return;
    }
    Run(b, k);
}

// The dispatch properties the generated indirect dispatch table gives both translated entries: no
// non-volatile FPR or GPR guard.
const RawDispatchRecord kThunkRecord{kCallbackThunk, &Callback, 0, false};
const RawDispatchRecord kCallbackRecord{kCallback, &Callback, 0, false};

bool EnvIsOne(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && std::strcmp(value, "1") == 0;
}

bool EnvIsZero(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && std::strcmp(value, "0") == 0;
}

} // namespace

void Install() {
    // Read once, at startup: the choice holds for the whole run.
    const bool native = !EnvIsZero("BASARA_REVERB_NATIVE") && std::getenv("BASARA_NO_COUCH_FASTPATHS") == nullptr;
    const bool compare = EnvIsOne("BASARA_REVERB_COMPARE");
    if (!native && !compare) {
        RT_LOGF(RT_TAG_AUDIO, "reverb: translated (the game's own AXFX ReverbHi DPL2 callback, func_803773E0; "
                              "BASARA_REVERB_NATIVE=0 or BASARA_NO_COUCH_FASTPATHS)\n");
        return;
    }
    // Network play compares slices of guest memory between the devices every frame, and lockstep
    // play needs both machines' reverb bit-identical: until the native reverb is shown bit-identical
    // on the phones, those keep the translated one. The compare mode keeps the translated result,
    // so it may run.
    if (!compare && (NetplaySession::Active() || DetClock::Enabled())) {
        RT_LOGF(RT_TAG_AUDIO, "reverb: translated (network or deterministic play keeps the game's own)\n");
        return;
    }
    g_compare = compare;
    g_stats.windowStart = Clock::now();
    // A redirect is consulted on an indirect-dispatch memo miss only, so it costs nothing a call;
    // installed here, before any guest code runs, it is in place before the first lookup fills the
    // memo for these addresses.
    TranslatedFunctionRegistry::SetRuntimeRedirect(&kThunkRecord);
    TranslatedFunctionRegistry::SetRuntimeRedirect(&kCallbackRecord);
    if (compare) {
        RT_LOGF(RT_TAG_AUDIO, "reverb: compare (native and translated on every block from the same input, the "
                              "translated result kept; a line a second)\n");
    } else {
        RT_LOGF(RT_TAG_AUDIO, "reverb: native (AXFX ReverbHi DPL2 in host float math; BASARA_REVERB_NATIVE=0 "
                              "turns it off)\n");
    }
}

} // namespace AxfxReverbNative
