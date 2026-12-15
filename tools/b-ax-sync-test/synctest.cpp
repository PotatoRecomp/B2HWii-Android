// Host check of the native __AXSyncPBs (runtime/src/hle/audio/ax_sync_native.cpp) against the game's own
// code: ppc_interp.h runs func_80374F1C's bytes from main.dol, following every call it makes (the stack
// head, command-list cycles, __AXDepopVoice, __AXSyncPB, the callback push, memcpy, the register
// save/restore helpers) except the two DC range calls, which are logged; the native runs on a twin of
// the same guest RAM. Random scenes in the layout AXInit builds: all 96 VPBs and PBs and the ITD buffers
// filled with random bytes, then the fields the walk reads drawn to reach every branch (sync flags of
// every shape, running and stopped voices, depop flags, the three SRC types, remote voices and their
// filters, loop flags), the voices spread over random stacks in random order (sometimes not all of
// them), PB indices and ITD buffers sometimes permuted, a DSP budget some frames exceed. After every
// frame the AX arrays and the SDA must match byte for byte, and so must the DC range calls; all of RAM
// outside the stack is compared every 256 frames. Then the compare mode (the translated result kept,
// no difference counted) and layouts the native must leave to the translated walk.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   g++ -std=c++20 -O2 -Istub -I../b-native-test/stub synctest.cpp -o synctest
//   ./synctest ../../assets/basara-heroes/sys/main.dol [frames=4000] [seed=1]
// run.sh also builds a few mutants of the native, each of which must fail.
#include "../b-native-test/ppc_interp.h"

#include <utility>
#include <vector>

// The DC range calls of either side, in order.
struct DcCall {
    uint32_t target, addr, len;
    bool operator==(const DcCall&) const = default;
};
static std::vector<DcCall> g_dcCalls;
extern "C" void DCInvalidateRange_801a1600(uint32_t addr, uint32_t length) {
    g_dcCalls.push_back({0x8035BE50u, addr, length});
}
extern "C" void DCFlushRange_801a162c(uint32_t addr, uint32_t length) {
    g_dcCalls.push_back({0x8035BE7Cu, addr, length});
}

struct CpuContext;
extern "C" void func_80374F1C(CpuContext* ctx);

#include "../../runtime/src/hle/audio/ax_sync_native.cpp"

#include <random>

constexpr uint32_t kStackTop = 0x80F00000u, kStackFloor = 0x80E00000u;

// The translated walk, here the game's bytes in the interpreter on the RAM in use.
extern "C" void func_80374F1C(CpuContext* ctx) {
    ppc::State s;
    s.r[1] = ctx->gpr[1];
    s.r[2] = 0x8066B100u;
    s.r[13] = 0x80667C80u;
    s.r[3] = ctx->gpr[3];
    ppc::Run(0x80374F1Cu, s, [&](uint32_t target) -> int {
        if (target == 0x8035BE50u || target == 0x8035BE7Cu) {
            g_dcCalls.push_back({target, s.r[3], s.r[4]});
            return 1;
        }
        return 2;
    });
}

