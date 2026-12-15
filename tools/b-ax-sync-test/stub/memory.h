#pragma once
// Stand-in for runtime/include/memory.h in the __AXSyncPBs host check: guest RAM is ppc_interp.h's
// flat 24 MiB at 0x80000000 (include ppc_interp.h first).
#include <cstddef>
#include <cstdint>

struct Memory {
    static bool Contains(uint32_t a, size_t n = 1) {
        return a >= ppc::kBase && uint64_t(a) + n <= uint64_t(ppc::kBase) + ppc::kSize;
    }
    static uint8_t* GetPointer(uint32_t a, size_t n) { return ppc::At(a, static_cast<uint32_t>(n)); }
};
