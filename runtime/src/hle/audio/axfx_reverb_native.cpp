// Native AXFX ReverbHi for Basara's two aux callbacks. The game registers one of two thunks as its
// AX aux callback, each a tail call to a callback body:
//   - func_80376250 -> func_803773E0, ReverbHi for Dolby Pro Logic II (four channels: L, R, Ls, Rs),
//     the hottest translated function in the PGO profile of 2026-12-04 (6.5 % of all the work, a
//     quarter of all the translated game code; that profile was mostly menus);
//   - func_80376120 -> func_80376514, the standard ReverbHi (three channels: L, R, S), the one battles
//     run: 5.2 % of every block count in the five-phone profile of 2026-12-15 (battles included) once
//     the Pro Logic II one was native, and a quarter of the translated code's.
// The translated versions emulate every Gekko single-precision operation (a double round trip, the
// 25-bit fmuls operand rounding, the FPSCR[NI] flush check, big-endian loads and stores through the
// checked flat-memory helpers). These run the same network (pre-delay, three combs, two all-passes,
// damping and a per-channel all-pass, the early-reflection taps added back, then the mix) in host
// float math on host pointers. It is SB3Utage's native AXFX ReverbHiExp (same runtime, same proof)
// fitted to Basara's older callbacks: the per-channel network is the same, operation for operation,
// in both; neither writes the input into the early-reflection line (they only read it). They differ in
// the state layout, the channel count and the mix: Pro Logic II adds the sum of the other three
// channels times 1/3, the standard one the sum of the other two times 1/2.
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
// These run unless BASARA_REVERB_NATIVE=0 (env.txt) or BASARA_NO_COUCH_FASTPATHS is set, which
// keep the game's own translated reverbs and install nothing; network and deterministic (lockstep)
// play keep them too. BASARA_REVERB_COMPARE=1 runs both on every block from the same input, keeps the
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

// The translated originals (generated/build_shards/base_common): the fallbacks, and the references
// the compare mode checks against.
extern "C" void func_803773E0(CpuContext* ctx);
extern "C" void func_80376514(CpuContext* ctx);

