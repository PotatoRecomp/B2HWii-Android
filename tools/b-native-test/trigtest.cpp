// Host check of the native sin and cos (runtime/src/hle/c_math.cpp) against the game's own code:
// ppc_interp.h runs fdlibm's sin (0x80394F3C) and cos (0x80394B30) from main.dol, calls into
// __ieee754_rem_pio2, __kernel_sin and __kernel_cos included, and the native leaf entries run on the same
// input; the f1 bits must match for every input the native takes. Inputs past 2^19*pi/2, whose
// reduction the native leaves to the guest, must reach the translated original (counted, not run: the
// interpreter does not carry __kernel_rem_pio2's instructions, and that path is the original itself).
// Inputs: random bit patterns over every exponent up to the guest-only range, the game's angle range,
// near multiples of pi/2 (the second and third reduction steps), the kernels' branch points (2^-27,
// 0.3, 0.78125, pi/4, 3pi/4, every npio2_hw word), zeros, denormals, infinities and NaNs, both signs;
// with the host's flush-to-zero off and on (FPSCR[NI] on the game thread). The constants are checked
// against main.dol's .sdata2 and npio2_hw too.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   clang++ -std=c++20 -O2 -fno-fast-math -ffp-contract=off -Istub trigtest.cpp -o trigtest
//   ./trigtest ../../assets/basara-heroes/sys/main.dol [count=2000000] [seed=1]
#include "../../runtime/src/hle/c_math.cpp"

#include "ppc_interp.h"

#include <cfloat>
#include <random>
#include <xmmintrin.h>

static long g_translatedCalls = 0;

static bool GuestOnly(double x) {
    return (HighWord(x) & 0x7FFFFFFF) > 0x413921FB && (HighWord(x) & 0x7FFFFFFF) < 0x7FF00000;
}

// The translated originals: counted; never run for a guest-only input (see above).
static void Original(CpuContext* ctx) {
    ++g_translatedCalls;
    ctx->fpr[1].raw = 0x7FF8DEADDEADDEADull;
}
extern "C" void func_80394F3C(CpuContext* ctx) { Original(ctx); }
extern "C" void func_80394B30(CpuContext* ctx) { Original(ctx); }
extern "C" void func_803950A0(CpuContext*) {}  // the sqrt in the same file, not checked here

static uint64_t Reference(uint32_t entry, uint64_t bits) {
    ppc::State s;
    s.r[1] = 0x80F00000u;
    s.r[2] = 0x8066B100u;
    s.r[13] = 0x80667C80u;
    s.f[1] = bits;
    ppc::Run(entry, s, [](uint32_t) { return false; });
    return s.f[1];
}

static uint64_t Bits64(double d) { return std::bit_cast<uint64_t>(d); }

