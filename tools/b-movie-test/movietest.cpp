// Host check of the native Sofdec pieces (runtime/src/hle/basara_movie_native.cpp and basara_movie_kernel.h)
// against the translated functions themselves: translated.inc is copied verbatim out of the generated shards by
// extract.py (run.sh does it), built here with the runtime's own isa headers; stub/ stands in for guest memory,
// the flat window over one host reservation, with main.dol's sections loaded where the console has them (the
// translated code reads its jump tables and the decoder's constant tables from there).
//
// Each trial builds a random call, runs the translated function (A), restores memory, runs the native entry the
// redirect installs (B), and requires the bytes around the call's buffers to match. Then the declining paths
// (inconsistent blocks, checked access, compare mode) and a rough timing.
//   movietest DOL [trials=200000] [seed=1] [bench=1]
#include "ppc_runtime.h"
#include "abi_bridge.h"
#include "memory.h"

#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string_view>
#include <vector>

void ShowRuntimeFatalPopup(std::string_view, std::string_view) noexcept { std::abort(); }

#include "translated.inc"

void TestDispatch(uint32_t target, CpuContext* ctx) {
    for (const TranslatedEntry& e : kTranslatedEntries) {
        if (e.address == target) {
            e.entry(ctx);
            return;
        }
    }
    std::fprintf(stderr, "TestDispatch: no translated function at %08X (extract it too)\n", target);
    std::abort();
}

#include "../../runtime/src/hle/basara_movie_native.cpp"
#include "../../aurora/lib/gfx/rgba8_tile.hpp"

namespace {

namespace K = BasaraMovieKernel;
using BasaraMovieNative::g_compare;
using BasaraMovieNative::g_stats;
using BasaraMovieNative::Stats;

std::mt19937_64 g_rng;
uint32_t R32() { return static_cast<uint32_t>(g_rng()); }
uint32_t Below(uint32_t n) { return n == 0 ? 0 : static_cast<uint32_t>(g_rng() % n); }
bool Chance(uint32_t percent) { return Below(100) < percent; }

uint8_t* G(uint32_t a, size_t n = 1) { return MovieTestMemory::At(a, n); }
void W16(uint32_t a, uint16_t v) { BigEndian::Write16(G(a, 2), v); }

void LoadDol(const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        std::fprintf(stderr, "cannot open %s\n", path);
        std::exit(2);
    }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    const auto be = [&](size_t off) { return BigEndian::Read32(d.data() + off); };
    for (int i = 0; i < 18; ++i) {
        const uint32_t off = be(4 * i), addr = be(0x48 + 4 * i), size = be(0x90 + 4 * i);
        if (size != 0) std::memcpy(G(addr, size), d.data() + off, size);
    }
}

const RawDispatchRecord& Redirect(uint32_t address) {
    const RawDispatchRecord* r = TranslatedFunctionRegistry::FindRuntimeRedirect(address);
    if (r == nullptr) {
        std::fprintf(stderr, "no redirect installed for %08X\n", address);
        std::exit(1);
    }
    return *r;
}

CpuContext FreshContext() {
    CpuContext c{};
    for (uint32_t& r : c.gpr) r = R32();
    c.gpr[1] = 0x80F00000u;  // a stack: the translated functions keep their frames below it
    c.cr = R32();
    c.xer = R32() & 0xE0000000u;
    c.ctr = R32();
    c.lr = R32();
    return c;
}

int g_failures = 0;

void Fail(const char* what, uint32_t trial, const uint8_t* a, const uint8_t* b, size_t n, uint32_t base) {
    if (g_failures++ >= 8) return;
    std::printf("MISMATCH %s, trial %u:\n", what, trial);
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            std::printf("  first at 0x%08X: translated %02X native %02X\n", base + static_cast<uint32_t>(i), a[i],
                        b[i]);
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// IDCT

constexpr uint32_t kBlockArea = 0x80700000u;
constexpr uint32_t kGuard = 256;  // compared on each side of the block

int16_t RandomCoefficient(int kind) {
    switch (kind) {
    case 0: return static_cast<int16_t>((Chance(50) ? 1 : -1) * static_cast<int>(1 + Below(16)));
    case 1: return static_cast<int16_t>(static_cast<int>(Below(4096)) - 2048);
    case 2: return static_cast<int16_t>(R32());
    default: {
        static const int16_t kEdge[] = {32767, -32768, 32766, -32767, 2047, -2048, 1, -1, 16384, -16384};
        return kEdge[Below(sizeof(kEdge) / sizeof(kEdge[0]))];
    }
    }
}

// The column pass the translated code picks for this block (804A75B0's index): a coverage count only.
uint32_t ColumnVariant(const uint8_t* block, uint32_t pattern) {
    const uint8_t* e = G(K::kIdctPatternTable + 16 * pattern, 16);
    uint32_t mask = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(e[0])));
    static const uint8_t kRowBit[8] = {0x7F, 0xF7, 0xBF, 0xFB, 0xDF, 0xFD, 0xEF, 0xFE};
    const int rows = static_cast<int8_t>(e[1]);
    for (int r = 0; r < rows; ++r) {
        const int last = e[2 + r] > 7 ? 7 : e[2 + r];
        bool zero = true;
        for (int c = 0; c <= last; ++c) zero &= K::LoadS16(block + 16 * r + 2 * c) == 0;
        if (zero) mask &= kRowBit[r];
    }
    return ((mask >> 3) & 0x1Eu) | ((mask & 0xFu) == 0 ? 1u : 0u);
}

struct IdctCall {
    uint32_t block = 0;
    int32_t code = 0;
    bool consistent = true;
};

IdctCall MakeIdctCall() {
    IdctCall c;
    c.block = kBlockArea + 0x1000u + 32u * Below(1024);
    uint8_t* b = G(c.block, 128);
    std::memset(b, 0, 128);
    const uint32_t what = Below(100);
    const int kind = static_cast<int>(Below(4));
    if (what < 8) {  // DC only
        c.code = 0;
        W16(c.block, static_cast<uint16_t>(RandomCoefficient(kind)));
        if (Chance(30)) {  // the DC path reads only c0: others may hold anything
            for (int i = 1; i < 64; ++i) W16(c.block + 2 * i, static_cast<uint16_t>(RandomCoefficient(kind)));
        }
    } else if (what < 20) {  // one coefficient
        c.code = static_cast<int32_t>(1 + Below(63));
        W16(c.block + 2 * c.code, static_cast<uint16_t>(RandomCoefficient(kind)));
        if (Chance(5)) c.code = static_cast<int32_t>(64 + Below(200));  // declined: past the table
    } else {  // the AAN transform
        const uint32_t pattern = 1 + Below(63);
        c.code = -static_cast<int32_t>(pattern);
        const uint64_t allowed = K::IdctAllowedFromEntry(G(K::kIdctPatternTable + 16 * pattern, 16));
        const uint32_t density = Below(101);
        for (int i = 0; i < 64; ++i) {
            if ((allowed >> i & 1) && Below(100) < density) {
                W16(c.block + 2 * i, static_cast<uint16_t>(RandomCoefficient(kind)));
            }
        }
        if (Chance(10)) {  // whole rows of zeros, to reach the row and column shortcuts
            for (int r = 0; r < 8; ++r) {
                if (Chance(50)) std::memset(b + 16 * r, 0, 16);
            }
        }
        if (allowed != ~uint64_t{0} && Chance(4)) {  // a coefficient outside the pattern: declined
            int i;
            do i = static_cast<int>(Below(64));
            while (allowed >> i & 1);
            W16(c.block + 2 * i, static_cast<uint16_t>(RandomCoefficient(kind) | 1));
            c.consistent = false;
        }
    }
    return c;
}