namespace {

constexpr uint32_t kPb = 0x805AAF20u, kItd = 0x805B2720u, kVpb = 0x805B3F20u, kVoices = 96;
std::vector<uint8_t> g_a, g_b;  // the interpreter's RAM and the native's

void Put8(uint32_t a, uint32_t v) { g_a[a - ppc::kBase] = g_b[a - ppc::kBase] = uint8_t(v); }
void Put16(uint32_t a, uint32_t v) { Put8(a, v >> 8); Put8(a + 1, v); }
void Put32(uint32_t a, uint32_t v) { Put16(a, v >> 16); Put16(a + 2, v); }

struct Rng {
    std::mt19937_64 g;
    uint32_t U32() { return uint32_t(g()); }
    uint32_t Below(uint32_t n) { return uint32_t(g() % n); }
    bool Chance(uint32_t percent) { return Below(100) < percent; }
};

// A halfword that is 0, 1, 2 or anything, by percentages.
uint32_t Pick(Rng& r, uint32_t zero, uint32_t one, uint32_t two) {
    const uint32_t x = r.Below(100);
    if (x < zero) return 0;
    if (x < zero + one) return 1;
    if (x < zero + one + two) return 2;
    return r.U32() & 0xFFFF;
}

uint32_t Flags(Rng& r) {
    const uint32_t x = r.Below(100);
    if (x < 20) return 0;
    if (x < 30) return 0x80000000u | r.U32();
    if (x < 60) return r.U32() & 0x7FFFFFFFu;
    uint32_t f = 0;  // a few bits, so the else branches run too
    for (int n = 1 + int(r.Below(5)); n-- > 0;) f |= 1u << r.Below(31);
    return f;
}

struct Scene {
    uint32_t less = 0;
    uint32_t voices = 0;  // on the stacks
};

Scene Build(Rng& r) {
    Scene sc;
    for (uint32_t a = kPb; a < kVpb + kVoices * 0x168u; ++a) Put8(a, r.U32());
    for (uint32_t a = 0x80662C08u; a < 0x80662D24u; a += 4) Put32(a, r.U32());
    Put32(0x80662D08u, kPb);
    Put32(0x80662D0Cu, kItd);
    Put32(0x80662D10u, kVpb);
    Put32(0x80662D14u, kVoices);
    const uint32_t cmdCycles = r.Below(0x8000);
    Put32(0x80662C64u, cmdCycles);
    sc.less = r.Chance(30) ? 0 : r.Below(0x4000);
    // A budget that a few frames run out of partway through.
    const uint32_t base = cmdCycles + kVoices * 0x258u + sc.less + 0x20u;
    Put32(0x80662D20u, r.Chance(10)   ? r.U32()
                       : r.Chance(30) ? base + kVoices * 20000u
                                      : base + r.Below(kVoices * 2500));
    Put32(0x80662C08u, r.Chance(50) ? 0 : kVpb + r.Below(kVoices) * 0x168u);

    std::vector<uint32_t> pbIndex(kVoices), itdSlot(kVoices), order(kVoices);
    for (uint32_t i = 0; i < kVoices; ++i) pbIndex[i] = itdSlot[i] = order[i] = i;
    if (r.Chance(25)) std::shuffle(pbIndex.begin(), pbIndex.end(), r.g);
    if (r.Chance(25)) std::shuffle(itdSlot.begin(), itdSlot.end(), r.g);
    for (uint32_t i = 0; i < kVoices; ++i) {
        const uint32_t v = kVpb + i * 0x168u;
        Put32(v + 0x18, pbIndex[i]);
        Put32(v + 0x24, kItd + itdSlot[i] * 0x40u);
        Put32(v + 0x1C, Flags(r));
        Put32(v + 0x20, r.Chance(50) ? 0 : r.U32());
        Put16(v + 0x38, Pick(r, 40, 45, 5));
        Put16(v + 0x6C, Pick(r, 40, 45, 5));
        Put16(v + 0xE2, Pick(r, 60, 20, 0));
        Put16(v + 0xEA, Pick(r, 60, 20, 0));
        Put16(v + 0x30, Pick(r, 40, 30, 20));
        if (r.Chance(60)) {  // a usual resampling ratio
            const uint32_t ratio = 0x8000u + r.Below(0x20000);
            Put16(v + 0xCE, ratio >> 16);
            Put16(v + 0xD0, ratio);
        }
        Put16(v + 0xFE, Pick(r, 30, 50, 5));
        Put16(v + 0x13C, Pick(r, 30, 25, 25));
        Put16(kPb + pbIndex[i] * 0x140u + 0x10, Pick(r, 40, 45, 5));
    }
    // The stacks: usually every voice, at random priorities (the free one often), in random order.
    std::shuffle(order.begin(), order.end(), r.g);
    sc.voices = r.Chance(80) ? kVoices : r.Below(kVoices + 1);
    std::vector<uint32_t> heads(32, 0);
    for (uint32_t k = 0; k < sc.voices; ++k) {
        const uint32_t priority = r.Chance(30) ? 0 : r.Chance(50) ? 1 + r.Below(31) : 31 - r.Below(4);
        const uint32_t v = kVpb + order[k] * 0x168u;
        Put32(v, heads[priority]);
        heads[priority] = v;
    }
    for (uint32_t p = 0; p < 32; ++p) Put32(0x805A6D10u + p * 4, heads[p]);
    if (r.Chance(15)) {
        // A budget the last running voice meets exactly (the guest stops a voice whose total reaches it):
        // a dry run of the game's walk with no budget gives the total, then the state is put back.
        const uint32_t from = kPb - ppc::kBase, to = kVpb + kVoices * 0x168u - ppc::kBase;
        const uint32_t sdaFrom = 0x80662C00u - ppc::kBase, sdaTo = 0x80662E00u - ppc::kBase;
        const std::vector<uint8_t> arrays(g_a.begin() + from, g_a.begin() + to);
        const std::vector<uint8_t> sda(g_a.begin() + sdaFrom, g_a.begin() + sdaTo);
        Put32(0x80662D20u, 0xFFFFFFFFu);
        CpuContext ctx{};
        ctx.gpr[1] = 0x80F00000u;
        ctx.gpr[3] = sc.less;
        ppc::g_ram = g_a.data();
        func_80374F1C(&ctx);
        const uint32_t total = ppc::R32(0x80662D1Cu);
        std::copy(arrays.begin(), arrays.end(), g_a.begin() + from);
        std::copy(sda.begin(), sda.end(), g_a.begin() + sdaFrom);
        Put32(0x80662D20u, total);
    }
    return sc;
}

// The bytes either side may have written, apart from the interpreter's stack (its frame below r1 and the
// LR save word just above).
bool SameAx() {
    auto same = [](uint32_t from, uint32_t to) {
        return std::memcmp(&g_a[from - ppc::kBase], &g_b[from - ppc::kBase], to - from) == 0;
    };
    return same(kPb, kVpb + kVoices * 0x168u) && same(0x80662C00u, 0x80662E00u) && same(0x805A6D00u, 0x805A6E00u);
}
bool SameRam() {
    const uint32_t above = kStackTop + 0x100u;
    return std::memcmp(g_a.data(), g_b.data(), kStackFloor - ppc::kBase) == 0 &&
           std::memcmp(&g_a[above - ppc::kBase], &g_b[above - ppc::kBase], ppc::kBase + ppc::kSize - above) == 0;
}
uint32_t FirstDiff() {
    for (uint32_t a = ppc::kBase; a < ppc::kBase + ppc::kSize; ++a) {
        if ((a < kStackFloor || a >= kStackTop + 0x100u) && g_a[a - ppc::kBase] != g_b[a - ppc::kBase]) return a;
    }
    return 0;
}

// One frame both ways; true when they agree.
bool Frame(const Scene& sc, std::vector<DcCall>& dcA, std::vector<DcCall>& dcB) {
    CpuContext ctx{};
    ctx.gpr[1] = kStackTop;
    ctx.gpr[3] = sc.less;
    g_dcCalls.clear();
    ppc::g_ram = g_a.data();
    func_80374F1C(&ctx);
    dcA = g_dcCalls;
    g_dcCalls.clear();
    ppc::g_ram = g_b.data();
    AXSyncPBs_HLE_80374f1c(&ctx);
    dcB = g_dcCalls;
    return dcA == dcB && SameAx();
}

} // namespace

