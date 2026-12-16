// Host check of the native skinning (runtime/src/hle/basara_skinning.cpp and basara_skinning_kernel.h) against
// the translated functions themselves: translated.inc is func_801657C4 and func_8016574C verbatim from the
// generated shards, built here with the runtime's own isa headers (stub/ stands in for guest memory, the flat
// window over one host reservation). Each trial builds a random call, runs the translated function on all
// vertices (A), restores memory, then runs the hook followed by the translated function (B), exactly as
// MKW_STATIC_TRANSLATED_CALL does, and requires memory around every buffer and every register of the context to
// match bit for bit (r6 aside: the hook shortens it and the translated function never writes it back).
// Random calls: positions and normals, 1 to 5000 vertices, matrix indices in runs, at random, constant, with the
// last two equal or not; floats in ordinary ranges, tiny ranges whose results are subnormal, and specials (zeros,
// subnormals, infinities, quiet and signalling NaNs, huge values); GQR6 the game's s16 scale 14, other s16, s8,
// u16 and u8 scales (u8 scale 61's own store path), ignored GQR bits set; and the calls the hook must leave alone
// or cut short: overlapping src/dst, dst over the matrices, buffers across the end of MEM1/MEM2 or outside RAM,
// matrices outside RAM, index 0xFFFFFFFF, an unusual GQR0 or GQR6, fewer than 2 vertices. Flush-to-zero (FPSCR[NI])
// on and off. Then a rough timing of the translated loop against hook + translated loop.
// Build and run: run.sh (x86-64 with g++ and, through the NDK and qemu-aarch64-static, AArch64).
//   skintest [trials=20000] [seed=1] [bench=1]
#include "isa/ppc_isa_quantized.h"
#include "isa/ppc_isa_cr.h"

#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string_view>
#include <vector>

void ShowRuntimeFatalPopup(std::string_view, std::string_view) noexcept { std::abort(); }
extern "C" void DumpHostStackTraceForRuntimeHelper() {}
void MarkFatalErrorReported() {}
// The reserved-encoding entry points of the psq helpers: no trial's GQR reaches them.
static unsigned g_reservedRoutes = 0;
extern "C" double PPC_PsqL(uint32_t, uint32_t, uint32_t) { ++g_reservedRoutes; return 0.0; }
extern "C" void PPC_PsqSt(uint32_t, double, uint32_t, uint32_t) { ++g_reservedRoutes; }

#include "translated.inc"

#ifndef SKIN_HOOK_CPP
#define SKIN_HOOK_CPP "../../runtime/src/hle/basara_skinning.cpp"
#endif
#include SKIN_HOOK_CPP

