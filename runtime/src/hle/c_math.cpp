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
// a count once a second (and the first few differing inputs).
#include "hle_stubs.h"
#include "det_clock.h"
#include "netplay_session.h"
#include "runtime_log.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// The runtime's unity batches build with -ffast-math, which may fold the sqrt or the classification
// below; this file is one of MKW_PPC_SEMANTIC_RUNTIME_SOURCES (runtime/CMakeLists.txt).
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