int main(int argc, char** argv) {
    std::vector<uint8_t> ram;
    ppc::LoadDol(argc > 1 ? argv[1] : "main.dol", ram);
    ppc::g_ram = ram.data();
    ppc::g_followCalls = true;
    const long count = argc > 2 ? std::atol(argv[2]) : 2000000;
    std::mt19937_64 rng(argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 1);

    // The constants, against main.dol.
    struct { uint32_t address; double value; } constants[] = {
        {0x80669108u, kZero}, {0x806692C8u, kZero}, {0x80669280u, kZero}, {0x80669110u, kPio2_1},
        {0x80669118u, kPio2_1t}, {0x80669120u, kPio2_2}, {0x80669128u, kPio2_2t}, {0x80669130u, kHalf},
        {0x80669198u, kHalf}, {0x80669218u, kHalf}, {0x80669138u, kInvPio2}, {0x80669140u, kPio2_3},
        {0x80669148u, kPio2_3t}, {0x80669160u, kOne}, {0x80669168u, kC1}, {0x80669170u, kC2},
        {0x80669178u, kC3}, {0x80669180u, kC4}, {0x80669188u, kC5}, {0x80669190u, kC6},
        {0x806691A0u, kQx}, {0x806691E8u, kS2}, {0x806691F0u, kS3}, {0x806691F8u, kS4},
        {0x80669200u, kS5}, {0x80669208u, kS6}, {0x80669210u, kS1}};
    int failed = 0;
    for (const auto& c : constants) {
        if (ppc::R64(c.address) != Bits64(c.value)) {
            std::printf("constant at %08X differs\n", c.address);
            failed = 1;
        }
    }
    for (int i = 0; i < 32; ++i) {
        if (int32_t(ppc::R32(0x804A0AD8u + 4u * uint32_t(i))) != kNpio2Hw[i]) {
            std::printf("npio2_hw[%d] differs\n", i);
            failed = 1;
        }
    }

    std::vector<uint64_t> inputs;
    auto withSign = [&](double d) { return Bits64(d) | ((rng() & 1) ? 0x8000000000000000ull : 0); };
    for (long i = 0; i < count; ++i) {
        switch (i % 8) {
        case 0:  // any bit pattern with an exponent up to 2^21
            inputs.push_back((std::uniform_int_distribution<uint64_t>(0, 0x414)(rng) << 52) |
                             (rng() & 0x800FFFFFFFFFFFFFull));
            break;
        case 1:  // the game's angles: about -8pi .. 8pi
            inputs.push_back(Bits64(std::uniform_real_distribution<double>(-25.2, 25.2)(rng)));
            break;
        case 2:  // angles that were floats
            inputs.push_back(Bits64(double(float(std::uniform_real_distribution<double>(-7.0, 7.0)(rng)))));
            break;
        case 3: {  // next to n*pi/2, n up to 2^19: the second and third reduction steps
            const double n = double(std::uniform_int_distribution<int>(1, 1 << 19)(rng) >> (rng() % 19));
            const double x = n * 1.5707963267948966;
            inputs.push_back(withSign(std::bit_cast<double>(Bits64(x) + uint64_t(int64_t(rng() % 9) - 4))));
            break;
        }
        case 4:  // |x| < 1: the kernels' own branch points
            inputs.push_back(withSign(std::exp(std::uniform_real_distribution<double>(-45.0, 0.0)(rng))));
            break;
        case 5: {  // a high word of npio2_hw (the j/i path), any low word
            const uint64_t hi = uint32_t(kNpio2Hw[rng() % 32]);
            inputs.push_back((hi << 32) | (rng() & 0xFFFFFFFFull) | ((rng() & 1) ? 0x8000000000000000ull : 0));
            break;
        }
        case 6: {  // the high-word boundaries, each side
            static const uint32_t edges[] = {0x3E400000u, 0x3FD33333u, 0x3FE90000u, 0x3FE921FBu, 0x3FF921FBu,
                                             0x4002D97Cu, 0x413921FBu, 0x7FF00000u};
            const uint64_t hi = edges[rng() % std::size(edges)] + uint32_t(int32_t(rng() % 3) - 1);
            inputs.push_back((hi << 32) | (rng() & 0xFFFFFFFFull) | ((rng() & 1) ? 0x8000000000000000ull : 0));
            break;
        }
        default:  // small and denormal values
            inputs.push_back((std::uniform_int_distribution<uint64_t>(0, 0x3C0)(rng) << 52) |
                             (rng() & 0x800FFFFFFFFFFFFFull));
            break;
        }
    }
    for (uint64_t e : {0x0000000000000000ull, 0x8000000000000000ull, 0x0000000000000001ull, 0x800FFFFFFFFFFFFFull,
                       0x7FF0000000000000ull, 0xFFF0000000000000ull, 0x7FF8000000000000ull, 0x7FF0000000000001ull,
                       0xFFF8000000001234ull, 0x3FE921FB54442D18ull, 0x3FF921FB54442D18ull, 0x400921FB54442D18ull,
                       0x413921FB54442D18ull, 0x413921FBFFFFFFFFull}) {
        inputs.push_back(e);
    }
    const uint64_t guestOnly[] = {0x413921FC00000000ull, 0xC13921FC00000000ull, 0x4200000000000000ull,
                                  0x7FEFFFFFFFFFFFFFull, 0xFFEFFFFFFFFFFFFFull, 0x4330000000000001ull};

    // Which reduction branch each input takes (the same tests as RemPio2), to show the coverage.
    long branch[6] = {};  // kernel only, one step, one step exact, medium, second step, third step
    for (uint64_t bits : inputs) {
        const double x = std::bit_cast<double>(bits);
        const int32_t ix = HighWord(x) & 0x7FFFFFFF;
        if (ix <= 0x3FE921FB || ix >= 0x7FF00000 || ix > 0x413921FB) { ++branch[0]; continue; }
        if (ix < 0x4002D97C) { ++branch[ix == 0x3FF921FB ? 2 : 1]; continue; }
        const double t = std::fabs(x);
        const int32_t k = Fctiwz(kHalf + kInvPio2 * t);
        const double fn = double(k);
        const double r = t - kPio2_1 * fn, w = kPio2_1t * fn;
        if (k < 32 && kNpio2Hw[k - 1] != ix) { ++branch[3]; continue; }
        const int32_t j = ix >> 20;
        double y0 = r - w;
        if (j - ((HighWord(y0) >> 20) & 0x7FF) <= 16) { ++branch[3]; continue; }
        const double w2 = kPio2_2 * fn, r2 = r - w2, ww = kPio2_2t * fn - ((r - r2) - w2);
        y0 = r2 - ww;
        ++branch[j - ((HighWord(y0) >> 20) & 0x7FF) > 49 ? 5 : 4];
    }
    std::printf("reduction branches: none %ld, one step %ld (+%ld exact), medium %ld, second step %ld, "
                "third step %ld\n",
                branch[0], branch[1], branch[2], branch[3], branch[4], branch[5]);

    struct Fn {
        const char* name;
        uint32_t entry;
        void (*leaf)(CpuContext*);
    } fns[] = {{"sin", 0x80394F3Cu, Sin_Leaf_80394f3c}, {"cos", 0x80394B30u, Cos_Leaf_80394b30}};
    for (int ftz = 0; ftz < 2; ++ftz) {
        // FPSCR[NI] on: the runtime sets the host's flush-to-zero bits (MXCSR FTZ and DAZ here).
        _mm_setcsr(ftz ? (_mm_getcsr() | 0x8040u) : (_mm_getcsr() & ~0x8040u));
        for (const Fn& fn : fns) {
            long diffs = 0, routed = 0, compared = 0;
            for (uint64_t bits : inputs) {
                if (GuestOnly(std::bit_cast<double>(bits))) continue;
                const uint64_t want = Reference(fn.entry, bits);
                CpuContext ctx{};
                ctx.gpr[1] = 0x80F00000u;
                ctx.gpr[2] = 0x8066B100u;
                ctx.fpr[1].raw = bits;
                const long before = g_translatedCalls;
                fn.leaf(&ctx);
                ++compared;
                if (g_translatedCalls != before) ++routed;
                if (ctx.fpr[1].raw != want && ++diffs <= 5) {
                    std::printf("ftz %d %s: input %016llX: guest %016llX native %016llX\n", ftz, fn.name,
                                (unsigned long long)bits, (unsigned long long)want,
                                (unsigned long long)ctx.fpr[1].raw);
                }
            }
            long guestRouted = 0;
            for (uint64_t bits : guestOnly) {
                CpuContext ctx{};
                ctx.gpr[1] = 0x80F00000u;
                ctx.fpr[1].raw = bits;
                const long before = g_translatedCalls;
                fn.leaf(&ctx);
                if (g_translatedCalls == before + 1) ++guestRouted;
            }
            std::printf("ftz %d %s: %ld inputs, %ld differed, %ld ran the guest code; %ld of %zu guest-only inputs "
                        "ran it\n", ftz, fn.name, compared, diffs, routed, guestRouted, std::size(guestOnly));
            failed |= diffs != 0 || routed != 0 || guestRouted != long(std::size(guestOnly));
        }

        // The parts on their own, where sin and cos hide them: rem_pio2's n and both words of y (a
        // tiny y[0] makes the kernels ignore y[1], which the third reduction step refines), and the
        // kernels with a random tail y (sin with iy = 1).
        long remDiffs = 0, remChecked = 0, kernelDiffs = 0;
        for (uint64_t bits : inputs) {
            const double x = std::bit_cast<double>(bits);
            const int32_t ix = HighWord(x) & 0x7FFFFFFF;
            if (ix <= 0x3FE921FB || ix > 0x413921FB) continue;
            ppc::State s;
            s.r[1] = 0x80F00000u;
            s.r[2] = 0x8066B100u;
            s.r[3] = 0x80E00000u;
            s.f[1] = bits;
            ppc::Run(0x803929F8u, s, [](uint32_t) { return false; });
            double y[2];
            int32_t n = 0;
            RemPio2(x, y, n);
            ++remChecked;
            if ((int32_t(s.r[3]) != n || ppc::R64(0x80E00000u) != Bits64(y[0]) || ppc::R64(0x80E00008u) != Bits64(y[1])) &&
                ++remDiffs <= 5) {
                std::printf("ftz %d rem_pio2: input %016llX: guest n %d y %016llX %016llX, native n %d y %016llX %016llX\n",
                            ftz, (unsigned long long)bits, int32_t(s.r[3]),
                            (unsigned long long)ppc::R64(0x80E00000u), (unsigned long long)ppc::R64(0x80E00008u), n,
                            (unsigned long long)Bits64(y[0]), (unsigned long long)Bits64(y[1]));
            }
        }
        for (long i = 0; i < count / 4; ++i) {
            const double x = std::uniform_real_distribution<double>(-0.7854, 0.7854)(rng) *
                             ((i & 7) == 0 ? std::exp2(-double(rng() % 40)) : 1.0);
            const double tail = x * std::exp2(-53.0 - double(rng() % 8)) * std::uniform_real_distribution<double>(-1, 1)(rng);
            for (int kernel = 0; kernel < 2; ++kernel) {
                ppc::State s;
                s.r[1] = 0x80F00000u;
                s.r[2] = 0x8066B100u;
                s.r[3] = 1;
                s.f[1] = Bits64(x);
                s.f[2] = Bits64(tail);
                ppc::Run(kernel ? 0x80392D90u : 0x803945ACu, s, [](uint32_t) { return false; });
                const double native = kernel ? KernelCos(x, tail) : KernelSin(x, tail, 1);
                if (s.f[1] != Bits64(native) && ++kernelDiffs <= 5) {
                    std::printf("ftz %d kernel %s: x %016llX y %016llX: guest %016llX native %016llX\n", ftz,
                                kernel ? "cos" : "sin", (unsigned long long)Bits64(x), (unsigned long long)Bits64(tail),
                                (unsigned long long)s.f[1], (unsigned long long)Bits64(native));
                }
            }
        }
        std::printf("ftz %d parts: rem_pio2 %ld inputs, %ld differed; kernels %ld pairs, %ld differed\n", ftz, remChecked,
                    remDiffs, count / 4 * 2, kernelDiffs);
        failed |= remDiffs != 0 || kernelDiffs != 0;
    }
    return failed;
}
