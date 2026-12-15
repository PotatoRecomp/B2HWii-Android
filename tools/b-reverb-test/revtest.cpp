// Host check of the native AXFX reverbs against the game's own code: a tiny PowerPC interpreter runs
// the callback's bytes from main.dol (Gekko single ops as double-then-narrow, as the translator
// does), the native Callback runs on a copy of the same guest RAM, and every byte outside the stack
// must match. Random states, lengths, indices, gains, bus buffers on and off, pre-delay on and off.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   clang++ -std=c++20 -O2 -fno-fast-math -ffp-contract=off -Istub revtest.cpp -o revtest
//   ./revtest ../../assets/basara-heroes/sys/main.dol [trials=300] [seed=12345] [dpl2|standard]
// dpl2 is func_803773E0 (Pro Logic II, four channels), standard func_80376514 (three channels);
// without either, both.
// 2026-12-15: dpl2 75,600 blocks over four seeds, 0 differed; a reassociated sum or a write to the
// early line (SB3Utage's variant) shows within 60 trials.
#include <bit>
#include "../../runtime/src/hle/audio/axfx_reverb_native.cpp"

#include <cinttypes>
#include <random>
#include <string>

static uint32_t Be32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return __builtin_bswap32(v); }
static uint8_t* At(uint32_t a) {
    if (!Memory::Contains(a, 8)) { std::fprintf(stderr, "bad address %08X\n", a); std::exit(2); }
    return Memory::ram + (a - Memory::kBase);
}
static uint32_t R32(uint32_t a) { return Be32(At(a)); }
static void W32(uint32_t a, uint32_t v) { Memory::Write32(a, v); }
static uint64_t R64(uint32_t a) { return (uint64_t(R32(a)) << 32) | R32(a + 4); }
static void W64(uint32_t a, uint64_t v) { W32(a, uint32_t(v >> 32)); W32(a + 4, uint32_t(v)); }