namespace AxfxReverbNative {
namespace {

constexpr uint32_t kSamplesPerBlock = 96;  // one 3 ms AX frame at 32 kHz (the guests loop to 96)

// Where one callback keeps its state (the guest's r4) and its .sdata2 constants (offsets from r2, the
// SDA2 base 0x8066B100). Both callbacks read the constants every block, and so does the native code:
// 0.0, 1.0, the tail scale 0.6, the mix scale, and the double 2^52 + 2^31 their int-to-float idiom
// subtracts. The per-channel arrays hold a word a channel, the comb lines three a channel and the
// all-pass lines two; the three early-reflection taps share one length, and so do the pre-delay
// lines, each comb and each all-pass.
struct Layout {
    const char* name;          // for the log
    uint32_t thunk, callback;  // the address the game registers and the body it tail-calls
    void (*translated)(CpuContext*);
    uint32_t stateBytes;  // the state fields the callback uses
    uint32_t earlyLine, earlyIdx, earlyLen, taps;
    uint32_t preLine, preIdx, preLen;  // pre-delay; a length of 0 means none
    uint32_t combLine, combIdx, combLen, combCoef;
    uint32_t apLine, apIdx, apLen;
    uint32_t lastLine, lastIdx, lastLen;  // the per-channel all-pass, with its own index and length
    uint32_t allpass, lowpass, damping, flags, mix, tail, busIn, busOut, gain, busGain;
    int32_t zero, one, cross, mixScale, intToFloat;
};

// func_803773E0, ReverbHi for Pro Logic II: L, R, Ls, Rs (the guest's mtctr 4), mix scale 1/3.
constexpr Layout kDpl2{"AXFX ReverbHi DPL2", 0x80376250u, 0x803773E0u, &func_803773E0, 0x178,
                       0x00, 0x10, 0x1C, 0x24, 0x30, 0x40, 0x44, 0x4C, 0x7C, 0x88, 0xA0, 0xAC, 0xCC, 0xD4,
                       0xE4, 0xF4, 0x104, 0x124, 0x128, 0x138, 0x13C, 0x15C, 0x164, 0x168, 0x16C, 0x170, 0x174,
                       -0x24CC, -0x24C8, -0x24C4, -0x24C0, -0x24B8};
// func_80376514, the standard ReverbHi: L, R, S (the guest's mtctr 3), mix scale 1/2. Its block
// keeps the input, bus input and bus output pointers in its stack frame and steps them there; what
// it leaves in guest RAM outside its frame is the same as indexing them.
constexpr Layout kStandard{"AXFX ReverbHi", 0x80376120u, 0x80376514u, &func_80376514, 0x148,
                           0x00, 0x0C, 0x18, 0x20, 0x2C, 0x38, 0x3C, 0x44, 0x68, 0x74, 0x8C, 0x98, 0xB0, 0xB8,
                           0xC8, 0xD4, 0xE0, 0xF8, 0xFC, 0x108, 0x10C, 0x12C, 0x134, 0x138, 0x13C, 0x140, 0x144,
                           -0x250C, -0x2508, -0x2504, -0x2500, -0x24F8};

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

bool LoadConstants(const Layout& L, uint32_t r2, Constants& k) {
    const auto at = [r2](int32_t offset) { return r2 + static_cast<uint32_t>(offset); };
    uint32_t bits[4], magicHi = 0, magicLo = 0;
    if (!Memory::TryRead32(at(L.zero), bits[0]) || !Memory::TryRead32(at(L.one), bits[1]) ||
        !Memory::TryRead32(at(L.cross), bits[2]) || !Memory::TryRead32(at(L.mixScale), bits[3]) ||
        !Memory::TryRead32(at(L.intToFloat), magicHi) || !Memory::TryRead32(at(L.intToFloat) + 4, magicLo)) {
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

// Everything one block of an N-channel callback reads and writes, as host pointers into guest RAM.
template <int N>
struct Buffers {
    uint32_t stateBytes = 0;
    uint8_t* state = nullptr;
    uint8_t* in[N] = {};
    uint8_t* busIn[N] = {};
    uint8_t* busOut[N] = {};
    uint32_t earlyLen = 0, preLen = 0, combLen[3] = {}, apLen[2] = {}, lastLen[N] = {};
    uint8_t *early[N] = {}, *pre[N] = {}, *comb[N][3] = {}, *ap[N][2] = {}, *last[N] = {};

    // For BASARA_REVERB_COMPARE: every range a block may write, with its kind and a name for the log.
    // The early-reflection lines are only read; they are listed so a stray write would show.
    template <typename F>
    void ForEachRange(F&& f) const {
        f(state, stateBytes, RangeKind::State, "state", -1, -1);
        for (int ch = 0; ch < N; ++ch) {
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
// caller then runs the translated original instead. `r` is the state (the guest's r4), `L` says where
// the callback keeps each field. Pro Logic II's offsets (func_803773E0), the standard one's
// (func_80376514) in brackets:
//   +0x00 early-reflection line a channel, +0x10 [+0x0C] its three tap indices, +0x1C [+0x18] its
//   length, +0x24 [+0x20] the tap gains; +0x30 [+0x2C] pre-delay line a channel, +0x40 [+0x38] index,
//   +0x44 [+0x3C] length (0: none); +0x4C [+0x44] three comb lines a channel (12 bytes a channel),
//   +0x7C [+0x68] indices, +0x88 [+0x74] lengths, +0xA0 [+0x8C] gains; +0xAC [+0x98] two all-pass
//   lines a channel (8 bytes a channel), +0xCC [+0xB0] indices, +0xD4 [+0xB8] lengths; +0xE4 [+0xC8]
//   the last all-pass line a channel, +0xF4 [+0xD4] its index, +0x104 [+0xE0] its length; +0x124
//   [+0xF8] the all-pass coefficient; +0x128 [+0xFC] the lowpass memory a channel; +0x138 [+0x108]
//   damping; +0x13C [+0x10C] flags; +0x15C [+0x12C] the mix amount; +0x164 [+0x134] the tail amount;
//   +0x168/+0x16C [+0x138/+0x13C] the bus input/output buffer lists (0: none); +0x170/+0x174
//   [+0x140/+0x144] the output and bus output gains.
template <int N>
bool Gather(const Layout& L, uint32_t r, const uint32_t (&inGuest)[N], Buffers<N>& b) {
    uint8_t* R = Memory::Contains(r, L.stateBytes) ? Memory::GetPointer(r, L.stateBytes) : nullptr;
    if (R == nullptr) return false;
    b.stateBytes = L.stateBytes;
    b.state = R;
    for (int ch = 0; ch < N; ++ch) {
        if ((b.in[ch] = Host(inGuest[ch], kSamplesPerBlock)) == nullptr) return false;
    }
    const uint32_t busInGuest = Load32(R + L.busIn), busOutGuest = Load32(R + L.busOut);
    for (int ch = 0; ch < N; ++ch) {
        uint32_t p = 0;
        if (busInGuest != 0 && (!Memory::TryRead32(busInGuest + 4 * ch, p) || (b.busIn[ch] = Host(p, kSamplesPerBlock)) == nullptr)) return false;
        if (busOutGuest != 0 && (!Memory::TryRead32(busOutGuest + 4 * ch, p) || (b.busOut[ch] = Host(p, kSamplesPerBlock)) == nullptr)) return false;
    }
    b.earlyLen = Load32(R + L.earlyLen);
    b.preLen = Load32(R + L.preLen);
    for (int k = 0; k < 3; ++k) b.combLen[k] = Load32(R + L.combLen + 4 * k);
    for (int k = 0; k < 2; ++k) b.apLen[k] = Load32(R + L.apLen + 4 * k);
    for (int ch = 0; ch < N; ++ch) {
        b.lastLen[ch] = Load32(R + L.lastLen + 4 * ch);
        if ((b.early[ch] = Host(Load32(R + L.earlyLine + 4 * ch), b.earlyLen)) == nullptr) return false;
        if (b.preLen != 0 && (b.pre[ch] = Host(Load32(R + L.preLine + 4 * ch), b.preLen)) == nullptr) return false;
        for (int k = 0; k < 3; ++k) {
            if ((b.comb[ch][k] = Host(Load32(R + L.combLine + 12 * ch + 4 * k), b.combLen[k])) == nullptr) return false;
        }
        for (int k = 0; k < 2; ++k) {
            if ((b.ap[ch][k] = Host(Load32(R + L.apLine + 8 * ch + 4 * k), b.apLen[k])) == nullptr) return false;
        }
        if ((b.last[ch] = Host(Load32(R + L.lastLine + 4 * ch), b.lastLen[ch])) == nullptr) return false;
        if (Load32(R + L.lastIdx + 4 * ch) >= b.lastLen[ch]) return false;
    }
    for (int k = 0; k < 3; ++k) {
        if (Load32(R + L.earlyIdx + 4 * k) >= b.earlyLen || Load32(R + L.combIdx + 4 * k) >= b.combLen[k]) return false;
    }
    if (Load32(R + L.apIdx) >= b.apLen[0] || Load32(R + L.apIdx + 4) >= b.apLen[1]) return false;
    if (b.preLen != 0 && Load32(R + L.preIdx) >= b.preLen) return false;
    return true;
}

// The mix of the per-channel outputs, in the guest's order of operations (operand order matters
// only for NaN payloads). Pro Logic II, func_803773E0 0x803776E4: each channel plus the sum of the
// other three times the mix amount.
void Mix(const float (&out)[4], float mix, float (&mixed)[4]) {
    const float s12 = out[1] + out[2];  // fadds f7, f31, f13
    const float s02 = out[0] + out[2];  // fadds f2, f10, f13
    const float s01 = out[0] + out[1];  // fadds f11, f10, f31
    const float s312 = out[3] + s12;    // fadds f7, f12, f7
    const float s302 = out[3] + s02;    // fadds f8, f12, f2
    const float s301 = out[3] + s01;    // fadds f30, f12, f11
    const float m0 = s312 * mix;        // fmuls f9, f7, f6
    const float m1 = s302 * mix;        // fmuls f8, f8, f6
    mixed[0] = out[0] + m0;             // fadds f10, f10, f9
    mixed[1] = out[1] + m1;             // fadds f9, f31, f8
    const float m2 = s301 * mix;        // fmuls f7, f30, f6
    mixed[2] = out[2] + m2;             // fadds f8, f13, f7
    const float s201 = out[2] + s01;    // fadds f7, f13, f11
    const float m3 = s201 * mix;        // fmuls f7, f7, f6
    mixed[3] = out[3] + m3;             // fadds f7, f12, f7
}
// The standard one, func_80376514 0x803767F4: each channel plus the sum of the other two times the
// mix amount.
void Mix(const float (&out)[3], float mix, float (&mixed)[3]) {
    const float s12 = out[1] + out[2];  // fadds f2, f12, f11
    const float s02 = out[0] + out[2];  // fadds f7, f10, f11
    const float m0 = s12 * mix;         // fmuls f9, f2, f6
    const float m1 = s02 * mix;         // fmuls f8, f7, f6
    const float s01 = out[0] + out[1];  // fadds f13, f10, f12
    mixed[0] = out[0] + m0;             // fadds f9, f10, f9
    mixed[1] = out[1] + m1;             // fadds f8, f12, f8
    const float m2 = s01 * mix;         // fmuls f7, f13, f6
    mixed[2] = out[2] + m2;             // fadds f7, f11, f7
}

// One block. Each float operation stands for one guest fmuls, fadds or fsubs, in the guest's order
// and with the guest's operand order (which matters only for NaN payloads); the comments name the
// guest instructions of func_803773E0 (func_80376514 has the same ones, a few registers apart). The
// guests re-read the coefficients, indices and lowpass memories from the state for every sample;
// nothing in a block writes them but the callback itself, so keeping them in locals reads the same
// values.
template <int N>
void Run(const Layout& L, const Buffers<N>& buffers, const Constants& k) {
    const Buffers<N> b = buffers;  // a local copy, so the byte stores below cannot alias its pointers
    uint8_t* R = b.state;
    uint32_t earlyIdx[3], combIdx[3], apIdx[2], lastIdx[N];
    for (int c = 0; c < 3; ++c) {
        earlyIdx[c] = Load32(R + L.earlyIdx + 4 * c);
        combIdx[c] = Load32(R + L.combIdx + 4 * c);
    }
    uint32_t preIdx = Load32(R + L.preIdx);
    apIdx[0] = Load32(R + L.apIdx);
    apIdx[1] = Load32(R + L.apIdx + 4);
    float lowpass[N];
    for (int ch = 0; ch < N; ++ch) {
        lastIdx[ch] = Load32(R + L.lastIdx + 4 * ch);
        lowpass[ch] = LoadF(R + L.lowpass + 4 * ch);
    }
    // 0x80377484..0x803774B8, once a call.
    const float damping = LoadF(R + L.damping);
    const float undamped = k.one - damping;           // fsubs f4, f0 (1.0), f1
    const float cross = k.cross * LoadF(R + L.tail);  // fmuls f5, f5 (0.6), f3
    const float mix = k.mix * LoadF(R + L.mix);       // fmuls f6, f2 (1/3 or 1/2), f0
    const float allpass = LoadF(R + L.allpass);
    const float tap[3] = {LoadF(R + L.taps), LoadF(R + L.taps + 4), LoadF(R + L.taps + 8)};
    const float combCoef[3] = {LoadF(R + L.combCoef), LoadF(R + L.combCoef + 4), LoadF(R + L.combCoef + 8)};
    const float gain = LoadF(R + L.gain), busGain = LoadF(R + L.busGain);

    for (uint32_t i = 0; i < kSamplesPerBlock; ++i) {
        float out[N];
        for (int ch = 0; ch < N; ++ch) {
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
        // 0x803776E4: the mix.
        float mixed[N];
        Mix(out, mix, mixed);
        // The gains and fctiwz, all the outputs first and then the bus outputs, as the guests
        // store them.
        for (int ch = 0; ch < N; ++ch) Store32(b.in[ch] + 4 * i, ToInt(mixed[ch] * gain));
        for (int ch = 0; ch < N; ++ch) {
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
        Store32(R + L.earlyIdx + 4 * c, earlyIdx[c]);
        Store32(R + L.combIdx + 4 * c, combIdx[c]);
    }
    if (b.preLen != 0) Store32(R + L.preIdx, preIdx);
    Store32(R + L.apIdx, apIdx[0]);
    Store32(R + L.apIdx + 4, apIdx[1]);
    for (int ch = 0; ch < N; ++ch) {
        Store32(R + L.lastIdx + 4 * ch, lastIdx[ch]);
        StoreF(R + L.lowpass + 4 * ch, lowpass[ch]);
    }
}

bool g_compare = false;

// BASARA_REVERB_COMPARE: both versions on every block from the same input. The native block runs
// first on the live data and its result is copied aside; the input is put back, the translated
// original runs, and its result is the one the game keeps. Every word either version may write is
// then compared bit for bit, so a single differing rounding shows, and the next block starts again
// from the translated result (a difference never carries over into the next comparison). The two
// callbacks share the counts; the log names the one that ran last.
using Clock = std::chrono::steady_clock;

struct CompareStats {
    Clock::time_point windowStart{};
    uint32_t blocks = 0, fallbacks = 0;
    uint64_t outputWords = 0, outputDiffs = 0, lineDiffs = 0, stateDiffs = 0;
    double largestOutputDiff = 0;
    uint64_t nativeNanos = 0, translatedNanos = 0;
    uint64_t totalBlocks = 0, totalDiffBlocks = 0;
    uint32_t detailsLogged = 0;
    const char* last = "";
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
                "reverb compare (%s): %.1f s, %u blocks (%u ran only the translated original): %llu of %llu "
                "output samples differ (largest by %.0f), %llu delay-line and %llu state words differ: %s "
                "(%llu of %llu blocks differed since start); native %.1f us, translated %.1f us a block\n",
                g_stats.last, seconds, g_stats.blocks, g_stats.fallbacks,
                static_cast<unsigned long long>(g_stats.outputDiffs),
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

template <int N>
void Compare(const Layout& L, const Buffers<N>& b, const Constants& k, CpuContext* ctx) {
    g_stats.last = L.name;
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
    Run(L, b, k);
    const Clock::time_point nativeEnd = Clock::now();
    at = 0;
    b.ForEachRange([&](uint8_t* p, uint32_t n, RangeKind, const char*, int, int) {
        std::memcpy(g_native.data() + at, p, n);
        std::memcpy(p, g_before.data() + at, n);
        at += n;
    });
    const Clock::time_point translatedStart = Clock::now();
    L.translated(ctx);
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
                RT_LOGF(RT_TAG_AUDIO, "reverb compare (%s): block %llu, %s: translated 0x%08X, native 0x%08X\n",
                        L.name, static_cast<unsigned long long>(g_stats.totalBlocks), where, translated, native);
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
void RunTranslated(const Layout& L, CpuContext* ctx, const char* why) {
    L.translated(ctx);
    if (g_compare) {
        g_stats.last = L.name;
        ++g_stats.fallbacks;
        LogCompareWindow();
        return;
    }
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        RT_LOGF(RT_TAG_AUDIO, "reverb: a block of %s ran the translated original (%s); logged once\n", L.name, why);
    }
}

// A callback: r3 = AXFX_BUFFERUPDATE (the aux buffers, one a channel), r4 = the reverb state the
// game registered with it, r2 = the SDA2 base. It writes no guest register; the caller of an aux
// callback expects none back.
template <const Layout& L, int N>
void Callback(CpuContext* ctx) {
    const uint32_t update = ctx->gpr[3], state = ctx->gpr[4];
    uint32_t flags = 0;
    if (!Memory::TryRead32(state + L.flags, flags)) {
        RunTranslated(L, ctx, "the state is not in guest RAM");
        return;
    }
    // 0x80377404 (0x80376530): a non-zero flag word (the effect was just set up or switched) skips
    // the block and clears its bit 1. This is the guest's only early return.
    if (flags != 0) {
        Memory::Write32(state + L.flags, flags & ~2u);
        return;
    }
    uint32_t in[N] = {};
    for (int ch = 0; ch < N; ++ch) {
        if (!Memory::TryRead32(update + 4 * ch, in[ch])) {
            RunTranslated(L, ctx, "the buffer list is not in guest RAM");
            return;
        }
    }
    Constants k;
    if (!LoadConstants(L, ctx->gpr[2], k)) {
        RunTranslated(L, ctx, "unexpected .sdata2 constants");
        return;
    }
    Buffers<N> b;
    if (!Gather<N>(L, state, in, b)) {
        RunTranslated(L, ctx, "a buffer outside plain guest RAM or an index out of range");
        return;
    }
    if (g_compare) {
        Compare(L, b, k, ctx);
        return;
    }
    Run(L, b, k);
}

// The dispatch properties the generated indirect dispatch table gives all four translated entries:
// no non-volatile FPR or GPR guard.
const RawDispatchRecord kRecords[] = {
    {kDpl2.thunk, &Callback<kDpl2, 4>, 0, false},
    {kDpl2.callback, &Callback<kDpl2, 4>, 0, false},
    {kStandard.thunk, &Callback<kStandard, 3>, 0, false},
    {kStandard.callback, &Callback<kStandard, 3>, 0, false},
};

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
        RT_LOGF(RT_TAG_AUDIO, "reverb: translated (the game's own AXFX ReverbHi and ReverbHi DPL2 callbacks, "
                              "func_80376514 and func_803773E0; BASARA_REVERB_NATIVE=0 or BASARA_NO_COUCH_FASTPATHS)\n");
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
    // memo for these addresses. Each thunk is the only static caller of its callback, and nothing
    // calls either thunk statically (checked in the translated shards 2026-12-15), so redirecting
    // all four catches every call.
    for (const RawDispatchRecord& record : kRecords) TranslatedFunctionRegistry::SetRuntimeRedirect(&record);
    if (compare) {
        RT_LOGF(RT_TAG_AUDIO, "reverb: compare (native and translated on every block from the same input, the "
                              "translated result kept; a line a second)\n");
    } else {
        RT_LOGF(RT_TAG_AUDIO, "reverb: native (AXFX ReverbHi and ReverbHi DPL2 in host float math; "
                              "BASARA_REVERB_NATIVE=0 turns it off)\n");
    }
}

} // namespace AxfxReverbNative