void TestIdct(uint32_t trials) {
    const RawDispatchRecord& native = Redirect(0x804275DCu);
    // The impulse table (8062F280) is built by 804275F0 at start; any values serve the arithmetic here.
    for (uint32_t i = 0; i < 64 * 64; ++i) W16(K::kIdctImpulseTable + 2 * i, static_cast<uint16_t>(RandomCoefficient(Below(4))));
    uint32_t coverage[32] = {}, codes[3] = {};
    std::vector<uint8_t> before(128 + 2 * kGuard), a(before.size());
    const Stats start = g_stats;
    for (uint32_t t = 0; t < trials; ++t) {
        const IdctCall call = MakeIdctCall();
        const uint32_t lo = call.block - kGuard;
        std::memcpy(before.data(), G(lo, before.size()), before.size());
        if (call.code < 0 && call.consistent) ++coverage[ColumnVariant(G(call.block, 128), -call.code)];
        ++codes[call.code == 0 ? 0 : call.code > 0 ? 1 : 2];
        CpuContext ca = FreshContext();
        ca.gpr[3] = call.block;
        ca.gpr[4] = static_cast<uint32_t>(call.code);
        CpuContext cb = ca;
        func_804275DC(&ca);
        std::memcpy(a.data(), G(lo, a.size()), a.size());
        std::memcpy(G(lo, before.size()), before.data(), before.size());
        native.entry(&cb);
        if (std::memcmp(a.data(), G(lo, a.size()), a.size()) != 0) {
            Fail("IDCT", t, a.data(), G(lo, a.size()), a.size(), lo);
            std::printf("  shape %d, consistent %d\n", call.code, call.consistent);
        }
    }
    std::printf("IDCT: %u trials (%u DC, %u one-coefficient, %u AAN); native %llu DC, %llu single, %llu full, "
                "%llu declined\n",
                trials, codes[0], codes[1], codes[2],
                static_cast<unsigned long long>(g_stats.idctDc - start.idctDc),
                static_cast<unsigned long long>(g_stats.idctSingle - start.idctSingle),
                static_cast<unsigned long long>(g_stats.idctFull - start.idctFull),
                static_cast<unsigned long long>(g_stats.idctDeclined - start.idctDeclined));
    std::printf("IDCT column passes reached (804A75B0 index: count):");
    for (int i = 0; i < 32; ++i) std::printf(" %d:%u", i, coverage[i]);
    std::printf("\n");

    // Scalar and vector forms against each other on unconstrained blocks (every coefficient random).
    if (K::kIdctVector) {
#if defined(__aarch64__)
        uint32_t bad = 0;
        for (uint32_t t = 0; t < trials; ++t) {
            uint8_t x[128], y[128];
            const int kind = static_cast<int>(Below(4));
            for (int i = 0; i < 64; ++i) K::StoreU16(x + 2 * i, static_cast<uint16_t>(Chance(50) ? RandomCoefficient(kind) : 0));
            std::memcpy(y, x, sizeof(x));
            K::IdctFullScalar(x);
            K::IdctFullVector(y);
            bad += std::memcmp(x, y, sizeof(x)) != 0;
        }
        std::printf("IDCT vector vs scalar: %u blocks, %u differ\n", trials, bad);
        if (bad != 0) ++g_failures;
#endif
    }

    // Checked access (large host pages): every call to the translated code, same bytes.
    GuestFlat::g_testCheckedAccess = true;
    const uint64_t declinedBefore = g_stats.idctDeclined;
    for (uint32_t t = 0; t < 2000; ++t) {
        const IdctCall call = MakeIdctCall();
        const uint32_t lo = call.block - kGuard;
        std::memcpy(before.data(), G(lo, before.size()), before.size());
        CpuContext ca = FreshContext();
        ca.gpr[3] = call.block;
        ca.gpr[4] = static_cast<uint32_t>(call.code);
        CpuContext cb = ca;
        func_804275DC(&ca);
        std::memcpy(a.data(), G(lo, a.size()), a.size());
        std::memcpy(G(lo, before.size()), before.data(), before.size());
        native.entry(&cb);
        if (std::memcmp(a.data(), G(lo, a.size()), a.size()) != 0) Fail("IDCT checked access", t, a.data(), G(lo, a.size()), a.size(), lo);
    }
    GuestFlat::g_testCheckedAccess = false;
    if (g_stats.idctDeclined - declinedBefore != 2000) {
        std::printf("IDCT checked access: %llu of 2000 declined\n",
                    static_cast<unsigned long long>(g_stats.idctDeclined - declinedBefore));
        ++g_failures;
    }

    // Compare mode: the translated result kept, no mismatch counted.
    g_compare = true;
    const uint64_t mismatchesBefore = g_stats.idctMismatch;
    for (uint32_t t = 0; t < 5000; ++t) {
        const IdctCall call = MakeIdctCall();
        const uint32_t lo = call.block - kGuard;
        std::memcpy(before.data(), G(lo, before.size()), before.size());
        CpuContext ca = FreshContext();
        ca.gpr[3] = call.block;
        ca.gpr[4] = static_cast<uint32_t>(call.code);
        CpuContext cb = ca;
        func_804275DC(&ca);
        std::memcpy(a.data(), G(lo, a.size()), a.size());
        std::memcpy(G(lo, before.size()), before.data(), before.size());
        native.entry(&cb);
        if (std::memcmp(a.data(), G(lo, a.size()), a.size()) != 0) Fail("IDCT compare mode", t, a.data(), G(lo, a.size()), a.size(), lo);
    }
    g_compare = false;
    if (g_stats.idctMismatch != mismatchesBefore) {
        std::printf("IDCT compare mode counted %llu mismatches\n",
                    static_cast<unsigned long long>(g_stats.idctMismatch - mismatchesBefore));
        ++g_failures;
    }
}