namespace {

std::mt19937_64 g_rng;
uint64_t R() { return g_rng(); }
uint32_t R32() { return static_cast<uint32_t>(g_rng()); }
uint32_t Below(uint32_t n) { return n == 0 ? 0 : static_cast<uint32_t>(g_rng() % n); }
bool Chance(uint32_t percent) { return Below(100) < percent; }

uint8_t* G(uint32_t a, size_t n) { return SkinTestMemory::At(a, n); }
void W32(uint32_t a, uint32_t v) { BigEndian::Write32(G(a, 4), v); }
void W16(uint32_t a, uint16_t v) { BigEndian::Write16(G(a, 2), v); }

enum class Values { Ordinary, Tiny, Special };

uint32_t FloatBits(Values kind, uint32_t specialPercent) {
    const uint32_t sign = R32() & 0x80000000u, frac = R32() & 0x007FFFFFu;
    if (kind == Values::Special && Chance(specialPercent)) {
        switch (Below(10)) {
        case 0: return sign;                                          // +-0
        case 1: return sign | (frac ? frac : 1u);                     // subnormal
        case 2: return sign | 0x00800000u;                            // FLT_MIN
        case 3: return sign | 0x7F800000u;                            // infinity
        case 4: return sign | 0x7FC00000u | (R32() & 0x003FFFFFu);    // quiet NaN
        case 5: return sign | 0x7F800000u | ((R32() & 0x003FFFFFu) | 1u);  // signalling NaN
        case 6: return sign | ((250u + Below(5)) << 23) | frac;       // huge
        case 7: return sign | ((1u + Below(20)) << 23) | frac;        // tiny normal
        case 8: return sign | 0x7F7FFFFFu;                            // FLT_MAX
        default: return sign | ((100u + Below(60)) << 23) | frac;     // anything in between
        }
    }
    if (kind == Values::Tiny) return sign | ((1u + Below(30)) << 23) | frac;  // 2^-126 .. 2^-97
    return sign | ((119u + Below(12)) << 23) | frac;                          // 2^-8 .. 2^4
}

struct Call {
    bool normals = false;
    uint32_t src = 0, mats = 0, dst = 0, count = 0, matrices = 0;
    uint32_t gqr0 = 0, gqr6 = 0x0E070E07u;
    bool ni = false;
    const char* layout = "";
};

// Where things go: MEM1 or MEM2, apart from one another.
uint32_t Spot(bool mem2, uint32_t bytes) {
    const uint32_t base = mem2 ? 0x90100000u : 0x80100000u;
    const uint32_t room = (mem2 ? 0x03C00000u : 0x01500000u) - bytes;
    return base + (Below(room) & ~3u);
}

// Fills a call's buffers and returns the window [lo, hi) to compare.
void Build(Call& c, uint32_t& lo, uint32_t& hi) {
    const uint32_t ss = c.normals ? 8u : 16u, ds = c.normals ? 6u : 12u;
    const uint32_t n = c.count;
    const bool mem2 = Chance(25);
    c.matrices = 1u + Below(Chance(70) ? 16u : 64u);
    const uint32_t matBytes = c.matrices * 48u;
    const uint32_t srcBytes = n * ss + 16u, dstBytes = n * ds + 16u;
    const uint32_t layout = Below(100);
    // An index 0xFFFFFFFF (positions): half the time with the matrices at the start of MEM1, where its matrix
    // (mats - 48) is outside RAM and the kernel has to hand over before it.
    const bool noIndex = !c.normals && n >= 1 && Chance(8);
    bool constantZero = false;  // every vertex on matrix 0
    c.src = Spot(mem2, srcBytes);
    c.dst = Spot(mem2, dstBytes);
    c.mats = Spot(mem2, matBytes);
    c.layout = "apart";
    // Keep the three apart in the common case (redraw a few times).
    for (int tries = 0; tries < 16; ++tries) {
        if (!BasaraSkinning::Overlaps(c.src, srcBytes, c.dst, dstBytes) &&
            !BasaraSkinning::Overlaps(c.mats, matBytes, c.dst, dstBytes) &&
            !BasaraSkinning::Overlaps(c.mats, matBytes, c.src, srcBytes)) break;
        c.src = Spot(mem2, srcBytes);
        c.dst = Spot(mem2, dstBytes);
        c.mats = Spot(mem2, matBytes);
    }
    if (Chance(10)) {  // unaligned buffers
        c.src += 1u + Below(3);
        c.dst += 1u + Below(3);
        c.mats += 1u + Below(3);
        c.layout = "unaligned";
    }
    if (layout < 4) {  // in place, or nearly
        c.dst = c.src + uint32_t(int32_t(Below(65)) - 32);
        c.layout = "src/dst overlap";
    } else if (layout < 9) {  // dst running over the matrices (the middle of dst on matrix 0)
        c.dst = c.mats - (n / 2u) * ds + uint32_t(int32_t(Below(97)) - 48);
        c.layout = "dst over matrices";
        // Half of these on matrix 0 throughout: the original keeps the matrix it loaded at vertex 0 while dst runs
        // over it, so a translated start late in the call would reload what dst wrote there.
        constantZero = Chance(50);
    } else if (layout < 11) {  // across the end of MEM1 or MEM2
        const uint32_t end = mem2 ? 0x94000000u : 0x81800000u;
        if (Chance(50)) c.src = end - Below(srcBytes);
        else c.dst = end - Below(dstBytes);
        c.layout = "across the end of RAM";
    } else if (layout < 12 || (noIndex && Chance(50))) {  // the matrices at the very start of MEM1 (index
        c.mats = 0x80000000u + Below(32u);                     // 0xFFFFFFFF reaches 0x7FFFFFE0)
        c.layout = "matrices at RAM start";
    } else if (layout < 13) {  // the matrices near the end of MEM1 (high indices leave RAM)
        c.mats = 0x81800000u - Below(48u * 70u);
        c.layout = "matrices at RAM end";
    }

    // Matrices.
    const Values mv = Chance(10) ? Values::Tiny : Chance(25) ? Values::Special : Values::Ordinary;
    const uint32_t specialPercent = 1u + Below(Chance(50) ? 3u : 20u);
    for (uint32_t k = 0; k < c.matrices + 2u; ++k)
        for (uint32_t e = 0; e < 12; ++e) W32(c.mats + k * 48u + e * 4u, FloatBits(mv, specialPercent));

    // Indices.
    std::vector<uint32_t> idx(n);
    const uint32_t pattern = Below(4);
    uint32_t current = Below(c.matrices);
    for (uint32_t i = 0; i < n; ++i) {
        if (constantZero) {
            idx[i] = 0u;
        } else if (pattern == 0) {  // runs
            if (Chance(n > 0 ? 100u / (1u + std::min<uint32_t>(n, 64u) / 4u) : 100u)) current = Below(c.matrices);
            idx[i] = current;
        } else if (pattern == 1) {
            idx[i] = Below(c.matrices);
        } else if (pattern == 2) {
            idx[i] = current;
        } else {
            if (Chance(5)) current = Below(c.matrices);
            idx[i] = current;
        }
    }
    if (n >= 2 && Chance(30)) {  // the last two: same or not
        if (Chance(50)) idx[n - 1] = idx[n - 2];
        else idx[n - 1] = (idx[n - 2] + 1u) % std::max(c.matrices, 2u);
    }
    if (n >= 1 && Chance(8)) {  // an index whose matrix is outside RAM (or past the matrices)
        const uint32_t at = Below(n);
        if (c.normals) idx[at] = 0xF000u + Below(0x1000u);
        else idx[at] = ((0x81900000u - c.mats) / 48u) + Below(64);
    }
    if (noIndex) {  // 0xFFFFFFFF: first, last, second last or anywhere
        const uint32_t where = Below(4);
        const uint32_t at = where == 0 ? 0 : where == 1 ? n - 1 : where == 2 ? (n >= 2 ? n - 2 : 0) : Below(n);
        idx[at] = BasaraSkinning::kNoIndex;
        if (Chance(30) && at + 1 < n) idx[at + 1] = BasaraSkinning::kNoIndex;
    }

    // Vertices.
    const Values vv = Chance(10) ? Values::Tiny : Chance(25) ? Values::Special : Values::Ordinary;
    const Values tinyInputs = vv == Values::Tiny ? Values::Ordinary : vv;  // tiny matrices, ordinary inputs
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t s = c.src + i * ss;
        if (c.normals) {
            for (uint32_t b = 0; b < 6; ++b) *G(s + b, 1) = uint8_t(R32());
            if (Chance(5)) W16(s, Chance(50) ? 0x7FFF : 0x8000);
            W16(s + 6, uint16_t(idx[i]));
        } else {
            for (uint32_t e = 0; e < 3; ++e) W32(s + e * 4u, FloatBits(mv == Values::Tiny ? tinyInputs : vv, specialPercent));
            W32(s + 12, idx[i]);
        }
    }
    for (uint32_t i = 0; i < n * ds; ++i) *G(c.dst + i, 1) = uint8_t(R32());

