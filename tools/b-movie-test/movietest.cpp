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
    const double translated = run(false), nat = run(true);
    std::printf("IDCT timing (AAN blocks, incl. a 128-byte copy): translated %.0f ns, native %.0f ns a call\n",
                translated, nat);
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
    TestIdct(trials);
    if (bench) BenchIdct();
    if (g_failures != 0) {
        std::printf("native: %d mismatches\n", g_failures);
        return 1;
    }
    std::printf("native: all match\n");
    return 0;
}
