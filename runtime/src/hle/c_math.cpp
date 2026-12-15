// sqrt (MSL __ieee754_sqrt, 0x803950A0) natively for the inputs that matter. The game's 38 callers
// branch to the thunk at 0x803952EC, a tail call to it. The translated body takes the root a bit at a
// time in integer registers (54 loop passes, about 600 guest instructions a call) and was 0.6 % of
// every block count in the five-phone PGO profile of 2026-12-15, about 18 million calls; the host's
// fsqrt does it in one instruction.
//
// The result is the guest's exactly: for a positive normal double the guest builds the correctly
// rounded root (round to nearest even; its rounding-mode probe compares a constant with itself, so it
// never sees another mode), and so does the host's IEEE square root, which the runtime runs in round
// to nearest (it only ever changes the flush-to-zero bit) and which can neither take nor make a
// denormal there. Every other input (zero, a denormal, which the host's flush-to-zero would read as
// zero, a negative number, an infinity or a NaN, the cases where the guest also sets errno) runs the
// translated original. Like the other natives it leaves the guest's scratch registers (r0, r3-r12,
// f0, cr0/cr1, XER[CA]) and the dead stack frame below r1 as they were; its callers are compiled C,
// which reads only f1 back.
//
// On unless BASARA_SQRT_NATIVE=0; network and deterministic (lockstep) play keep the translated one.
// BASARA_SQRT_COMPARE=1 runs both on every native-eligible call, keeps the translated result and logs
// a count once a second (and the first few differing inputs). sin and cos follow at the end of the file.
#include "hle_stubs.h"
#include "det_clock.h"
#include "netplay_session.h"
#include "runtime_log.h"

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// The runtime's unity batches build with -ffast-math, which may fold the sqrt or the classification
// below, or reorder and contract sin and cos; this file is one of MKW_PPC_SEMANTIC_RUNTIME_SOURCES
// (runtime/CMakeLists.txt).
#if defined(__FAST_MATH__)
#error "c_math.cpp needs -fno-fast-math (MKW_PPC_SEMANTIC_RUNTIME_SOURCES)"
#endif

// The translated original (generated/build_shards/base_common): the fallback and the reference.
extern "C" void func_803950A0(CpuContext* ctx);

namespace {

// -1 until the first call decides, then 0 translated, 1 native, 2 compare.
std::atomic<int8_t> g_sqrtMode{-1};

MKW_PPC_COLD int8_t SqrtModeInit() noexcept {
    const char* native = std::getenv("BASARA_SQRT_NATIVE");
    const char* compare = std::getenv("BASARA_SQRT_COMPARE");
    int8_t mode = 1;
    const char* why = "native (host square root for positive normal inputs; BASARA_SQRT_NATIVE=0 turns it off)";
    if (compare != nullptr && std::strcmp(compare, "1") == 0) {
        mode = 2;
        why = "compare (both on every eligible call, the translated result kept; a line a second)";
    } else if (native != nullptr && std::strcmp(native, "0") == 0) {
        mode = 0;
        why = "translated (BASARA_SQRT_NATIVE=0)";
    } else if (NetplaySession::Active() || DetClock::Enabled()) {
        mode = 0;
        why = "translated (network or deterministic play keeps the game's own)";
    }
    if (g_sqrtMode.exchange(mode, std::memory_order_relaxed) < 0) {
        RT_LOGF(RT_TAG_RUNTIME, "sqrt: %s\n", why);
    }
    return mode;
}

// A positive normal double: sign clear, exponent neither 0 (zero, denormal) nor 0x7FF.
bool PositiveNormal(uint64_t bits) {
    return (bits >> 52) - 1u < 0x7FEu;
}

struct SqrtCompare {
    std::chrono::steady_clock::time_point windowStart{};
    uint64_t calls = 0, diffs = 0, totalDiffs = 0;
    uint32_t detailsLogged = 0;
};
SqrtCompare g_compare;

MKW_PPC_COLD void Compare(CpuContext* ctx, uint64_t inputBits, double native) {
    func_803950A0(ctx);
    uint64_t translated = 0, mine = 0;
    std::memcpy(&translated, &ctx->fpr[1].d, 8);
    std::memcpy(&mine, &native, 8);
    ++g_compare.calls;
    if (translated != mine) {
        ++g_compare.diffs;
        ++g_compare.totalDiffs;
        if (g_compare.detailsLogged < 8) {
            ++g_compare.detailsLogged;
            RT_LOGF(RT_TAG_RUNTIME, "sqrt compare: input 0x%016llX: translated 0x%016llX, native 0x%016llX\n",
                    static_cast<unsigned long long>(inputBits), static_cast<unsigned long long>(translated),
                    static_cast<unsigned long long>(mine));
        }
    }
    const auto now = std::chrono::steady_clock::now();
    if (g_compare.windowStart.time_since_epoch().count() == 0) g_compare.windowStart = now;
    if (now - g_compare.windowStart >= std::chrono::seconds(1)) {
        RT_LOGF(RT_TAG_RUNTIME, "sqrt compare: %llu calls, %llu differ: %s (%llu since start)\n",
                static_cast<unsigned long long>(g_compare.calls), static_cast<unsigned long long>(g_compare.diffs),
                g_compare.diffs == 0 ? "bit-identical" : "DIFFERENT",
                static_cast<unsigned long long>(g_compare.totalDiffs));
        g_compare.calls = g_compare.diffs = 0;
        g_compare.windowStart = now;
    }
}

} // namespace