    // Compare window: every buffer and the matrices the indices reach in RAM, with a margin.
    uint64_t l = std::min({uint64_t(c.src), uint64_t(c.dst), uint64_t(c.mats)});
    uint64_t h = std::max({uint64_t(c.src) + n * ss, uint64_t(c.dst) + n * ds, uint64_t(c.mats) + matBytes + 96u});
    l = l >= 256u ? l - 256u : 0u;
    h = std::min<uint64_t>(h + 256u, SkinTestMemory::kHigh);
    lo = uint32_t(l);
    hi = uint32_t(h);
}

uint32_t RandomGqr6() {
    const uint32_t pick = Below(100);
    uint32_t type, ls, ss;
    if (pick < 40) return 0x0E070E07u;  // the game's (OSInit): s16, scale 14 both ways
    if (pick < 55) { type = 7u; ls = Below(64); ss = Chance(50) ? ls : Below(64); }
    else if (pick < 70) { type = 6u; ls = Below(64); ss = Chance(50) ? ls : Below(64); }
    else if (pick < 78) { type = 5u; ls = Below(64); ss = Below(64); }
    else if (pick < 86) { type = 4u; ls = Below(64); ss = Chance(40) ? 61u : Below(64); }
    else if (pick < 92) { return (Below(64) << 24) | (7u << 16) | (Below(64) << 8) | 6u; }  // load s16, store s8
    else if (pick < 95) { return 0u; }                                                      // float: left alone
    else { type = 7u; ls = 14u; ss = 14u; }
    uint32_t gqr = (ls << 24) | (type << 16) | (ss << 8) | type;
    if (Chance(30)) gqr |= R32() & 0xC0F8C0F8u;  // bits the psq helpers ignore
    return gqr;
}