void BenchIdct() {
    const RawDispatchRecord& native = Redirect(0x804275DCu);
    std::vector<IdctCall> calls;
    std::vector<uint8_t> blocks;
    for (int i = 0; i < 4096; ++i) {
        IdctCall c;
        do c = MakeIdctCall();
        while (c.code >= 0 || !c.consistent);
        calls.push_back(c);
        blocks.insert(blocks.end(), G(c.block, 128), G(c.block, 128) + 128);
    }
    const auto run = [&](bool useNative) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int rep = 0; rep < 20; ++rep) {
            for (size_t i = 0; i < calls.size(); ++i) {
                std::memcpy(G(calls[i].block, 128), blocks.data() + 128 * i, 128);
                CpuContext c{};
                c.gpr[1] = 0x80F00000u;
                c.gpr[3] = calls[i].block;
                c.gpr[4] = static_cast<uint32_t>(calls[i].code);
                if (useNative) native.entry(&c);
                else func_804275DC(&c);
            }
        }
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
               (20.0 * calls.size());
    };
    double translated = 1e30, nat = 1e30;
    for (int round = 0; round < 7; ++round) {
        translated = std::min(translated, run(false));
        nat = std::min(nat, run(true));
    }
    std::printf("IDCT timing (AAN blocks, incl. a 128-byte copy, best of 7): translated %.0f ns, native %.0f ns a call\n",
                translated, nat);
}

// ---------------------------------------------------------------------------------------------------------------
// YUV to RGBA8 tiles: the vector form against the plain one (hle/basara_movie.cpp's, the HLE's reference).

float RandomTableValue(int kind) {
    switch (kind) {
    case 0: return static_cast<float>(static_cast<int>(Below(256)));                    // whole numbers
    case 1: return (static_cast<float>(R32()) / 4294967296.0f) * 300.0f - 150.0f;      // the game's range and past
    case 2: {                                                                            // near the clamp edges
        static const float kEdge[] = {0.0f, -0.0f, 255.0f, 254.99998f, 255.00002f, -0.00001f, 0.99999f, 1.0f,
                                      127.5f, 1e-40f, -1e-40f, 1e30f, -1e30f};
        return kEdge[Below(sizeof(kEdge) / sizeof(kEdge[0]))];
    }
    default: {
        const uint32_t bits = R32();
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        return f != f ? 0.0f : f;  // any finite or infinite value (no table holds a NaN)
    }
    }
}

void TestYuv(uint32_t trials) {
    if (!K::kYuvVector) {
        std::printf("YUV: no vector form on this host (the plain one is the HLE's)\n");
        return;
    }
#if defined(__aarch64__)
    std::vector<uint8_t> planes(8 * 1024), a, b;
    uint32_t bad = 0, pixels = 0;
    for (uint32_t t = 0; t < trials / 20 + 1; ++t) {
        K::YuvTables tab;
        const int kind = static_cast<int>(Below(4));
        float* const cols[5] = {tab.y, tab.gu, tab.bu, tab.rv, tab.gv};
        for (float* c : cols) {
            for (int i = 0; i < 256; ++i) c[i] = RandomTableValue(Chance(80) ? kind : static_cast<int>(Below(4)));
        }
        tab.alpha = static_cast<uint8_t>(R32());
        const uint32_t n = 1 + Below(140);
        for (uint8_t& p : planes) p = static_cast<uint8_t>(R32());
        const uint8_t* const y4[4] = {planes.data(), planes.data() + 1024, planes.data() + 2048, planes.data() + 3072};
        const uint8_t* const u2[2] = {planes.data() + 4096, planes.data() + 5120};
        const uint8_t* const v2[2] = {planes.data() + 6144, planes.data() + 7168};
        a.assign(size_t{n} * 64u, 0xAB);
        b.assign(size_t{n} * 64u, 0xCD);
        K::YuvTileRowScalar(tab, y4, u2, v2, a.data(), n);
        K::YuvTileRowVector(tab, y4, u2, v2, b.data(), n);
        pixels += 16 * n;
        if (a != b && bad++ < 4) {
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] != b[i]) {
                    std::printf("YUV MISMATCH trial %u, %u tiles: byte %zu plain %02X vector %02X\n", t, n, i, a[i], b[i]);
                    break;
                }
            }
        }
    }
    std::printf("YUV: %u pixels in random tile rows, %u rows differ\n", pixels, bad);
    if (bad != 0) ++g_failures;
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// aurora's RGBA8 tile conversion (aurora/lib/gfx/rgba8_tile.hpp, used by BuildRGBA8FromGCN for whole tiles): the
// new loop against the per-texel loop it replaced, both copied from texture_convert.cpp, on random sizes and mips.

std::vector<uint8_t> Rgba8PerTexel(uint32_t width, uint32_t height, uint32_t mips, const uint8_t* in) {
    std::vector<uint8_t> out;
    uint32_t w = width, h = height;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        const size_t base = out.size();
        out.resize(base + size_t{w} * h * 4, 0xEE);
        uint8_t* target0 = out.data() + base;
        const uint32_t bwidth = (w + 3) / 4, bheight = (h + 3) / 4;
        for (uint32_t by = 0; by < bheight; ++by) {
            const uint32_t baseY = by * 4;
            for (uint32_t bx = 0; bx < bwidth; ++bx) {
                const uint32_t baseX = bx * 4;
                for (uint32_t c = 0; c < 2; ++c) {
                    for (uint32_t y = 0; y < 4; ++y) {
                        for (size_t x = 0; x < 4; ++x) {
                            if (baseX + x >= w || baseY + y >= h) continue;
                            uint8_t* t = target0 + ((baseY + y) * w + baseX + x) * 4;
                            if (c != 0) {
                                t[1] = in[x * 2];
                                t[2] = in[x * 2 + 1];
                            } else {
                                t[3] = in[x * 2];
                                t[0] = in[x * 2 + 1];
                            }
                        }
                        in += 8;
                    }
                }
            }
        }
        if (w > 1) w /= 2;
        if (h > 1) h /= 2;
    }
    return out;
}

std::vector<uint8_t> Rgba8Tiles(uint32_t width, uint32_t height, uint32_t mips, const uint8_t* in) {
    std::vector<uint8_t> out;
    uint32_t w = width, h = height;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        const size_t base = out.size();
        out.resize(base + size_t{w} * h * 4, 0xEE);
        uint8_t* target0 = out.data() + base;
        const uint32_t bwidth = (w + 3) / 4, bheight = (h + 3) / 4;
        for (uint32_t by = 0; by < bheight; ++by) {
            const uint32_t baseY = by * 4;
            for (uint32_t bx = 0; bx < bwidth; ++bx) {
                const uint32_t baseX = bx * 4;
                if (baseX + 4 <= w && baseY + 4 <= h) {
                    aurora::gfx::convert_rgba8_tile(in, target0 + (size_t{baseY} * w + baseX) * 4, w);
                    in += 64;
                    continue;
                }
                for (uint32_t c = 0; c < 2; ++c) {
                    for (uint32_t y = 0; y < 4; ++y) {
                        for (size_t x = 0; x < 4; ++x) {
                            if (baseX + x >= w || baseY + y >= h) continue;
                            uint8_t* t = target0 + ((baseY + y) * w + baseX + x) * 4;
                            if (c != 0) {
                                t[1] = in[x * 2];
                                t[2] = in[x * 2 + 1];
                            } else {
                                t[3] = in[x * 2];
                                t[0] = in[x * 2 + 1];
                            }
                        }
                        in += 8;
                    }
                }
            }
        }
        if (w > 1) w /= 2;
        if (h > 1) h /= 2;
    }
    return out;
}