// --- the interpreter ---------------------------------------------------------------------------
struct Ppc {
    uint32_t r[32] = {};
    uint64_t f[32] = {};  // FPR bits (ps0)
    uint32_t ctr = 0, lr = 0;
    bool lt = false, gt = false, eq = false;  // cr0
};
static double D(uint64_t b) { double d; std::memcpy(&d, &b, 8); return d; }
static uint64_t B(double d) { uint64_t b; std::memcpy(&b, &d, 8); return b; }
static double Single(double v) { return double(float(v)); }
static uint32_t Rotl(uint32_t v, int n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
static uint32_t Mask(int mb, int me) {
    uint32_t m = 0;
    for (int i = mb;; i = (i + 1) & 31) { m |= 0x80000000u >> i; if (i == me) break; }
    return m;
}
static uint32_t g_end = 0;

static void Interpret(uint32_t pc, Ppc& s) {
    s.lr = 0xDEAD0000u;
    for (long steps = 0; steps < 50'000'000; ++steps) {
        if (pc == 0xDEAD0000u) return;
        const uint32_t w = R32(pc);
        const int op = w >> 26, rd = (w >> 21) & 31, ra = (w >> 16) & 31, rb = (w >> 11) & 31;
        const int16_t simm = int16_t(w & 0xFFFF);
        const uint16_t uimm = uint16_t(w & 0xFFFF);
        const uint32_t ea0 = (ra ? s.r[ra] : 0) + uint32_t(int32_t(simm));
        uint32_t next = pc + 4;
        switch (op) {
        case 10: {  // cmpli
            const uint32_t a = s.r[ra];
            s.lt = a < uimm; s.gt = a > uimm; s.eq = a == uimm;
            if ((w >> 23) & 7) goto bad;
            break;
        }
        case 11: {  // cmpi
            const int32_t a = int32_t(s.r[ra]);
            s.lt = a < simm; s.gt = a > simm; s.eq = a == simm;
            if ((w >> 23) & 7) goto bad;
            break;
        }
        case 14: s.r[rd] = (ra ? s.r[ra] : 0) + uint32_t(int32_t(simm)); break;              // addi/li
        case 15: s.r[rd] = (ra ? s.r[ra] : 0) + (uint32_t(uimm) << 16); break;               // addis/lis
        case 16: {  // bc
            const int bo = rd, bi = ra;
            const int32_t bd = int32_t(int16_t(w & 0xFFFC));
            bool take;
            if (bo == 16) { take = --s.ctr != 0; }
            else {
                const bool bit = bi == 0 ? s.lt : bi == 1 ? s.gt : bi == 2 ? s.eq : (std::fprintf(stderr, "bi %d\n", bi), std::exit(2), false);
                if (bo == 12) take = bit; else if (bo == 4) take = !bit; else goto bad;
            }
            if (w & 3) goto bad;
            if (take) next = pc + bd;
            break;
        }
        case 18: {  // b / bl
            int32_t li = int32_t(w & 0x03FFFFFC);
            if (li & 0x02000000) li |= ~0x03FFFFFF;
            const uint32_t target = pc + li;
            if (w & 2) goto bad;
            if (w & 1) {
                // _savegpr_24/_restgpr_24 and _savegpr_25/_restgpr_25 (r11-based saves of r24 or r25
                // up to r31): the stack only.
                if (target != 0x803869ACu && target != 0x803869F8u && target != 0x803869B0u &&
                    target != 0x803869FCu) goto bad;
            } else {
                next = target;
            }
            break;
        }
        case 19:
            if (((w >> 1) & 0x3FF) == 16 && rd == 20) { next = s.lr; break; }  // blr
            goto bad;
        case 21: {  // rlwinm
            const int sh = rb, mb = (w >> 6) & 31, me = (w >> 1) & 31;
            if (w & 1) goto bad;
            s.r[ra] = Rotl(s.r[rd], sh) & Mask(mb, me);
            break;
        }
        case 24: s.r[ra] = s.r[rd] | uimm; break;                // ori
        case 27: s.r[ra] = s.r[rd] ^ (uint32_t(uimm) << 16); break;  // xoris
        case 31: {
            const int xo = (w >> 1) & 0x3FF;
            const uint32_t eax = (ra ? s.r[ra] : 0) + s.r[rb];
            switch (xo) {
            case 32: {  // cmpl
                const uint32_t a = s.r[ra], b = s.r[rb];
                s.lt = a < b; s.gt = a > b; s.eq = a == b;
                break;
            }
            case 266: s.r[rd] = s.r[ra] + s.r[rb]; break;  // add
            case 444: s.r[ra] = s.r[rd] | s.r[rb]; break;  // or (mr)
            case 339: {  // mfspr
                const int spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5);
                if (spr == 8) s.r[rd] = s.lr; else goto bad;
                break;
            }
            case 467: {  // mtspr
                const int spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5);
                if (spr == 8) s.lr = s.r[rd]; else if (spr == 9) s.ctr = s.r[rd]; else goto bad;
                break;
            }
            case 535: s.f[rd] = B(double(std::bit_cast<float>(R32(eax)))); break;  // lfsx
            case 663: W32(eax, std::bit_cast<uint32_t>(float(D(s.f[rd])))); break;  // stfsx
            default: goto bad;
            }
            break;
        }
        case 32: s.r[rd] = R32(ea0); break;                                                 // lwz
        case 36: W32(ea0, s.r[rd]); break;                                                  // stw
        case 37: W32(ea0, s.r[rd]); s.r[ra] = ea0; break;                                   // stwu
        case 48: s.f[rd] = B(double(std::bit_cast<float>(R32(ea0)))); break;                 // lfs
        case 50: s.f[rd] = R64(ea0); break;                                                 // lfd
        case 52: W32(ea0, std::bit_cast<uint32_t>(float(D(s.f[rd])))); break;               // stfs
        case 54: W64(ea0, s.f[rd]); break;                                                  // stfd
        case 56: case 60: break;  // psq_l / psq_st of f30/f31 in the prologue/epilogue: the stack only
        case 59: {  // single-precision arithmetic
            const int xo = (w >> 1) & 31, rc = (w >> 6) & 31;
            const double a = D(s.f[ra]), b = D(s.f[rb]), c = D(s.f[rc]);
            if (w & 1) goto bad;
            if (xo == 25) s.f[rd] = B(Single(a * c));       // fmuls
            else if (xo == 21) s.f[rd] = B(Single(a + b));  // fadds
            else if (xo == 20) s.f[rd] = B(Single(a - b));  // fsubs
            else goto bad;
            break;
        }
        case 63: {
            const int xo = (w >> 1) & 0x3FF;
            if (w & 1) goto bad;
            if (xo == 72) s.f[rd] = s.f[rb];  // fmr
            else if (xo == 15) s.f[rd] = 0xFFF8000000000000ull | uint32_t(PpcClampIntegerWordInline(D(s.f[rb])));  // fctiwz
            else goto bad;
            break;
        }
        default:
        bad:
            std::fprintf(stderr, "unsupported instruction %08X at %08X\n", w, pc);
            std::exit(2);
        }
        pc = next;
    }
    std::fprintf(stderr, "runaway\n");
    std::exit(2);
}