struct Totals {
    uint64_t trials = 0, mismatches = 0, nativeTrials = 0, vertices = 0, nativeVertices = 0, nanStops = 0;
    uint64_t declined = 0, cutShort = 0, slowAccesses = 0;
};

void Report(const char* what, const Totals& t) {
    std::printf("%-28s trials %8" PRIu64 "  mismatches %" PRIu64 "  native in %" PRIu64 " (%" PRIu64 " left whole, %" PRIu64
                " cut short)  vertices %" PRIu64 " of which native %" PRIu64 " (%.1f %%), cut short at a NaN %" PRIu64 "\n",
                what, t.trials, t.mismatches, t.nativeTrials, t.declined, t.cutShort, t.vertices, t.nativeVertices,
                t.vertices ? 100.0 * double(t.nativeVertices) / double(t.vertices) : 0.0, t.nanStops);
}

void RandomContext(CpuContext& ctx, const Call& c) {
    std::memset(&ctx, 0, sizeof(ctx));
    for (uint32_t& r : ctx.gpr) r = R32();
    for (PPC_FPR& f : ctx.fpr) f.raw = R();
    ctx.cr = R32();
    ctx.lr = R32();
    ctx.ctr = R32();
    ctx.xer = R32() & 0xE000007Fu;
    ctx.fpscr = c.ni ? 4u : 0u;
    for (uint32_t& g : ctx.gqr) g = R32();
    ctx.gqr[0] = c.gqr0;
    ctx.gqr[6] = c.gqr6;
    ctx.gpr[3] = c.src;
    ctx.gpr[4] = c.mats;
    ctx.gpr[5] = c.dst;
    ctx.gpr[6] = c.count;
}

const char* Describe(const Call& c) {
    static char text[256];
    std::snprintf(text, sizeof(text), "%s n=%u src=%08X mats=%08X(%u) dst=%08X gqr0=%08X gqr6=%08X ni=%d layout=%s",
                  c.normals ? "normals" : "positions", c.count, c.src, c.mats, c.matrices, c.dst, c.gqr0, c.gqr6,
                  c.ni ? 1 : 0, c.layout);
    return text;
}