void TestRgba8Tiles(uint32_t trials) {
    uint32_t bad = 0, texels = 0;
    std::vector<uint8_t> data;
    for (uint32_t t = 0; t < trials / 200 + 4; ++t) {
        uint32_t w, h, mips;
        if (t == 0) {
            w = 512, h = 448, mips = 1;  // the movie's picture
        } else {
            w = 1 + Below(Chance(50) ? 64 : 600);
            h = 1 + Below(Chance(50) ? 64 : 500);
            mips = Chance(70) ? 1 : 1 + Below(6);
        }
        size_t bytes = 0;
        for (uint32_t m = 0, mw = w, mh = h; m < mips; ++m) {
            bytes += size_t{(mw + 3) / 4} * ((mh + 3) / 4) * 64;
            if (mw > 1) mw /= 2;
            if (mh > 1) mh /= 2;
        }
        data.resize(bytes);
        for (uint8_t& b : data) b = static_cast<uint8_t>(R32());
        const std::vector<uint8_t> a = Rgba8PerTexel(w, h, mips, data.data());
        const std::vector<uint8_t> b = Rgba8Tiles(w, h, mips, data.data());
        texels += static_cast<uint32_t>(a.size() / 4);
        if (a != b && bad++ < 4) std::printf("RGBA8 tiles MISMATCH: %ux%u, %u mips\n", w, h, mips);
    }
    std::printf("RGBA8 tiles: %u texels, %u textures differ\n", texels, bad);
    if (bad != 0) ++g_failures;
}

// ---------------------------------------------------------------------------------------------------------------
// Coefficient decoder (804232D4): random blocks encoded with MPEG-1's table B.14 into a bit stream, the decoder's
// tables built in the guest's layout from the same table, run through the translated function and the native one;
// then garbage streams and garbage tables (the native decoder declines what it does not take, and the translated
// function, run for it, does the same as before), checked access and compare mode.

struct VlcCode {
    const char* bits;  // without the sign
    int run, level;
};
// B.14 (MPEG-1 Table B.5c..g), all but '10' (the end), '1' (a first coefficient's 0/1) and the escape.
const VlcCode kB14[] = {
    {"11", 0, 1}, {"011", 1, 1}, {"0100", 0, 2}, {"0101", 2, 1}, {"00101", 0, 3}, {"00111", 3, 1}, {"00110", 4, 1},
    {"000110", 1, 2}, {"000111", 5, 1}, {"000101", 6, 1}, {"000100", 7, 1}, {"0000110", 0, 4}, {"0000100", 2, 2},
    {"0000111", 8, 1}, {"0000101", 9, 1}, {"00100110", 0, 5}, {"00100001", 0, 6}, {"00100101", 1, 3},
    {"00100100", 3, 2}, {"00100111", 10, 1}, {"00100011", 11, 1}, {"00100010", 12, 1}, {"00100000", 13, 1},
    {"0000001010", 0, 7}, {"0000001100", 1, 4}, {"0000001011", 2, 3}, {"0000001111", 4, 2}, {"0000001001", 5, 2},
    {"0000001110", 14, 1}, {"0000001101", 15, 1}, {"0000001000", 16, 1}, {"000000011101", 0, 8},
    {"000000011000", 0, 9}, {"000000010011", 0, 10}, {"000000010000", 0, 11}, {"000000011011", 1, 5},
    {"000000010100", 2, 4}, {"000000011100", 3, 3}, {"000000010010", 4, 3}, {"000000011110", 6, 2},
    {"000000010101", 7, 2}, {"000000010001", 8, 2}, {"000000011111", 17, 1}, {"000000011010", 18, 1},
    {"000000011001", 19, 1}, {"000000010111", 20, 1}, {"000000010110", 21, 1}, {"0000000011010", 0, 12},
    {"0000000011001", 0, 13}, {"0000000011000", 0, 14}, {"0000000010111", 0, 15}, {"0000000010110", 1, 6},
    {"0000000010101", 1, 7}, {"0000000010100", 2, 5}, {"0000000010011", 3, 4}, {"0000000010010", 5, 3},
    {"0000000010001", 9, 2}, {"0000000010000", 10, 2}, {"0000000011111", 22, 1}, {"0000000011110", 23, 1},
    {"0000000011101", 24, 1}, {"0000000011100", 25, 1}, {"0000000011011", 26, 1}, {"00000000011111", 0, 16},
    {"00000000011110", 0, 17}, {"00000000011101", 0, 18}, {"00000000011100", 0, 19}, {"00000000011011", 0, 20},
    {"00000000011010", 0, 21}, {"00000000011001", 0, 22}, {"00000000011000", 0, 23}, {"00000000010111", 0, 24},
    {"00000000010110", 0, 25}, {"00000000010101", 0, 26}, {"00000000010100", 0, 27}, {"00000000010011", 0, 28},
    {"00000000010010", 0, 29}, {"00000000010001", 0, 30}, {"00000000010000", 0, 31}, {"000000000011000", 0, 32},
    {"000000000010111", 0, 33}, {"000000000010110", 0, 34}, {"000000000010101", 0, 35},
    {"000000000010100", 0, 36}, {"000000000010011", 0, 37}, {"000000000010010", 0, 38},
    {"000000000010001", 0, 39}, {"000000000010000", 0, 40}, {"000000000011111", 1, 8}, {"000000000011110", 1, 9},
    {"000000000011101", 1, 10}, {"000000000011100", 1, 11}, {"000000000011011", 1, 12},
    {"000000000011010", 1, 13}, {"000000000011001", 1, 14}, {"0000000000010011", 1, 15},
    {"0000000000010010", 1, 16}, {"0000000000010001", 1, 17}, {"0000000000010000", 1, 18},
    {"0000000000010100", 6, 3}, {"0000000000011010", 11, 2}, {"0000000000011001", 12, 2},
    {"0000000000011000", 13, 2}, {"0000000000010111", 14, 2}, {"0000000000010110", 15, 2},
    {"0000000000010101", 16, 2}, {"0000000000011111", 27, 1}, {"0000000000011110", 28, 1},
    {"0000000000011101", 29, 1}, {"0000000000011100", 30, 1}, {"0000000000011011", 31, 1},
};

uint32_t CodeValue(const char* bits) {
    uint32_t v = 0;
    for (const char* p = bits; *p; ++p) v = (v << 1) | static_cast<uint32_t>(*p - '0');
    return v;
}