// The thunk: x in f1, the root in f1.
extern "C" void Sqrt_HLE_803952ec(CpuContext* ctx)
{
    int8_t mode = g_sqrtMode.load(std::memory_order_relaxed);
    if (mode < 0) [[unlikely]] {
        mode = SqrtModeInit();
    }
    const double x = ctx->fpr[1].d;
    uint64_t bits = 0;
    std::memcpy(&bits, &x, 8);
    if (mode == 0 || !PositiveNormal(bits)) {
        func_803950A0(ctx);
        return;
    }
    const double root = std::sqrt(x);
    if (mode == 2) [[unlikely]] {
        Compare(ctx, bits, root);
        return;
    }
    ctx->fpr[1].d = root;
}
PPC_NATIVE_OVERRIDE_VOID(803952EC, Sqrt_HLE_803952ec, (CpuContext* ctx), (ctx));

// ---------------------------------------------------------------------------------------------------
// sin (0x80394F3C) and cos (0x80394B30), fdlibm's, natively: their own bodies, __ieee754_rem_pio2
// (0x803929F8), __kernel_sin (0x803945AC) and __kernel_cos (0x80392D90) together were 0.88 % of every
// block count in the five-phone PGO profile of 2026-12-15 (about 186 and 177 million calls, from 162 and
// 154 call sites). They use fmul, fadd, fsub, fneg and fabs on doubles and nothing fused, so the native is
// a transcription of the disassembly, one host double operation for each guest one, in the guest's order
// and with its operands in the guest's order (this file builds without fast math or contraction, like
// the translated code), with the guest's constants (.sdata2 and npio2_hw at 0x804A0AD8, checked against
// main.dol by tools/b-native-test/trigtest.cpp). Both run the same operations in the same host mode, so
// the result is the translated code's under flush-to-zero too.
//
// The one path left to the guest is rem_pio2 for |x| >= 2^19*pi/2 (__kernel_rem_pio2, the
// multi-precision reduction): the translated sin or cos runs then, on a scratch copy of the context, and
// only f1 comes back. That keeps the typed native's contract (reads f1, writes f1) true, so the callers'
// residency flushes and reloads f1 alone around the call. As for sqrt, the guest's scratch registers and
// its dead stack frame are not reproduced; the callers are compiled C.
//
// On unless BASARA_TRIG_NATIVE=0 (the translated functions, on the scratch copy); network and
// deterministic play keep the translated ones; BASARA_TRIG_COMPARE=1 runs both on every call, keeps the
// translated result and logs a count once a second. Registered with REGISTER_NATIVE_FUNCTION_AS, which
// keeps the translated originals in the build.

