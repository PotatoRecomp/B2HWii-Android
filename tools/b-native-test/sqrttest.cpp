// Host check of the native sqrt (runtime/src/hle/c_math.cpp) against the game's own code: ppc_interp.h
// runs MSL's __ieee754_sqrt (0x803950A0) from main.dol, the native thunk runs on the same input, and
// the f1 bits must match for every input the native takes; every other input must reach the
// translated original (counted). Inputs: random bit patterns over every positive normal exponent,
// exact squares and their neighbours, the extremes, and the inputs left to the guest (zeros,
// denormals, negatives, infinities, NaNs). Run with the host's flush-to-zero on as well (FPSCR[NI]
// on the game thread), which a native that took denormals would fail.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   clang++ -std=c++20 -O2 -fno-fast-math -ffp-contract=off -Istub sqrttest.cpp -o sqrttest
//   ./sqrttest ../../assets/basara-heroes/sys/main.dol [count=2000000] [seed=1]
#include "../../runtime/src/hle/c_math.cpp"

#include "ppc_interp.h"

#include <cfloat>
#include <random>
#include <xmmintrin.h>

static long g_translatedCalls = 0;

// sin and cos, in the same file, have their own check (trigtest.cpp).
extern "C" void func_80394F3C(CpuContext*) {}
extern "C" void func_80394B30(CpuContext*) {}

// The translated original: the game's bytes in the interpreter, x in f1, the root back in f1.
extern "C" void func_803950A0(CpuContext* ctx) {
    ++g_translatedCalls;
    ppc::State s;
    for (int i = 0; i < 32; ++i) s.r[i] = ctx->gpr[i];
    s.f[1] = ctx->fpr[1].raw;
    ppc::Run(0x803950A0u, s, [](uint32_t) { return false; });
    ctx->fpr[1].raw = s.f[1];
}

static uint64_t Reference(uint64_t bits) {
    CpuContext ctx{};
    ctx.gpr[1] = 0x80F00000u;
    ctx.gpr[2] = 0x8066B100u;
    ctx.gpr[13] = 0x80667C80u;
    ctx.fpr[1].raw = bits;
    func_803950A0(&ctx);
    return ctx.fpr[1].raw;
}

int main(int argc, char** argv) {
    std::vector<uint8_t> ram;
    ppc::LoadDol(argc > 1 ? argv[1] : "main.dol", ram);
    ppc::g_ram = ram.data();
    const long count = argc > 2 ? std::atol(argv[2]) : 2000000;
    std::mt19937_64 rng(argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 1);

    std::vector<uint64_t> inputs;
    for (long i = 0; i < count; ++i) {
        uint64_t bits;
        switch (i % 4) {
        case 0:  // any positive normal: random mantissa, random exponent 1..0x7FE
            bits = (std::uniform_int_distribution<uint64_t>(1, 0x7FE)(rng) << 52) | (rng() & 0xFFFFFFFFFFFFFull);
            break;
        case 1: {  // an exact square, or one ulp either side of it
            const double r = std::bit_cast<double>((std::uniform_int_distribution<uint64_t>(0x200, 0x5FD)(rng) << 52) |
                                                   (rng() & 0xFFFFFFFFFFFFFull & ~0x3FFFFFFull));
            bits = std::bit_cast<uint64_t>(r * r) + uint64_t(int64_t(rng() % 3) - 1);
            break;
        }
        case 2:  // the game's range: about 1e-6 .. 1e8
            bits = std::bit_cast<uint64_t>(std::exp(std::uniform_real_distribution<double>(-14, 18)(rng)));
            break;
        default:  // mantissa all ones or all zeros near the exponent ends
            bits = (std::uniform_int_distribution<uint64_t>(1, 0x7FE)(rng) << 52) | ((rng() & 1) ? 0xFFFFFFFFFFFFFull : 0);
            break;
        }
        inputs.push_back(bits);
    }
    for (uint64_t e : {0x0010000000000000ull, 0x7FEFFFFFFFFFFFFFull, 0x3FF0000000000000ull, 0x4010000000000000ull,
                       0x3FEFFFFFFFFFFFFFull, 0x0010000000000001ull}) {
        inputs.push_back(e);
    }
    const uint64_t guestOnly[] = {0, 0x8000000000000000ull, 1, 0x000FFFFFFFFFFFFFull, 0x8010000000000000ull,
                                  0xBFF0000000000000ull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
                                  0x7FF8000000000000ull, 0x7FF0000000000001ull, 0xFFF8000000000123ull};

    int failed = 0;
    for (int ftz = 0; ftz < 2; ++ftz) {
        // FPSCR[NI] on: the runtime sets the host's flush-to-zero bits (MXCSR FTZ and DAZ here).
        _mm_setcsr(ftz ? (_mm_getcsr() | 0x8040u) : (_mm_getcsr() & ~0x8040u));
        long diffs = 0, routed = 0;
        for (uint64_t bits : inputs) {
            const uint64_t want = Reference(bits);
            CpuContext ctx{};
            ctx.gpr[1] = 0x80F00000u;
            ctx.gpr[2] = 0x8066B100u;
            ctx.gpr[13] = 0x80667C80u;
            ctx.fpr[1].raw = bits;
            const long before = g_translatedCalls;
            Sqrt_HLE_803952ec(&ctx);
            if (g_translatedCalls != before) ++routed;
            if (ctx.fpr[1].raw != want) {
                if (++diffs <= 5) {
                    std::printf("ftz %d: input %016llX: guest %016llX native %016llX\n", ftz,
                                (unsigned long long)bits, (unsigned long long)want, (unsigned long long)ctx.fpr[1].raw);
                }
            }
        }
        long guestRouted = 0;
        for (uint64_t bits : guestOnly) {
            const uint64_t want = Reference(bits);
            CpuContext ctx{};
            ctx.gpr[1] = 0x80F00000u;
            ctx.gpr[2] = 0x8066B100u;
            ctx.gpr[13] = 0x80667C80u;
            ctx.fpr[1].raw = bits;
            const long before = g_translatedCalls;
            Sqrt_HLE_803952ec(&ctx);
            if (g_translatedCalls == before + 1) ++guestRouted;
            if (ctx.fpr[1].raw != want && ++diffs <= 5) {
                std::printf("ftz %d: input %016llX: guest %016llX native %016llX\n", ftz,
                            (unsigned long long)bits, (unsigned long long)want, (unsigned long long)ctx.fpr[1].raw);
            }
        }
        std::printf("ftz %d: %zu positive normal and %zu other inputs, %ld differed; %ld positive normal and %ld of the "
                    "others ran the guest code\n", ftz, inputs.size(), std::size(guestOnly), diffs, routed, guestRouted);
        failed |= diffs != 0 || routed != 0 || guestRouted != long(std::size(guestOnly));
    }
    return failed;
}