struct BitWriter {
    std::vector<uint8_t> bytes;
    uint32_t bits = 0;
    void Put(uint32_t value, uint32_t n) {
        for (uint32_t i = n; i-- > 0;) {
            if ((bits & 7) == 0) bytes.push_back(0);
            if ((value >> i) & 1u) bytes.back() |= static_cast<uint8_t>(0x80u >> (bits & 7));
            ++bits;
        }
    }
    void PutCode(const char* b) { Put(CodeValue(b), static_cast<uint32_t>(std::strlen(b))); }
};

constexpr uint32_t kCoefCtx = 0x80800000u;            // the decoder context
constexpr uint32_t kCoefState = kCoefCtx + 0x9C4u;    // its block state
constexpr uint32_t kCoefBlockArea = 0x80900000u;
constexpr uint32_t kCoefStream = 0x80A00000u;
constexpr uint32_t kCoefTables = 0x80B00000u;         // word table, then the six halfword tables
constexpr uint32_t kCoefScan = 0x80B40000u, kCoefQuant = 0x80B40100u, kCoefPrescale = 0x80B40200u;
// Each halfword table's base as the context points at it (index 0), and how many halfwords from there it spans.
constexpr uint32_t kHalfBase[6] = {0x80B10000u, 0x80B14000u, 0x80B1C000u, 0x80B2C000u, 0x80B2C100u, 0x80B2C200u};
constexpr uint32_t kHalfSpan[6] = {512, 2048, 4096, 16, 16, 16};
const uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                             41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                             30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

// The decoder's tables from kB14, as the decoder indexes them (kernel comment "Coefficient decoder"): the word table
// by the seven bits after a leading 0, the halfword ones by the code's bits after that 0 up to the one before its
// sign (11 and 13 and 14 bits), or its last four before the sign (15, 16, 17 bits). `garbage`: random entries.
void BuildCoefTables(bool garbage) {
    for (uint32_t i = 0; i < 128; ++i) BigEndian::Write32(G(kCoefTables + 4 * i, 4), garbage ? R32() : 0u);
    for (int t = 0; t < 6; ++t) {
        for (uint32_t i = 0; i < kHalfSpan[t]; ++i) W16(kHalfBase[t] + 2 * i, garbage ? static_cast<uint16_t>(R32()) : 0);
    }
    if (garbage) return;
    for (const VlcCode& c : kB14) {
        const uint32_t len = static_cast<uint32_t>(std::strlen(c.bits));  // without the sign
        const uint32_t v = CodeValue(c.bits);
        const uint32_t half = static_cast<uint32_t>(c.run) | (static_cast<uint32_t>(c.level) << 8);
        if (c.bits[0] == '0' && len <= 8) {
            // Word table: index = bits 1..7; the code fills bits 1..len-1, the rest of the seven are free.
            const uint32_t fixed = len - 1, freeBits = 7 - fixed;
            for (uint32_t f = 0; f < (1u << freeBits); ++f) {
                const uint32_t idx = ((v & ((1u << fixed) - 1u)) << freeBits) | f;
                BigEndian::Write32(G(kCoefTables + 4 * idx, 4), half | ((len + 1) << 16));
            }
        }
        if (len == 10) W16(kHalfBase[0] + 2 * (v >> 0 & 0x1FFu), static_cast<uint16_t>(half));       // bits 1..9
        if (len == 12) W16(kHalfBase[1] + 2 * (v & 0x7FFu), static_cast<uint16_t>(half));            // bits 1..11
        if (len == 13) W16(kHalfBase[2] + 2 * (v & 0xFFFu), static_cast<uint16_t>(half));            // bits 1..12
        if (len == 14) W16(kHalfBase[3] + 2 * (v & 0xFu), static_cast<uint16_t>(half));              // bits 10..13
        if (len == 15) W16(kHalfBase[4] + 2 * (v & 0xFu), static_cast<uint16_t>(half));              // bits 11..14
        if (len == 16) W16(kHalfBase[5] + 2 * (v & 0xFu), static_cast<uint16_t>(half));              // bits 12..15
    }
    // The escape '000001' in the word table: run 0x40.
    for (uint32_t f = 0; f < 4; ++f) BigEndian::Write32(G(kCoefTables + 4 * (0x04u | f), 4), 0x40u);
}

void PutEscape(BitWriter& w, int run, int level) {
    w.PutCode("000001");
    w.Put(static_cast<uint32_t>(run), 6);
    if (level >= -127 && level <= 127 && level != 0) {
        w.Put(static_cast<uint32_t>(level) & 0xFFu, 8);
    } else if (level >= 0) {
        w.Put(0, 8);
        w.Put(static_cast<uint32_t>(level), 8);
    } else {
        w.Put(0x80, 8);
        w.Put(static_cast<uint32_t>(level + 256), 8);
    }
}

// A block's codes: the first, more up to position 63, the end; then random bits. g_codeCount >= 0: that many after
// the first (the benchmark's short and long blocks).
int g_codeCount = -1;
void EncodeBlock(BitWriter& w) {
    int position = -1;
    const int count = g_codeCount >= 0 ? g_codeCount : static_cast<int>(Below(Chance(30) ? 64 : 12));
    for (int k = 0; k <= count; ++k) {
        const bool first = k == 0;
        const int room = 63 - position - 1;  // most run that still fits
        if (room < 0) break;
        const uint32_t sign = R32() & 1u;
        if (first && Chance(35)) {  // '1s'
            w.Put(1, 1);
            w.Put(sign, 1);
            position = 0;
            continue;
        }
        if (Chance(12)) {
            const int run = static_cast<int>(Below(static_cast<uint32_t>(std::min(room, 63)) + 1));
            int level;
            switch (Below(4)) {
            case 0: level = static_cast<int>(Below(255)) - 127; break;
            case 1: level = static_cast<int>(Below(256)); break;
            case 2: level = -static_cast<int>(Below(257)); break;
            default: level = Chance(50) ? -128 : 0; break;
            }
            PutEscape(w, run, level);
            position += run + 1;
            continue;
        }
        const VlcCode* c;
        do c = &kB14[Below(sizeof(kB14) / sizeof(kB14[0]))];
        while (c->run > room || (first && c->bits[0] == '1' && c->bits[1] == '1' && c->bits[2] == 0));
        w.PutCode(c->bits);
        w.Put(sign, 1);
        position += c->run + 1;
    }
    w.PutCode("10");
}

struct CoefCall {
    uint32_t block = 0;
    uint32_t streamWords = 0;
};