// --- the test ------------------------------------------------------------------------------------
constexpr uint32_t kStack = 0x80E00000u, kStackEnd = 0x80F00000u;
extern "C" void func_803773E0(CpuContext* ctx) {
    Ppc s;
    for (int i = 0; i < 32; ++i) s.r[i] = ctx->gpr[i];
    Interpret(0x803773E0u, s);
}
extern "C" void func_80376514(CpuContext* ctx) {
    Ppc s;
    for (int i = 0; i < 32; ++i) s.r[i] = ctx->gpr[i];
    Interpret(0x80376514u, s);
}

static std::vector<uint8_t> LoadDol(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::perror(path); std::exit(2); }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    return d;
}

// One callback, laid out as L says (the native code's own table; the guest code, which never reads
// that table, is the reference, so a wrong offset there shows as a difference).
template <const AxfxReverbNative::Layout& L, int N>
static int Test(const std::vector<uint8_t>& dol, int trials, uint64_t seed) {
    std::vector<uint8_t> ram(Memory::kSize), ramA(Memory::kSize);
    for (int i = 0; i < 18; ++i) {
        const uint32_t off = Be32(&dol[i * 4]), addr = Be32(&dol[0x48 + i * 4]), size = Be32(&dol[0x90 + i * 4]);
        if (size && addr >= Memory::kBase) std::memcpy(&ram[addr - Memory::kBase], &dol[off], size);
    }
    std::mt19937_64 rng(seed);
    auto uni = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
    auto pick = [&](uint32_t lo, uint32_t hi) { return uint32_t(std::uniform_int_distribution<uint64_t>(lo, hi)(rng)); };
    long blocks = 0, mismatches = 0, earlyReturns = 0;
    for (int t = 0; t < trials; ++t) {
        Memory::ram = ram.data();
        uint32_t heap = 0x80800000u;
        auto alloc = [&](uint32_t bytes) { const uint32_t a = heap; heap += (bytes + 31) & ~31u; return a; };
        auto line = [&](uint32_t len, double amp) {
            const uint32_t a = alloc(len * 4);
            for (uint32_t i = 0; i < len; ++i) W32(a + 4 * i, std::bit_cast<uint32_t>(float(uni(-amp, amp))));
            return a;
        };
        auto gain = [&](uint32_t a, double lo, double hi) { W32(a, std::bit_cast<uint32_t>(float(uni(lo, hi)))); };
        const uint32_t S = alloc(0x200);
        for (uint32_t o = 0; o < 0x200; o += 4) W32(S + o, 0);
        const double amp = (t % 3 == 0) ? 1e7 : (t % 3 == 1 ? 3e4 : 1e-30);  // loud, typical, near-subnormal
        const uint32_t earlyLen = pick(3, 300), preLen = (t % 2) ? pick(1, 300) : 0;
        uint32_t combLen[3], apLen[2], lastLen[N];
        for (auto& v : combLen) v = pick(97, 700);
        for (auto& v : apLen) v = pick(20, 300);
        for (auto& v : lastLen) v = pick(20, 300);
        W32(S + L.earlyLen, earlyLen);
        for (int k = 0; k < 3; ++k) W32(S + L.earlyIdx + 4 * k, pick(0, earlyLen - 1));
        for (int k = 0; k < 3; ++k) gain(S + L.taps + 4 * k, -1, 1);
        W32(S + L.preLen, preLen);
        W32(S + L.preIdx, preLen ? pick(0, preLen - 1) : pick(0, 5));
        for (int k = 0; k < 3; ++k) {
            W32(S + L.combLen + 4 * k, combLen[k]);
            W32(S + L.combIdx + 4 * k, pick(0, combLen[k] - 1));
            gain(S + L.combCoef + 4 * k, -0.95, 0.95);
        }
        for (int k = 0; k < 2; ++k) { W32(S + L.apLen + 4 * k, apLen[k]); W32(S + L.apIdx + 4 * k, pick(0, apLen[k] - 1)); }
        gain(S + L.allpass, 0.3, 0.9);
        gain(S + L.damping, 0, 1);
        gain(S + L.mix, 0, 1);
        gain(S + L.tail, 0, 1);
        gain(S + L.gain, 0.2, 1.5);
        gain(S + L.busGain, 0.2, 1.5);
        for (int ch = 0; ch < N; ++ch) {
            W32(S + L.earlyLine + 4 * ch, line(earlyLen, amp));
            if (preLen) W32(S + L.preLine + 4 * ch, line(preLen, amp));
            for (int k = 0; k < 3; ++k) W32(S + L.combLine + 12 * ch + 4 * k, line(combLen[k], amp));
            for (int k = 0; k < 2; ++k) W32(S + L.apLine + 8 * ch + 4 * k, line(apLen[k], amp));
            W32(S + L.lastLine + 4 * ch, line(lastLen[ch], amp));
            W32(S + L.lastIdx + 4 * ch, pick(0, lastLen[ch] - 1));
            W32(S + L.lastLen + 4 * ch, lastLen[ch]);
            W32(S + L.lowpass + 4 * ch, std::bit_cast<uint32_t>(float(uni(-amp, amp))));
        }
        const uint32_t update = alloc(16);
        uint32_t in[N];
        for (int ch = 0; ch < N; ++ch) { in[ch] = alloc(96 * 4); W32(update + 4 * ch, in[ch]); }
        const bool bus = t % 4 >= 2;
        if (bus) {
            const uint32_t bi = alloc(16), bo = alloc(16);
            for (int ch = 0; ch < N; ++ch) { W32(bi + 4 * ch, alloc(96 * 4)); W32(bo + 4 * ch, alloc(96 * 4)); }
            W32(S + L.busIn, bi);
            W32(S + L.busOut, bo);
        }
        for (int b = 0; b < 12; ++b, ++blocks) {
            const int32_t sampleAmp = (t % 3 == 2) ? 3 : (1 << 23);
            for (int ch = 0; ch < N; ++ch) {
                for (int i = 0; i < 96; ++i) W32(in[ch] + 4 * i, uint32_t(int32_t(pick(0, 2 * sampleAmp)) - sampleAmp));
                if (bus) {
                    const uint32_t p = R32(R32(S + L.busIn) + 4 * ch);
                    for (int i = 0; i < 96; ++i) W32(p + 4 * i, uint32_t(int32_t(pick(0, 2 * sampleAmp)) - sampleAmp));
                }
            }
            W32(S + L.flags, (b == 5) ? pick(1, 7) : 0);  // now and then the flag word's early return
            if (b == 5) ++earlyReturns;
            CpuContext ctx{};
            ctx.gpr[1] = kStackEnd - 0x1000;
            ctx.gpr[2] = 0x8066B100u;
            ctx.gpr[13] = 0x80667C80u;
            ctx.gpr[3] = update;
            ctx.gpr[4] = S;
            ramA = ram;
            Memory::ram = ramA.data();
            AxfxReverbNative::Callback<L, N>(&ctx);  // the native one, on the copy
            Memory::ram = ram.data();
            L.translated(&ctx);                     // the game's code, on the original
            const size_t s0 = kStack - Memory::kBase, s1 = kStackEnd - Memory::kBase;
            if (std::memcmp(ram.data(), ramA.data(), s0) != 0 || std::memcmp(ram.data() + s1, ramA.data() + s1, ram.size() - s1) != 0) {
                ++mismatches;
                int shown = 0;
                for (size_t o = 0; o < ram.size() && shown < 6; o += 4) {
                    if (o >= s0 && o < s1) continue;
                    if (std::memcmp(&ram[o], &ramA[o], 4) != 0) {
                        std::printf("trial %d block %d: %08X guest %08X native %08X\n", t, b, uint32_t(Memory::kBase + o),
                                    Be32(&ram[o]), Be32(&ramA[o]));
                        ++shown;
                    }
                }
            }
        }
    }
    std::printf("%s: %ld blocks (%ld flag returns), %ld differed\n", L.name, blocks, earlyReturns, mismatches);
    return mismatches != 0;
}

int main(int argc, char** argv) {
    const auto dol = LoadDol(argc > 1 ? argv[1] : "main.dol");
    const int trials = argc > 2 ? std::atoi(argv[2]) : 300;
    const uint64_t seed = argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 12345;
    const std::string which = argc > 4 ? argv[4] : "";
    int failed = 0;
    if (which != "standard") failed |= Test<AxfxReverbNative::kDpl2, 4>(dol, trials, seed);
    if (which != "dpl2") failed |= Test<AxfxReverbNative::kStandard, 3>(dol, trials, seed);
    return failed;
}