extern "C" void func_80394F3C(CpuContext* ctx);
extern "C" void func_80394B30(CpuContext* ctx);

namespace {

constexpr double Bits(uint64_t bits) { return std::bit_cast<double>(bits); }

// .sdata2 (r2 = 0x8066B100).
constexpr double kZero = Bits(0x0000000000000000ull);     // 0x80669108, 0x806692C8, 0x80669280
constexpr double kPio2_1 = Bits(0x3FF921FB54400000ull);   // 0x80669110
constexpr double kPio2_1t = Bits(0x3DD0B4611A626331ull);  // 0x80669118
constexpr double kPio2_2 = Bits(0x3DD0B4611A600000ull);   // 0x80669120
constexpr double kPio2_2t = Bits(0x3BA3198A2E037073ull);  // 0x80669128
constexpr double kHalf = Bits(0x3FE0000000000000ull);     // 0x80669130, 0x80669198, 0x80669218
constexpr double kInvPio2 = Bits(0x3FE45F306DC9C883ull);  // 0x80669138
constexpr double kPio2_3 = Bits(0x3BA3198A2E000000ull);   // 0x80669140
constexpr double kPio2_3t = Bits(0x397B839A252049C1ull);  // 0x80669148
constexpr double kOne = Bits(0x3FF0000000000000ull);      // 0x80669160
constexpr double kC1 = Bits(0x3FA555555555554Cull);       // 0x80669168
constexpr double kC2 = Bits(0xBF56C16C16C15177ull);       // 0x80669170
constexpr double kC3 = Bits(0x3EFA01A019CB1590ull);       // 0x80669178
constexpr double kC4 = Bits(0xBE927E4F809C52ADull);       // 0x80669180
constexpr double kC5 = Bits(0x3E21EE9EBDB4B1C4ull);       // 0x80669188
constexpr double kC6 = Bits(0xBDA8FAE9BE8838D4ull);       // 0x80669190
constexpr double kQx = Bits(0x3FD2000000000000ull);       // 0x806691A0 (0.28125)
constexpr double kS2 = Bits(0x3F8111111110F8A6ull);       // 0x806691E8
constexpr double kS3 = Bits(0xBF2A01A019C161D5ull);       // 0x806691F0
constexpr double kS4 = Bits(0x3EC71DE357B1FE7Dull);       // 0x806691F8
constexpr double kS5 = Bits(0xBE5AE5E68A2B9CEBull);       // 0x80669200
constexpr double kS6 = Bits(0x3DE5D93A5ACFD57Cull);       // 0x80669208
constexpr double kS1 = Bits(0xBFC5555555555549ull);       // 0x80669210

// npio2_hw (0x804A0AD8): the high words of n*pi/2, n = 1..32.
constexpr int32_t kNpio2Hw[32] = {
    0x3FF921FB, 0x400921FB, 0x4012D97C, 0x401921FB, 0x401F6A7A, 0x4022D97C, 0x4025FDBB, 0x402921FB,
    0x402C463A, 0x402F6A7A, 0x4031475C, 0x4032D97C, 0x40346B9C, 0x4035FDBB, 0x40378FDB, 0x403921FB,
    0x403AB41B, 0x403C463A, 0x403DD85A, 0x403F6A7A, 0x40407E4C, 0x4041475C, 0x4042106C, 0x4042D97C,
    0x4043A28C, 0x40446B9C, 0x404534AC, 0x4045FDBB, 0x4046C6CB, 0x40478FDB, 0x404858EB, 0x404921FB};

int32_t HighWord(double value) { return static_cast<int32_t>(std::bit_cast<uint64_t>(value) >> 32); }

// fctiwz's low word as the translated code makes it (PPC_Fctiwz: NaN and the low end to INT_MIN, the high
// end to INT_MAX, truncation in between).
int32_t Fctiwz(double value) {
    if (std::isnan(value) || value <= -2147483648.0) return INT32_MIN;
    if (value >= 2147483647.0) return INT32_MAX;
    return static_cast<int32_t>(value);
}

// __kernel_sin(x, y, iy), 0x803945AC.
double KernelSin(double x, double y, int32_t iy) {
    const int32_t ix = HighWord(x) & 0x7FFFFFFF;
    if (ix < 0x3E400000 && Fctiwz(x) == 0) return x;
    const double z = x * x;                  // fmul f7, f1, f1
    const double s6z = kS6 * z;              // fmul f6, f0, f7
    const double v = z * x;                  // fmul f8, f7, f1
    double r = kS5 + s6z;                    // fadd f5, f5, f6
    r = z * r;                               // fmul f5, f7, f5
    r = kS4 + r;                             // fadd f4, f4, f5
    r = z * r;                               // fmul f4, f7, f4
    r = kS3 + r;                             // fadd f3, f3, f4
    r = z * r;                               // fmul f3, f7, f3
    r = kS2 + r;                             // fadd f0, f0, f3
    if (iy == 0) {
        const double zr = z * r;             // fmul f2, f7, f0
        const double t = kS1 + zr;           // fadd f0, f0, f2
        const double vt = v * t;             // fmul f0, f8, f0
        return x + vt;                       // fadd f1, f1, f0
    }
    const double vr = v * r;                 // fmul f3, f8, f0
    const double hy = kHalf * y;             // fmul f4, f4, f2
    const double s1v = kS1 * v;              // fmul f0, f0, f8
    double t = hy - vr;                      // fsub f3, f4, f3
    t = z * t;                               // fmul f3, f7, f3
    t = t - y;                               // fsub f2, f3, f2
    t = t - s1v;                             // fsub f0, f2, f0
    return x - t;                            // fsub f1, f1, f0
}

// __kernel_cos(x, y), 0x80392D90.
double KernelCos(double x, double y) {
    const int32_t ix = HighWord(x) & 0x7FFFFFFF;
    if (ix < 0x3E400000 && Fctiwz(x) == 0) return kOne;
    const double z = x * x;                  // fmul f8, f1, f1
    const double c6z = kC6 * z;              // fmul f7, f0, f8
    double r = kC5 + c6z;                    // fadd f6, f6, f7
    r = z * r;                               // fmul f6, f8, f6
    r = kC4 + r;                             // fadd f5, f5, f6
    r = z * r;                               // fmul f5, f8, f5
    r = kC3 + r;                             // fadd f4, f4, f5
    r = z * r;                               // fmul f4, f8, f4
    r = kC2 + r;                             // fadd f3, f3, f4
    r = z * r;                               // fmul f3, f8, f3
    r = kC1 + r;                             // fadd f0, f0, f3
    double zr = z * r;                       // fmul f3, f8, f0
    if (ix < 0x3FD33333) {
        zr = z * zr;                         // fmul f3, f8, f3
        const double xy = x * y;             // fmul f1, f1, f2
        const double hz = kHalf * z;         // fmul f2, f4, f8
        double t = zr - xy;                  // fsub f1, f3, f1
        t = hz - t;                          // fsub f1, f2, f1
        return kOne - t;                     // fsub f1, f0, f1
    }
    const double qx = ix > 0x3FE90000        // 0.28125, or the high word ix - 0x00200000 over a zero low word
        ? kQx
        : Bits(static_cast<uint64_t>(static_cast<uint32_t>(ix - 0x00200000)) << 32);
    zr = z * zr;                             // fmul f3, f8, f3
    const double hz = kHalf * z;             // fmul f6, f0, f8
    const double xy = x * y;                 // fmul f0, f1, f2
    const double hzq = hz - qx;              // fsub f2, f6, f5
    const double a = kOne - qx;              // fsub f1, f4, f5
    double t = zr - xy;                      // fsub f0, f3, f0
    t = hzq - t;                             // fsub f0, f2, f0
    return a - t;                            // fsub f1, f1, f0
}

// __ieee754_rem_pio2(x, y), 0x803929F8, for pi/4 < |x| (as sin and cos call it); false for a finite
// |x| > 2^19*pi/2, whose reduction is __kernel_rem_pio2's.
bool RemPio2(double x, double y[2], int32_t& n) {
    const int32_t hx = HighWord(x);
    const int32_t ix = hx & 0x7FFFFFFF;
    if (ix < 0x4002D97C) {                   // |x| < 3pi/4: one step
        const bool exact = ix == 0x3FF921FB; // addis r0, r6, -0x3FF9; cmplwi r0, 0x21FB
        if (hx > 0) {
            const double z = x - kPio2_1;    // fsub f3, f1, f0
            if (!exact) {
                y[0] = z - kPio2_1t;         // fsub f1, f3, f2
                const double d = z - y[0];   // fsub f0, f3, f1
                y[1] = d - kPio2_1t;         // fsub f0, f0, f2
            } else {
                const double z2 = z - kPio2_2;  // fsub f0, f3, f0
                y[0] = z2 - kPio2_2t;        // fsub f1, f0, f2
                const double d = z2 - y[0];  // fsub f0, f0, f1
                y[1] = d - kPio2_2t;         // fsub f0, f0, f2
            }
            n = 1;
        } else {
            const double z = kPio2_1 + x;    // fadd f3, f0, f1
            if (!exact) {
                y[0] = kPio2_1t + z;         // fadd f1, f2, f3
                const double d = z - y[0];   // fsub f0, f3, f1
                y[1] = kPio2_1t + d;         // fadd f0, f2, f0
            } else {
                const double z2 = z + kPio2_2;  // fadd f0, f3, f0
                y[0] = kPio2_2t + z2;        // fadd f1, f2, f0
                const double d = z2 - y[0];  // fsub f0, f0, f1
                y[1] = kPio2_2t + d;         // fadd f0, f2, f0
            }
            n = -1;
        }
        return true;
    }
    if (ix > 0x413921FB) return false;
    const double t = std::fabs(x);           // fabs f5, f1
    const double tInv = kInvPio2 * t;        // fmul f4, f0, f5
    const int32_t k = Fctiwz(kHalf + tInv);  // fadd f2, f2, f4; fctiwz f2, f2
    const double fn = static_cast<double>(k);  // 0x43300000:(k ^ 0x80000000) - 0x4330000080000000
    const double p1 = kPio2_1 * fn;          // fmul f1, f1, f6
    double w = kPio2_1t * fn;                // fmul f2, f0, f6
    double r = t - p1;                       // fsub f4, f5, f1
    if (k < 32 && kNpio2Hw[k - 1] != ix) {
        y[0] = r - w;                        // fsub f0, f4, f2
    } else {
        const int32_t j = ix >> 20;          // srawi r4, r6, 20
        y[0] = r - w;                        // fsub f0, f4, f2
        if (j - ((HighWord(y[0]) >> 20) & 0x7FF) > 16) {
            const double t2 = r;             // fmr f2, f4
            const double w2 = kPio2_2 * fn;  // fmul f3, f1, f6
            const double wt = kPio2_2t * fn; // fmul f1, f0, f6
            r = t2 - w2;                     // fsub f4, f4, f3
            double d = t2 - r;               // fsub f0, f2, f4
            d = d - w2;                      // fsub f0, f0, f3
            w = wt - d;                      // fsub f2, f1, f0
            y[0] = r - w;                    // fsub f0, f4, f2
            if (j - ((HighWord(y[0]) >> 20) & 0x7FF) > 49) {
                const double t3 = r;
                const double w3 = kPio2_3 * fn;
                const double wt3 = kPio2_3t * fn;
                r = t3 - w3;
                double d3 = t3 - r;
                d3 = d3 - w3;
                w = wt3 - d3;
                y[0] = r - w;
            }
        }
    }
    const double d = r - y[0];               // fsub f0, f4, f1
    y[1] = d - w;                            // fsub f0, f0, f2
    if (hx < 0) {
        y[0] = -y[0];                        // fneg f1, f1
        y[1] = -y[1];                        // fneg f0, f0
        n = -k;
    } else {
        n = k;
    }
    return true;
}

// sin (0x80394F3C) and cos (0x80394B30); false when the reduction is the guest's.
bool NativeSin(double x, double& result) {
    const int32_t ix = HighWord(x) & 0x7FFFFFFF;
    if (ix <= 0x3FE921FB) {
        result = KernelSin(x, kZero, 0);
        return true;
    }
    if (ix >= 0x7FF00000) {
        result = x - x;
        return true;
    }
    double y[2];
    int32_t n = 0;
    if (!RemPio2(x, y, n)) return false;
    switch (n & 3) {
    case 0: result = KernelSin(y[0], y[1], 1); break;
    case 1: result = KernelCos(y[0], y[1]); break;
    case 2: result = -KernelSin(y[0], y[1], 1); break;
    default: result = -KernelCos(y[0], y[1]); break;
    }
    return true;
}

bool NativeCos(double x, double& result) {
    const int32_t ix = HighWord(x) & 0x7FFFFFFF;
    if (ix <= 0x3FE921FB) {
        result = KernelCos(x, kZero);
        return true;
    }
    if (ix >= 0x7FF00000) {
        result = x - x;
        return true;
    }
    double y[2];
    int32_t n = 0;
    if (!RemPio2(x, y, n)) return false;
    switch (n & 3) {
    case 0: result = KernelCos(y[0], y[1]); break;
    case 1: result = -KernelSin(y[0], y[1], 1); break;
    case 2: result = -KernelCos(y[0], y[1]); break;
    default: result = KernelSin(y[0], y[1], 1); break;
    }
    return true;
}

// The translated function on a scratch copy of the calling context (the thread's current one when the
// caller does not say): the guest's stack (r1, which every call site flushes), SDA bases (r2, r13, never
// written after boot) and memory as they are, its register results other than f1 dropped.
double Translated(void (*fn)(CpuContext*), double x, const CpuContext* caller) {
    if (caller == nullptr) caller = TryGetCpuContext();
    CpuContext scratch = caller != nullptr ? *caller : GetPersistentCpuContext();
    scratch.fpr[1].d = x;
    fn(&scratch);
    return scratch.fpr[1].d;
}

// -1 until the first call decides, then 0 translated, 1 native, 2 compare.
std::atomic<int8_t> g_trigMode{-1};

MKW_PPC_COLD int8_t TrigModeInit() noexcept {
    const char* native = std::getenv("BASARA_TRIG_NATIVE");
    const char* compare = std::getenv("BASARA_TRIG_COMPARE");
    int8_t mode = 1;
    const char* why = "native (fdlibm transcription; BASARA_TRIG_NATIVE=0 turns it off)";
    if (compare != nullptr && std::strcmp(compare, "1") == 0) {
        mode = 2;
        why = "compare (both on every call, the translated result kept; a line a second)";
    } else if (native != nullptr && std::strcmp(native, "0") == 0) {
        mode = 0;
        why = "translated (BASARA_TRIG_NATIVE=0)";
    } else if (NetplaySession::Active() || DetClock::Enabled()) {
        mode = 0;
        why = "translated (network or deterministic play keeps the game's own)";
    }
    if (g_trigMode.exchange(mode, std::memory_order_relaxed) < 0) {
        RT_LOGF(RT_TAG_RUNTIME, "sin/cos: %s\n", why);
    }
    return mode;
}

SqrtCompare g_trigCompare;

MKW_PPC_COLD double CompareTrig(const char* name, void (*fn)(CpuContext*), double x, const CpuContext* caller,
                                bool nativeTaken, double native) {
    const double translated = Translated(fn, x, caller);
    ++g_trigCompare.calls;
    if (nativeTaken && std::bit_cast<uint64_t>(translated) != std::bit_cast<uint64_t>(native)) {
        ++g_trigCompare.diffs;
        ++g_trigCompare.totalDiffs;
        if (g_trigCompare.detailsLogged < 8) {
            ++g_trigCompare.detailsLogged;
            RT_LOGF(RT_TAG_RUNTIME, "%s compare: input 0x%016llX: translated 0x%016llX, native 0x%016llX\n", name,
                    static_cast<unsigned long long>(std::bit_cast<uint64_t>(x)),
                    static_cast<unsigned long long>(std::bit_cast<uint64_t>(translated)),
                    static_cast<unsigned long long>(std::bit_cast<uint64_t>(native)));
        }
    }
    const auto now = std::chrono::steady_clock::now();
    if (g_trigCompare.windowStart.time_since_epoch().count() == 0) g_trigCompare.windowStart = now;
    if (now - g_trigCompare.windowStart >= std::chrono::seconds(1)) {
        RT_LOGF(RT_TAG_RUNTIME, "sin/cos compare: %llu calls, %llu differ: %s (%llu since start)\n",
                static_cast<unsigned long long>(g_trigCompare.calls),
                static_cast<unsigned long long>(g_trigCompare.diffs),
                g_trigCompare.diffs == 0 ? "bit-identical" : "DIFFERENT",
                static_cast<unsigned long long>(g_trigCompare.totalDiffs));
        g_trigCompare.calls = g_trigCompare.diffs = 0;
        g_trigCompare.windowStart = now;
    }
    return translated;
}

template <bool (*Native)(double, double&)>
double Trig(const char* name, void (*translated)(CpuContext*), double x, const CpuContext* caller) {
    int8_t mode = g_trigMode.load(std::memory_order_relaxed);
    if (mode < 0) [[unlikely]] {
        mode = TrigModeInit();
    }
    double result = 0.0;
    const bool taken = mode != 0 && Native(x, result);
    if (mode == 2) [[unlikely]] {
        return CompareTrig(name, translated, x, caller, taken, result);
    }
    return taken ? result : Translated(translated, x, caller);
}

} // namespace