CoefCall MakeCoefCall(bool garbageStream, uint32_t stream = kCoefStream) {
    CoefCall call;
    call.block = kCoefBlockArea + 0x1000u + 2u * Below(4096);
    for (uint32_t i = 0; i < 128; ++i) *G(call.block + i) = static_cast<uint8_t>(R32());  // cleared by the decoder
    BitWriter w;
    if (garbageStream) {
        for (int i = 0; i < 64; ++i) w.Put(R32(), 32);
    } else {
        EncodeBlock(w);
        if (Chance(20)) EncodeBlock(w);  // another block after it
        for (int i = 0; i < 8; ++i) w.Put(R32(), 32);
    }
    const uint32_t start = Below(32);
    // The stream from word 0 bit `start`: r0 = word0 << start, r6 = word1, r7 = start, r8 = &word2.
    std::vector<uint8_t> bytes(4 * ((start + w.bits + 31) / 32 + 4), 0);
    for (uint32_t i = 0; i < w.bits; ++i) {
        const uint32_t bit = (w.bytes[i >> 3] >> (7 - (i & 7))) & 1u;
        const uint32_t at = start + i;
        if (bit) bytes[at >> 3] |= static_cast<uint8_t>(0x80u >> (at & 7));
    }
    for (uint32_t i = 0; i < start; ++i) {  // whatever was before
        if (R32() & 1u) bytes[i >> 3] |= static_cast<uint8_t>(0x80u >> (i & 7));
    }
    std::memcpy(G(stream, bytes.size()), bytes.data(), bytes.size());
    call.streamWords = static_cast<uint32_t>(bytes.size() / 4);
    const uint32_t w0 = BigEndian::Read32(G(stream, 4)), w1 = BigEndian::Read32(G(stream + 4, 4));
    BigEndian::Write32(G(kCoefCtx + 0x980, 4), K::PpcSlw(w0, start));
    BigEndian::Write32(G(kCoefCtx + 0x984, 4), w1);
    BigEndian::Write32(G(kCoefCtx + 0x988, 4), start);
    BigEndian::Write32(G(kCoefCtx + 0x98C, 4), stream + 8);
    BigEndian::Write32(G(kCoefState + 0x1C, 4), call.block);
    BigEndian::Write32(G(kCoefState + 0x24, 4), Chance(95) ? 1 + Below(31) : R32());
    for (uint32_t i = 0; i < 0x18; i += 4) BigEndian::Write32(G(kCoefState + i, 4), R32());
    for (uint32_t i = 0; i < 64; ++i) *G(kCoefQuant + i) = static_cast<uint8_t>(Chance(90) ? 1 + Below(255) : R32());
    for (uint32_t i = 0; i < 64; ++i) W16(kCoefPrescale + 2 * i, static_cast<uint16_t>(Chance(80) ? 1024 + Below(30000) : R32()));
    return call;
}

void SetUpCoefContext() {
    BigEndian::Write32(G(kCoefCtx + 0x990, 4), kCoefTables);
    for (int t = 0; t < 6; ++t) BigEndian::Write32(G(kCoefCtx + 0x994 + 4 * t, 4), kHalfBase[t]);
    BigEndian::Write32(G(kCoefCtx + 0x9AC, 4), kCoefScan);
    BigEndian::Write32(G(kCoefCtx + 0x9B4, 4), kCoefPrescale);
    BigEndian::Write32(G(kCoefState + 0x20, 4), kCoefQuant);
    std::memcpy(G(kCoefScan, 64), kZigzag, 64);
}

// Runs the translated function (A) and the native entry (B) on the same memory; the bytes around the block, the
// block state, the bit reader and r3 must match.
bool RunCoefPair(const RawDispatchRecord& native, const CoefCall& call, uint32_t trial, const char* what) {
    struct Window {
        uint32_t lo, n;
    };
    const Window windows[] = {{call.block - 256u, 128u + 512u}, {kCoefState, 0x40u}, {kCoefCtx + 0x980u, 0x40u}};
    std::vector<uint8_t> before[3], a[3];
    for (int i = 0; i < 3; ++i) before[i].assign(G(windows[i].lo, windows[i].n), G(windows[i].lo, windows[i].n) + windows[i].n);
    CpuContext ca = FreshContext();
    ca.gpr[3] = kCoefCtx;
    ca.gpr[4] = kCoefState;
    CpuContext cb = ca;
    func_804232D4(&ca);
    for (int i = 0; i < 3; ++i) {
        a[i].assign(G(windows[i].lo, windows[i].n), G(windows[i].lo, windows[i].n) + windows[i].n);
        std::memcpy(G(windows[i].lo, windows[i].n), before[i].data(), windows[i].n);
    }
    native.entry(&cb);
    bool same = ca.gpr[3] == cb.gpr[3];
    for (int i = 0; i < 3; ++i) {
        if (std::memcmp(a[i].data(), G(windows[i].lo, windows[i].n), windows[i].n) != 0) {
            Fail(what, trial, a[i].data(), G(windows[i].lo, windows[i].n), windows[i].n, windows[i].lo);
            same = false;
        }
    }
    if (!same && std::getenv("MOVIETEST_VERBOSE") != nullptr) {
        const uint8_t* n = G(kCoefCtx + 0x980u, 16);
        std::printf("  state before %08X %08X %08X %08X\n", BigEndian::Read32(before[2].data()), BigEndian::Read32(before[2].data() + 4),
                    BigEndian::Read32(before[2].data() + 8), BigEndian::Read32(before[2].data() + 12));
        std::printf("  translated   %08X %08X %08X %08X r3 %08X\n", BigEndian::Read32(a[2].data()), BigEndian::Read32(a[2].data() + 4),
                    BigEndian::Read32(a[2].data() + 8), BigEndian::Read32(a[2].data() + 12), ca.gpr[3]);
        std::printf("  native       %08X %08X %08X %08X r3 %08X\n", BigEndian::Read32(n), BigEndian::Read32(n + 4),
                    BigEndian::Read32(n + 8), BigEndian::Read32(n + 12), cb.gpr[3]);
    }
    if (ca.gpr[3] != cb.gpr[3] && g_failures++ < 8) {
        std::printf("MISMATCH %s, trial %u: r3 translated %08X native %08X\n", what, trial, ca.gpr[3], cb.gpr[3]);
    }
    return same;
}