bool RunTrial(const Call& c0, Totals& t, bool verbose) {
    Call c = c0;
    uint32_t lo = 0, hi = 0;
    Build(c, lo, hi);
    MkwApplyHostNiMode(c.ni ? 4u : 0u);
    const size_t window = hi - lo;
    std::vector<uint8_t> init(G(lo, window), G(lo, window) + window), afterA;
    CpuContext a, b;
    RandomContext(a, c);
    b = a;
    ++t.trials;
    t.vertices += c.count;
    const uint32_t slowBefore = SkinTestMemory::slowAccesses;
    if (c.count != 0) {  // the guest loop with r6 = 0 runs 2^32 times; only the hook is checked then
        if (c.normals) Translated_8016574C(&a); else Translated_801657C4(&a);
        afterA.assign(G(lo, window), G(lo, window) + window);
        std::memcpy(G(lo, window), init.data(), window);
    } else {
        afterA = init;
    }
    g_stats.nanStops.store(0);
    if (c.normals) BasaraSkinning_BeforeNormals(&b); else BasaraSkinning_BeforePositions(&b);
    const uint32_t done = c.count - b.gpr[6];
    const uint64_t nanStop = g_stats.nanStops.exchange(0);  // (the hook's 30 s line then shows none)
    if (c.count != 0) {
        if (c.normals) Translated_8016574C(&b); else Translated_801657C4(&b);
    }
    t.slowAccesses += SkinTestMemory::slowAccesses - slowBefore;
    t.nanStops += nanStop;
    if (done != 0) {
        ++t.nativeTrials;
        t.nativeVertices += done;
        if (done + 2u < c.count) ++t.cutShort;
    } else {
        ++t.declined;
    }
    bool ok = true;
    char why[256] = "";
    if (std::memcmp(G(lo, window), afterA.data(), window) != 0) {
        size_t at = 0;
        while (G(lo, window)[at] == afterA[at]) ++at;
        std::snprintf(why, sizeof(why), "memory differs first at %08X (dst+%d): translated %02X, hook %02X",
                      unsigned(lo + at), int(lo + at - c.dst), afterA[at], G(lo, window)[at]);
        ok = false;
        if (verbose && lo + at >= c.dst) {  // the vertex: its input, its matrix, both results
            const uint32_t ss = c.normals ? 8u : 16u, ds = c.normals ? 6u : 12u;
            const uint32_t v = uint32_t(lo + at - c.dst) / ds;
            const uint32_t s = c.src + v * ss;
            const uint32_t index = c.normals ? BigEndian::Read16(G(s + 6, 2)) : BigEndian::Read32(G(s + 12, 4));
            std::printf("  vertex %u index %u in:", v, index);
            for (uint32_t i = 0; i < ss; ++i) std::printf(" %02X", init[s - lo + i]);
            std::printf("\n  matrix:");
            for (uint32_t i = 0; i < 48; i += 4) std::printf(" %08X", BigEndian::Read32(G(c.mats + index * 48u + i, 4)));
            std::printf("\n  translated:");
            for (uint32_t i = 0; i < ds; ++i) std::printf(" %02X", afterA[c.dst + v * ds - lo + i]);
            std::printf("\n  hook:      ");
            for (uint32_t i = 0; i < ds; ++i) std::printf(" %02X", G(lo, window)[c.dst + v * ds - lo + i]);
            std::printf("\n");
        }
    }
    const uint32_t r6b = b.gpr[6];
    b.gpr[6] = a.gpr[6];
    if (ok && std::memcmp(&a, &b, sizeof(a)) != 0) {
        const char* reg = "other";
        int index = -1;
        for (int i = 0; i < 32; ++i) if (a.gpr[i] != b.gpr[i]) { reg = "r"; index = i; break; }
        if (index < 0) for (int i = 0; i < 32; ++i) if (a.fpr[i].raw != b.fpr[i].raw) { reg = "f"; index = i; break; }
        if (index < 0 && a.cr != b.cr) reg = "cr";
        if (index < 0 && a.ctr != b.ctr) reg = "ctr";
        std::snprintf(why, sizeof(why), "registers differ: %s%d (done %u)", reg, index, done);
        ok = false;
    }
    if (c.count == 0 && (done != 0 || r6b != 0)) {
        std::snprintf(why, sizeof(why), "hook touched a zero-count call");
        ok = false;
    }
    if (!ok) {
        ++t.mismatches;
        if (verbose) std::printf("MISMATCH trial %" PRIu64 ": %s: %s (native %u)\n", t.trials, Describe(c), why, done);
    }
    std::memcpy(G(lo, window), init.data(), window);  // leave RAM as found (only the window was touched)
    return ok;
}

uint32_t RandomCount() {
    const uint32_t pick = Below(100);
    if (pick < 2) return 0;
    if (pick < 6) return 1;
    if (pick < 10) return 2;
    if (pick < 14) return 3;
    if (pick < 50) return 4u + Below(61);
    if (pick < 97) return 65u + Below(536);
    return 1000u + Below(4001);
}