int main(int argc, char** argv) {
    ppc::LoadDol(argc > 1 ? argv[1] : "main.dol", g_a);
    g_b = g_a;
    const int frames = argc > 2 ? std::atoi(argv[2]) : 4000;
    Rng r{std::mt19937_64(argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 1)};
    int failed = 0;

    // Native against the game's code.
    AxSyncNative::g_mode = AxSyncNative::kNative;
    long diffs = 0, visits = 0, running = 0, overBudget = 0;
    for (int t = 0; t < frames; ++t) {
        const Scene sc = Build(r);
        visits += sc.voices;
        ppc::g_ram = g_a.data();
        for (uint32_t i = 0; i < kVoices; ++i) running += ppc::R16(kVpb + i * 0x168u + 0x38) == 1;
        const uint32_t queuedBefore = ppc::R32(0x80662C08u);
        std::vector<DcCall> dcA, dcB;
        const bool same = Frame(sc, dcA, dcB);
        ppc::g_ram = g_a.data();
        overBudget += ppc::R32(0x80662C08u) != queuedBefore;
        if (!same || ((t & 255) == 255 && !SameRam())) {
            if (++diffs <= 5) {
                std::printf("frame %d: %s, DC calls %s, first differing byte %08X\n", t, same ? "AX same" : "AX DIFFERENT",
                            dcA == dcB ? "same" : "DIFFERENT", FirstDiff());
            }
            g_b = g_a;
        }
    }
    std::printf("native: %d frames, %ld voice visits (%ld running), %ld frames over the DSP budget: %ld differed\n",
                frames, visits, running, overBudget, diffs);
    failed |= diffs != 0;

    // The compare mode: the translated result stays, and nothing is counted as differing (both walks
    // make their DC range calls there).
    AxSyncNative::g_mode = AxSyncNative::kCompare;
    long compareDiffs = 0;
    for (int t = 0; t < 200; ++t) {
        const Scene sc = Build(r);
        std::vector<DcCall> dcA, dcB;
        Frame(sc, dcA, dcB);
        std::vector<DcCall> twice = dcA;
        twice.insert(twice.end(), dcA.begin(), dcA.end());
        if (!SameAx() || dcB != twice) ++compareDiffs;
        g_b = g_a;
    }
    std::printf("compare: 200 frames, %ld differed from the interpreter, %llu counted as differing\n", compareDiffs,
                static_cast<unsigned long long>(AxSyncNative::g_stats.totalDiffered));
    failed |= compareDiffs != 0 || AxSyncNative::g_stats.totalDiffered != 0;

    // Layouts left to the translated walk: Prepare refuses them, the result is the interpreter's.
    AxSyncNative::g_mode = AxSyncNative::kNative;
    const char* names[] = {"VPB outside the array", "VPB off its stride", "PB index past maxVoices",
                           "ITD buffer outside its array", "maxVoices 0", "a stack that loops", "PB array over the SDA"};
    long refused = 0, fallbackDiffs = 0;
    for (int kind = 0; kind < 7; ++kind) {
        for (int t = 0; t < 20; ++t) {
            Build(r);
            // The victim alone on one stack (its link the end, so each corruption is reached), a few
            // other voices on the others.
            for (uint32_t p = 0; p < 32; ++p) Put32(0x805A6D10u + p * 4, 0);
            const uint32_t pick = r.Below(kVoices);
            const uint32_t victim = kVpb + pick * 0x168u;
            const uint32_t priority = 1 + r.Below(31);
            Put32(victim, 0);
            for (uint32_t k = 0; k < 6; ++k) {
                const uint32_t other = (pick + 1 + k * 7) % kVoices, p = r.Below(32);
                if (p == priority) continue;
                ppc::g_ram = g_a.data();
                Put32(kVpb + other * 0x168u, ppc::R32(0x805A6D10u + p * 4));
                Put32(0x805A6D10u + p * 4, kVpb + other * 0x168u);
            }
            bool loops = false;
            switch (kind) {
            case 0: {  // a VPB of its own just past the array, linked on
                const uint32_t outside = kVpb + kVoices * 0x168u;
                for (uint32_t a = outside; a < outside + 0x168u; ++a) Put8(a, 0);
                Put32(outside + 0x24, kItd);
                Put32(victim, outside);
                break;
            }
            case 1: {
                const uint32_t off = victim + 4;
                for (uint32_t a = off; a < off + 0x28u; ++a) Put8(a, 0);
                Put32(off + 0x24, kItd);
                Put32(victim, off);
                break;
            }
            case 2: Put32(victim + 0x18, kVoices + r.Below(8)); break;
            case 3: Put32(victim + 0x24, kItd + kVoices * 0x40u - 0x20u); break;
            case 4: Put32(0x80662D14u, 0); break;
            case 5: Put32(victim, victim); loops = true; break;
            case 6: Put32(0x80662D08u, 0x80662C00u - 0x200u); break;
            }
            Put32(0x805A6D10u + priority * 4, victim);
            AxSyncNative::Frame f;
            ppc::g_ram = g_b.data();
            if (!AxSyncNative::Prepare(f)) ++refused;
            if (loops || kind == 6) {  // the guest would loop for good / write over the SDA: not run
                g_b = g_a;
                continue;
            }
            Scene sc;
            std::vector<DcCall> dcA, dcB;
            if (!Frame(sc, dcA, dcB) || !SameRam()) ++fallbackDiffs;
            g_b = g_a;
        }
    }
    std::printf("layouts refused: %ld of 140 (", refused);
    for (int k = 0; k < 7; ++k) std::printf("%s%s", names[k], k < 6 ? ", " : ")");
    std::printf(", %ld differed from the interpreter\n", fallbackDiffs);
    failed |= refused != 140 || fallbackDiffs != 0;
    return failed;
}