void TestCoef(uint32_t trials) {
    const RawDispatchRecord& native = Redirect(0x804232D4u);
    SetUpCoefContext();
    BuildCoefTables(false);
    const Stats start = g_stats;
    for (uint32_t t = 0; t < trials; ++t) RunCoefPair(native, MakeCoefCall(false), t, "coefficients (B.14 stream)");
    const uint64_t validNative = g_stats.coef - start.coef, validDeclined = g_stats.coefDeclined - start.coefDeclined;
    for (uint32_t t = 0; t < trials / 4; ++t) RunCoefPair(native, MakeCoefCall(true), t, "coefficients (garbage stream)");
    const uint64_t garbageNative = g_stats.coef - start.coef - validNative;
    BuildCoefTables(true);
    for (uint32_t t = 0; t < trials / 8; ++t) RunCoefPair(native, MakeCoefCall(Chance(50)), t, "coefficients (garbage tables)");
    BuildCoefTables(false);
    std::printf("coefficients: %u B.14 blocks (%llu native, %llu declined), %u garbage streams (%llu native), %u with "
                "garbage tables; %llu native in all\n",
                trials, static_cast<unsigned long long>(validNative), static_cast<unsigned long long>(validDeclined),
                trials / 4, static_cast<unsigned long long>(garbageNative), trials / 8,
                static_cast<unsigned long long>(g_stats.coef - start.coef));
    if (validDeclined != 0) {
        std::printf("coefficients: the native decoder declined B.14 blocks\n");
        ++g_failures;
    }
    GuestFlat::g_testCheckedAccess = true;
    const uint64_t declinedBefore = g_stats.coefDeclined;
    for (uint32_t t = 0; t < 1000; ++t) RunCoefPair(native, MakeCoefCall(false), t, "coefficients (checked access)");
    GuestFlat::g_testCheckedAccess = false;
    if (g_stats.coefDeclined - declinedBefore != 1000) ++g_failures;
    g_compare = true;
    const uint64_t mismatchesBefore = g_stats.coefMismatch;
    for (uint32_t t = 0; t < 5000; ++t) RunCoefPair(native, MakeCoefCall(Chance(20)), t, "coefficients (compare mode)");
    g_compare = false;
    if (g_stats.coefMismatch != mismatchesBefore) {
        std::printf("coefficients: compare mode counted %llu mismatches\n",
                    static_cast<unsigned long long>(g_stats.coefMismatch - mismatchesBefore));
        ++g_failures;
    }
}

void BenchCoef(int codes, const char* label) {
    g_codeCount = codes;
    const RawDispatchRecord& native = Redirect(0x804232D4u);
    SetUpCoefContext();
    BuildCoefTables(false);
    struct Saved {
        uint8_t state[16], blockState[0x28];
    };
    std::vector<Saved> calls(512);
    for (size_t i = 0; i < calls.size(); ++i) {
        MakeCoefCall(false, kCoefStream + 0x800u * static_cast<uint32_t>(i));
        std::memcpy(calls[i].state, G(kCoefCtx + 0x980, 16), 16);
        std::memcpy(calls[i].blockState, G(kCoefState, 0x28), 0x28);
    }
    const auto run = [&](bool useNative) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int rep = 0; rep < 40; ++rep) {
            for (const Saved& s : calls) {
                std::memcpy(G(kCoefCtx + 0x980, 16), s.state, 16);
                std::memcpy(G(kCoefState, 0x28), s.blockState, 0x28);
                CpuContext c{};
                c.gpr[1] = 0x80F00000u;
                c.gpr[3] = kCoefCtx;
                c.gpr[4] = kCoefState;
                if (useNative) native.entry(&c);
                else func_804232D4(&c);
            }
        }
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
               (40.0 * calls.size());
    };
    const uint64_t declinedBefore = g_stats.coefDeclined;
    double translated = 1e30, nat = 1e30;
    for (int round = 0; round < 7; ++round) {  // interleaved, the fastest of each: this host's timing is noisy
        translated = std::min(translated, run(false));
        nat = std::min(nat, run(true));
    }
    if (g_stats.coefDeclined != declinedBefore) std::printf("coefficient timing: some blocks declined\n");
    std::printf("coefficient timing (512 %s B.14 blocks, incl. a 56-byte state copy, best of 7): translated "
                "%.0f ns, native %.0f ns a call\n", label, translated, nat);
    g_codeCount = -1;
}

// ---------------------------------------------------------------------------------------------------------------
// Intra blocks (8041C674): a DC (MPEG-1's luminance DC size codes, a differential, the predictor) and AC codes from
// position 0, into a block the decoder does not clear; garbage streams and garbage DC tables too.

constexpr uint32_t kDcSizeTable = 0x80B40400u, kDcMaskTable = 0x80B40500u, kDcPredictor = 0x80B40600u;

void BuildDcTables(bool garbage) {
    static const char* const kSizeCodes[9] = {"100", "00", "01", "101", "110", "1110", "11110", "111110", "1111110"};
    for (uint32_t i = 0; i < 128; ++i) {
        uint8_t e = garbage ? static_cast<uint8_t>(R32()) : 0;
        if (!garbage) {
            for (uint32_t size = 0; size < 9; ++size) {
                const uint32_t len = static_cast<uint32_t>(std::strlen(kSizeCodes[size]));
                if ((i >> (7 - len)) == CodeValue(kSizeCodes[size])) e = static_cast<uint8_t>(size << 4 | len);
            }
        }
        *G(kDcSizeTable + i) = e;
    }
    for (uint32_t len = 0; len < 16; ++len) {
        W16(kDcMaskTable + 2 * len, garbage ? static_cast<uint16_t>(R32()) : static_cast<uint16_t>((1u << (16 - len)) - 1u));
    }
}

void EncodeIntraBlock(BitWriter& w) {
    static const char* const kSizeCodes[9] = {"100", "00", "01", "101", "110", "1110", "11110", "111110", "1111110"};
    const uint32_t size = Below(9);
    w.PutCode(kSizeCodes[size]);
    if (size != 0) {
        const uint32_t magnitude = (1u << (size - 1)) + Below(1u << (size - 1));
        w.Put(Chance(50) ? magnitude : ((1u << size) - 1u) - magnitude, size);  // positive, or negative
    }
    int position = 0;
    const int count = static_cast<int>(Below(Chance(30) ? 64 : 10));
    for (int k = 0; k < count; ++k) {
        const int room = 63 - position - 1;
        if (room < 0) break;
        const uint32_t sign = R32() & 1u;
        if (Chance(12)) {
            const int run = static_cast<int>(Below(static_cast<uint32_t>(std::min(room, 63)) + 1));
            const int level = Chance(70) ? static_cast<int>(Below(255)) - 127 : (Chance(50) ? static_cast<int>(Below(256)) : -static_cast<int>(Below(257)));
            PutEscape(w, run, level);
            position += run + 1;
            continue;
        }
        const VlcCode* c;
        do c = &kB14[Below(sizeof(kB14) / sizeof(kB14[0]))];
        while (c->run > room);
        w.PutCode(c->bits);
        w.Put(sign, 1);
        position += c->run + 1;
    }
    w.PutCode("10");
}

