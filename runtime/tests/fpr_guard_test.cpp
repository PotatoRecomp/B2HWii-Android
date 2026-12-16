// PpcNonvolatileFprGuard check: for every mask shape the guard sees (zero, the full f14..f31 mask
// natives carry, contiguous runs, scattered bits, bits outside f14..f31), exactly the masked
// nonvolatile FPRs come back with their entry bits and every other FPR keeps what the "callee" wrote.
// Needs the runtime's include set (abi_bridge.h); e.g. for AArch64 under qemu-user:
//   clang++ --target=aarch64-linux-android29 -std=gnu++20 -O2 -static -static-libstdc++ -w
//           -DTARGET_PC -DNOMINMAX -DAURORA -DAURORA_ENABLE_GX -DMKW_TRANSLATED_TU=1
//           -Iruntime/include -Iruntime/src -I. -Iaurora/include -Ithird_party/deps/fmt/include
//           -Ithird_party/deps/SDL/include -Ithird_party/deps/xxhash -Ithird_party/deps/imgui
//           -isystem runtime/third_party/toml11 -isystem runtime/third_party
//           runtime/tests/fpr_guard_test.cpp -o fpr_guard_test
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ppc_runtime.h"
#include "abi_bridge.h"

static uint64_t Bits(const PPC_FPR& f) { uint64_t b; std::memcpy(&b, &f, 8); return b; }
static void Set(PPC_FPR& f, uint64_t b) { std::memcpy(&f, &b, 8); }

static unsigned failures = 0, checks = 0;
static void CheckMask(uint32_t mask) {
    CpuContext ctx{};
    for (int i = 0; i < 32; ++i) Set(ctx.fpr[i], 0x1000000000000000ull * (i % 15) + 0x0123456789ABCDEFull * (i + 1));
    CpuContext entry = ctx;
    {
        PpcNonvolatileFprGuard guard(&ctx, mask);
        for (int i = 0; i < 32; ++i) Set(ctx.fpr[i], ~Bits(ctx.fpr[i]) ^ (uint64_t(mask) << 7));
    }
    const uint32_t effective = mask & kPpcAllNonvolatileFprMask;
    for (int i = 0; i < 32; ++i) {
        const bool restored = (effective >> i) & 1u;
        const uint64_t want = restored ? Bits(entry.fpr[i]) : (~Bits(entry.fpr[i]) ^ (uint64_t(mask) << 7));
        ++checks;
        if (Bits(ctx.fpr[i]) != want) {
            if (failures++ < 10) std::printf("mask %08x f%d got %016llx want %016llx\n", mask, i,
                                             (unsigned long long)Bits(ctx.fpr[i]), (unsigned long long)want);
        }
    }
}

int main() {
    CheckMask(0);
    CheckMask(kPpcAllNonvolatileFprMask);
    CheckMask(0xFFFFFFFFu);
    for (int lo = 0; lo < 32; ++lo) for (int hi = lo; hi < 32; ++hi) {
        uint32_t run = 0;
        for (int b = lo; b <= hi; ++b) run |= 1u << b;
        CheckMask(run);
    }
    uint32_t x = 0x12345678u;
    for (int n = 0; n < 200000; ++n) { x = x * 1664525u + 1013904223u; CheckMask(x); CheckMask(x & 0xFFFFC000u); }
    // A null context is a no-op.
    { PpcNonvolatileFprGuard guard(nullptr, kPpcAllNonvolatileFprMask); }
    std::printf("%s: %u checks, %u failures\n", failures ? "FAILED" : "passed", checks, failures);
    return failures ? 1 : 0;
}