// x in f1, the result in f1. The registered form is typed, so the translator gives its call sites the
// contract of its signature (f1 in, f1 out); the context the guest fallback copies is the thread's
// current one, which the registry path scopes to the caller's. Translated callers reach the leaf form
// below (leaf_natives.h), which names the caller's context.
extern "C" double Sin_HLE_80394f3c(double x)
{
    return Trig<NativeSin>("sin", func_80394F3C, x, nullptr);
}
REGISTER_NATIVE_FUNCTION_AS(0x80394F3C, Sin_HLE_80394f3c, "Sin_HLE_80394f3c");

extern "C" double Cos_HLE_80394b30(double x)
{
    return Trig<NativeCos>("cos", func_80394B30, x, nullptr);
}
REGISTER_NATIVE_FUNCTION_AS(0x80394B30, Cos_HLE_80394b30, "Cos_HLE_80394b30");

extern "C" void Sin_Leaf_80394f3c(CpuContext* ctx)
{
    ctx->fpr[1].d = Trig<NativeSin>("sin", func_80394F3C, ctx->fpr[1].d, ctx);
}

extern "C" void Cos_Leaf_80394b30(CpuContext* ctx)
{
    ctx->fpr[1].d = Trig<NativeCos>("cos", func_80394B30, ctx->fpr[1].d, ctx);
}
