// Host check of the native memcpy (runtime/src/hle/c_string.cpp) against the game's own code:
// ppc_interp.h runs MSL's memcpy (0x80004338) from main.dol on one copy of guest RAM, the native runs
// on another, and all of RAM must match, and r0, r3-r6, the CR and XER[CA]/[SO] the guest leaves.
// Random lengths (0 to 64, up to 4 KiB, now and then 200 KiB) and positions, overlapping both ways
// by a few bytes, with the flat window on (one host memmove) and off (the guest's loop). Then stores
// into the MMIO window: the same bytes must reach the device log in the guest's order.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   clang++ -std=c++20 -O2 -Istub memcpytest.cpp -o memcpytest
//   ./memcpytest ../../assets/basara-heroes/sys/main.dol [trials=20000] [seed=1]
#include "ppc_interp.h"

#include "../../runtime/src/hle/c_string.cpp"

#include <random>

int main(int argc, char** argv) {
    std::vector<uint8_t> ram, ramA;
    ppc::LoadDol(argc > 1 ? argv[1] : "main.dol", ram);
    const int trials = argc > 2 ? std::atoi(argv[2]) : 20000;
    std::mt19937_64 rng(argc > 3 ? std::strtoull(argv[3], nullptr, 0) : 1);
    constexpr uint32_t kArea = 0x80C00000u, kAreaSize = 0x00400000u;
    for (uint32_t a = kArea; a < kArea + kAreaSize; ++a) ram[a - ppc::kBase] = uint8_t(rng());
    int failed = 0;
    for (int checked = 0; checked < 2; ++checked) {
        NativeTestMemory::g_checkedAccess = checked != 0;
        long diffs = 0, bytes = 0, overlaps = 0;
        for (int t = 0; t < trials; ++t) {
            const uint32_t kind = uint32_t(rng() % 16);
            uint32_t n = kind < 10 ? uint32_t(rng() % 65) : kind < 15 ? uint32_t(rng() % 4097) : uint32_t(rng() % 200000);
            const uint32_t src = kArea + uint32_t(rng() % (kAreaSize / 2));
            uint32_t dst;
            if (rng() % 3 == 0) {  // overlapping, either way
                dst = src + uint32_t(int32_t(rng() % 33) - 16);
                ++overlaps;
            } else {
                dst = kArea + uint32_t(rng() % (kAreaSize / 2));
            }
            bytes += n;
            for (int i = 0; i < 64; ++i) {  // fresh bytes where this copy reads
                const uint32_t a = src + uint32_t(rng() % (n + 1));
                if (a < kArea + kAreaSize) ram[a - ppc::kBase] = uint8_t(rng());
            }
            const uint32_t r0 = uint32_t(rng()), cr = uint32_t(rng()), xer = uint32_t(rng()) & 0xE000007Fu;
            ramA = ram;

            ppc::State s;
            s.r[0] = r0;
            s.r[1] = 0x80F00000u;
            s.r[3] = dst;
            s.r[4] = src;
            s.r[5] = n;
            s.r[6] = uint32_t(rng());
            s.cr = cr;
            s.ca = (xer >> 29) & 1;
            s.so = (xer >> 31) & 1;
            ppc::g_ram = ram.data();
            ppc::Run(0x80004338u, s, [](uint32_t) { return false; });

            CpuContext ctx{};
            ctx.gpr[0] = r0;
            ctx.gpr[1] = 0x80F00000u;
            ctx.gpr[3] = dst;
            ctx.gpr[4] = src;
            ctx.gpr[5] = n;
            ctx.gpr[6] = uint32_t(rng());
            ctx.cr = cr;
            ctx.xer = xer;
            ppc::g_ram = ramA.data();
            Memcpy_HLE_80004338(&ctx);

            const uint32_t guestXer = (xer & ~0x20000000u) | (s.ca ? 0x20000000u : 0u);
            const bool same = ram == ramA && ctx.gpr[0] == s.r[0] && ctx.gpr[3] == s.r[3] && ctx.gpr[4] == s.r[4] &&
                              ctx.gpr[5] == s.r[5] && ctx.gpr[6] == s.r[6] && ctx.cr == s.cr && ctx.xer == guestXer;
            if (!same && ++diffs <= 5) {
                std::printf("checked %d trial %d: dst %08X src %08X n %u: r0 %08X/%08X r4 %08X/%08X r5 %08X/%08X "
                            "r6 %08X/%08X cr %08X/%08X xer %08X/%08X ram %s\n", checked, t, dst, src, n, s.r[0],
                            ctx.gpr[0], s.r[4], ctx.gpr[4], s.r[5], ctx.gpr[5], s.r[6], ctx.gpr[6], s.cr, ctx.cr,
                            guestXer, ctx.xer, ram == ramA ? "same" : "DIFFERENT");
            }
            ram = ramA;  // the next trial starts from the same RAM on both sides
        }
        std::printf("flat window %s: %d copies (%ld overlapping, %ld bytes), %ld differed\n", checked ? "off" : "on",
                    trials, overlaps, bytes, diffs);
        failed |= diffs != 0;
    }

    // Stores into the MMIO window (the gather pipe here) go through the write policy one byte at a
    // time, in the guest's order: the source is RAM below the window, so the guest copies backward,
    // dst + n - 1 first.
    ppc::g_ram = ram.data();
    NativeTestMemory::g_checkedAccess = false;
    long mmioDiffs = 0;
    for (int t = 0; t < 200; ++t) {
        const uint32_t n = 1 + uint32_t(rng() % 40);
        const uint32_t dst = 0xCC008000u + uint32_t(rng() % 64);
        NativeTestMemory::g_mmioStores.clear();
        CpuContext ctx{};
        ctx.gpr[3] = dst;
        ctx.gpr[4] = kArea + uint32_t(rng() % 0x1000);
        ctx.gpr[5] = n;
        const uint32_t s0 = ctx.gpr[4];
        Memcpy_HLE_80004338(&ctx);
        bool ok = NativeTestMemory::g_mmioStores.size() == n;
        for (uint32_t i = 0; ok && i < n; ++i) {
            const auto& store = NativeTestMemory::g_mmioStores[i];
            ok = store.address == dst + (n - 1 - i) && store.value == ppc::R8(s0 + (n - 1 - i));
        }
        ok = ok && ctx.gpr[0] == ppc::R8(s0) && ctx.gpr[4] == s0 && ctx.gpr[6] == dst;
        if (!ok) ++mmioDiffs;
    }
    std::printf("MMIO destinations: 200 copies, %ld differed\n", mmioDiffs);
    failed |= mmioDiffs != 0;
    return failed;
}