void Bench() {
    // 1024 positions in 16 runs of one matrix, and 1024 s16 normals likewise; flush-to-zero off.
    MkwApplyHostNiMode(0);
    const uint32_t n = 1024, src = 0x80200000u, mats = 0x80300000u, dst = 0x80400000u;
    for (int normals = 0; normals < 2; ++normals) {
        const uint32_t ss = normals ? 8u : 16u;
        for (uint32_t k = 0; k < 16; ++k)
            for (uint32_t e = 0; e < 12; ++e) W32(mats + k * 48u + e * 4u, FloatBits(Values::Ordinary, 0));
        for (uint32_t i = 0; i < n; ++i) {
            if (normals) {
                for (uint32_t b = 0; b < 6; ++b) *G(src + i * ss + b, 1) = uint8_t(R32());
                W16(src + i * ss + 6, uint16_t(i / 64u));
            } else {
                for (uint32_t e = 0; e < 3; ++e) W32(src + i * ss + e * 4u, FloatBits(Values::Ordinary, 0));
                W32(src + i * ss + 12, i / 64u);
            }
        }
        Call c;
        c.normals = normals != 0;
        c.src = src; c.mats = mats; c.dst = dst; c.count = n; c.gqr6 = 0x0E070E07u;
        double best[2] = {1e30, 1e30};
        for (int round = 0; round < 5; ++round) {
            for (int withHook = 0; withHook < 2; ++withHook) {
                const auto start = std::chrono::steady_clock::now();
                for (int rep = 0; rep < 200; ++rep) {
                    CpuContext ctx;
                    RandomContext(ctx, c);
                    if (withHook) {
                        if (normals) BasaraSkinning_BeforeNormals(&ctx); else BasaraSkinning_BeforePositions(&ctx);
                    }
                    if (normals) Translated_8016574C(&ctx); else Translated_801657C4(&ctx);
                }
                const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / (200.0 * n);
                best[withHook] = std::min(best[withHook], ns);
            }
        }
        std::printf("bench %-9s translated %.2f ns/vertex, hook + translated %.2f ns/vertex (%.1fx)\n",
                    normals ? "normals" : "positions", best[0], best[1], best[0] / best[1]);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const long trials = argc > 1 ? std::atol(argv[1]) : 20000;
    g_rng.seed(argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 1);
    const bool bench = argc > 3 ? std::atoi(argv[3]) != 0 : true;
    std::printf("skintest: %s, %ld trials\n",
#if defined(__aarch64__)
                "AArch64",
#else
                "x86-64",
#endif
                trials);
    Totals all[2][2];  // [normals][ni]
    long printed = 0;
    for (long i = 0; i < trials; ++i) {
        Call c;
        c.normals = Chance(50);
        c.ni = Chance(50);
        c.count = RandomCount();
        c.gqr0 = Chance(4) ? (c.normals ? (Chance(50) ? 0x00000007u : 0x00070007u) : 0x00070007u) : 0u;
        c.gqr6 = c.normals ? RandomGqr6() : R32();
        if (!RunTrial(c, all[c.normals][c.ni], printed < 20)) ++printed;
    }
    uint64_t mismatches = 0;
    for (int normals = 0; normals < 2; ++normals)
        for (int ni = 0; ni < 2; ++ni) {
            char name[64];
            std::snprintf(name, sizeof(name), "%s, NI %s", normals ? "normals" : "positions", ni ? "on" : "off");
            Report(name, all[normals][ni]);
            mismatches += all[normals][ni].mismatches;
        }
    uint64_t slow = 0;
    for (auto& row : all) for (auto& t : row) slow += t.slowAccesses;
    std::printf("reserved psq routes reached: %u, slow memory accesses: %" PRIu64 "\n", g_reservedRoutes, slow);
    std::printf("native: %s\n", mismatches == 0 ? "bit-identical in every trial" : "MISMATCHES");
    if (bench && mismatches == 0) Bench();
    return mismatches == 0 ? 0 : 1;
}