CoefCall MakeIntraCall(bool garbageStream) {
    CoefCall call;
    call.block = kCoefBlockArea + 0x1000u + 2u * Below(4096);
    for (uint32_t i = 0; i < 128; ++i) *G(call.block + i) = static_cast<uint8_t>(Chance(70) ? 0 : R32());  // not cleared
    BitWriter w;
    if (garbageStream) {
        for (int i = 0; i < 64; ++i) w.Put(R32(), 32);
    } else {
        EncodeIntraBlock(w);
        for (int i = 0; i < 8; ++i) w.Put(R32(), 32);
    }
    const uint32_t start = Below(32);
    std::vector<uint8_t> bytes(4 * ((start + w.bits + 31) / 32 + 4), 0);
    for (uint32_t i = 0; i < w.bits; ++i) {
        if ((w.bytes[i >> 3] >> (7 - (i & 7))) & 1u) bytes[(start + i) >> 3] |= static_cast<uint8_t>(0x80u >> ((start + i) & 7));
    }
    for (uint32_t i = 0; i < start; ++i) {
        if (R32() & 1u) bytes[i >> 3] |= static_cast<uint8_t>(0x80u >> (i & 7));
    }
    std::memcpy(G(kCoefStream, bytes.size()), bytes.data(), bytes.size());
    const uint32_t w0 = BigEndian::Read32(G(kCoefStream, 4)), w1 = BigEndian::Read32(G(kCoefStream + 4, 4));
    BigEndian::Write32(G(kCoefCtx + 0x980, 4), K::PpcSlw(w0, start));
    BigEndian::Write32(G(kCoefCtx + 0x984, 4), w1);
    BigEndian::Write32(G(kCoefCtx + 0x988, 4), start);
    BigEndian::Write32(G(kCoefCtx + 0x98C, 4), kCoefStream + 8);
    BigEndian::Write32(G(kCoefState + 0x1C, 4), call.block);
    BigEndian::Write32(G(kCoefState + 0x24, 4), Chance(95) ? 1 + Below(31) : R32());
    for (uint32_t i = 0; i < 0x18; i += 4) BigEndian::Write32(G(kCoefState + i, 4), R32());
    BigEndian::Write32(G(kDcPredictor, 4), Chance(80) ? Below(2048) : R32());
    for (uint32_t i = 0; i < 64; ++i) *G(kCoefQuant + i) = static_cast<uint8_t>(Chance(90) ? 1 + Below(255) : R32());
    for (uint32_t i = 0; i < 64; ++i) W16(kCoefPrescale + 2 * i, static_cast<uint16_t>(Chance(80) ? 1024 + Below(30000) : R32()));
    return call;
}

bool RunIntraPair(const RawDispatchRecord& native, const CoefCall& call, uint32_t trial, const char* what) {
    struct Window {
        uint32_t lo, n;
    };
    const Window windows[] = {{call.block - 256u, 128u + 512u}, {kCoefState, 0x40u}, {kCoefCtx + 0x980u, 0x40u},
                              {kDcPredictor - 16u, 32u}};
    std::vector<uint8_t> before[4], a[4];
    for (int i = 0; i < 4; ++i) before[i].assign(G(windows[i].lo, windows[i].n), G(windows[i].lo, windows[i].n) + windows[i].n);
    CpuContext ca = FreshContext();
    ca.gpr[3] = kCoefCtx;
    ca.gpr[4] = kCoefState;
    CpuContext cb = ca;
    func_8041C674(&ca);
    for (int i = 0; i < 4; ++i) {
        a[i].assign(G(windows[i].lo, windows[i].n), G(windows[i].lo, windows[i].n) + windows[i].n);
        std::memcpy(G(windows[i].lo, windows[i].n), before[i].data(), windows[i].n);
    }
    native.entry(&cb);
    bool same = ca.gpr[3] == cb.gpr[3];
    for (int i = 0; i < 4; ++i) {
        if (std::memcmp(a[i].data(), G(windows[i].lo, windows[i].n), windows[i].n) != 0) {
            Fail(what, trial, a[i].data(), G(windows[i].lo, windows[i].n), windows[i].n, windows[i].lo);
            same = false;
        }
    }
    if (ca.gpr[3] != cb.gpr[3] && g_failures++ < 8) {
        std::printf("MISMATCH %s, trial %u: r3 translated %08X native %08X\n", what, trial, ca.gpr[3], cb.gpr[3]);
    }
    return same;
}

void TestCoefIntra(uint32_t trials) {
    const RawDispatchRecord& native = Redirect(0x8041C674u);
    SetUpCoefContext();
    BuildCoefTables(false);
    BuildDcTables(false);
    BigEndian::Write32(G(kCoefCtx + 0x9B0, 4), kDcMaskTable);
    BigEndian::Write32(G(kCoefState + 0x28, 4), kDcPredictor);
    BigEndian::Write32(G(kCoefState + 0x2C, 4), kDcSizeTable);
    const Stats start = g_stats;
    for (uint32_t t = 0; t < trials; ++t) RunIntraPair(native, MakeIntraCall(false), t, "intra (B.14 stream)");
    const uint64_t validNative = g_stats.coefIntra - start.coefIntra;
    const uint64_t validDeclined = g_stats.coefIntraDeclined - start.coefIntraDeclined;
    for (uint32_t t = 0; t < trials / 4; ++t) RunIntraPair(native, MakeIntraCall(true), t, "intra (garbage stream)");
    BuildDcTables(true);
    BuildCoefTables(true);
    for (uint32_t t = 0; t < trials / 8; ++t) RunIntraPair(native, MakeIntraCall(Chance(50)), t, "intra (garbage tables)");
    BuildDcTables(false);
    BuildCoefTables(false);
    std::printf("intra: %u B.14 blocks (%llu native, %llu declined), %u garbage streams, %u with garbage tables; %llu "
                "native in all\n",
                trials, static_cast<unsigned long long>(validNative), static_cast<unsigned long long>(validDeclined),
                trials / 4, trials / 8, static_cast<unsigned long long>(g_stats.coefIntra - start.coefIntra));
    if (validDeclined != 0) {
        std::printf("intra: the native decoder declined B.14 blocks\n");
        ++g_failures;
    }
    g_compare = true;
    const uint64_t mismatchesBefore = g_stats.coefMismatch;
    for (uint32_t t = 0; t < 5000; ++t) RunIntraPair(native, MakeIntraCall(Chance(20)), t, "intra (compare mode)");
    g_compare = false;
    if (g_stats.coefMismatch != mismatchesBefore) {
        std::printf("intra: compare mode counted %llu mismatches\n",
                    static_cast<unsigned long long>(g_stats.coefMismatch - mismatchesBefore));
        ++g_failures;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: movietest DOL [trials] [seed] [bench]\n");
        return 2;
    }
    const uint32_t trials = argc > 2 ? static_cast<uint32_t>(std::strtoul(argv[2], nullptr, 0)) : 200000u;
    const uint64_t seed = argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 1u;
    const bool bench = argc > 4 ? std::atoi(argv[4]) != 0 : true;
    g_rng.seed(seed);
    LoadDol(argv[1]);
    BasaraMovieNative::Install();
    g_stats.windowStartNs = INT64_MAX / 2;  // no 30 s log window (it resets the counters the checks compare)
    TestIdct(trials);
    if (bench) BenchIdct();
    TestYuv(trials);
    TestRgba8Tiles(trials);
    TestCoef(trials);
    TestCoefIntra(trials);
    if (bench) {
        BenchCoef(-1, "random");
        BenchCoef(0, "one-coefficient");
        BenchCoef(5, "six-coefficient");
        BenchCoef(30, "31-coefficient");
    }
    if (g_failures != 0) {
        std::printf("native: %d mismatches\n", g_failures);
        return 1;
    }
    std::printf("native: all match\n");
    return 0;
}
