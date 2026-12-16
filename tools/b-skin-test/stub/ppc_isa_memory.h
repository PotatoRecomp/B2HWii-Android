#pragma once

// Guest memory for tools/b-skin-test, in place of the runtime's memory.h seam that isa/ppc_isa_quantized.h
// includes: one host reservation behind the whole 4 GiB guest space (pages appear as they are touched), reached as
// the runtime's flat window is, MKW_FLAT_GUEST_BASE + address; a guest loop that runs over its own indices (src and
// dst overlapping) reads wherever they point, as on the console. The slow paths (Memory::*) use the same bytes.
#include "isa/big_endian.h"

#include <sys/mman.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace SkinTestMemory {
inline constexpr uint64_t kLow = 0, kHigh = 0x1'0000'0000ull;
inline uint8_t* Reserve() {
    void* p = mmap(nullptr, kHigh + 0x10000u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) {
        std::fprintf(stderr, "mmap failed\n");
        std::exit(2);
    }
    return static_cast<uint8_t*>(p);
}
inline uint8_t* const g_flat = Reserve();
inline uint8_t* At(uint32_t a, size_t n) {
    if (uint64_t(a) + n > kHigh + 0x10000u) {
        std::fprintf(stderr, "guest access outside the test reservation: %08X\n", a);
        std::abort();
    }
    return g_flat + a;
}
inline unsigned slowAccesses = 0;
}

namespace GuestFlat {
inline bool RequiresCheckedAccess() noexcept { return false; }
}
#define MKW_FLAT_GUEST_BASE (SkinTestMemory::g_flat)

class Memory {
public:
    static uint8_t Read8(uint32_t a) { ++SkinTestMemory::slowAccesses; return *SkinTestMemory::At(a, 1); }
    static uint16_t Read16(uint32_t a) { ++SkinTestMemory::slowAccesses; return BigEndian::Read16(SkinTestMemory::At(a, 2)); }
    static uint32_t Read32(uint32_t a) { ++SkinTestMemory::slowAccesses; return BigEndian::Read32(SkinTestMemory::At(a, 4)); }
    static uint64_t Read64(uint32_t a) {
        ++SkinTestMemory::slowAccesses;
        const uint8_t* p = SkinTestMemory::At(a, 8);
        return (uint64_t(BigEndian::Read32(p)) << 32) | BigEndian::Read32(p + 4);
    }
    static void Write8(uint32_t a, uint8_t v) { ++SkinTestMemory::slowAccesses; *SkinTestMemory::At(a, 1) = v; }
    static void Write16(uint32_t a, uint16_t v) { ++SkinTestMemory::slowAccesses; BigEndian::Write16(SkinTestMemory::At(a, 2), v); }
    static void Write32(uint32_t a, uint32_t v) { ++SkinTestMemory::slowAccesses; BigEndian::Write32(SkinTestMemory::At(a, 4), v); }
    static void Write64(uint32_t a, uint64_t v) { ++SkinTestMemory::slowAccesses; BigEndian::Write64(SkinTestMemory::At(a, 8), v); }
};

namespace MemoryInline {
inline bool FlatWriteNeedsPolicy(uint32_t a) { return (a & 0xFE000000u) == 0xCC000000u; }
inline uint16_t FlatRead16(uint32_t a) { return BigEndian::Read16(SkinTestMemory::At(a, 2)); }
inline uint32_t FlatRead32(uint32_t a) { return BigEndian::Read32(SkinTestMemory::At(a, 4)); }
inline bool TryGetPointerFast(uint32_t a, size_t n, uint8_t*& host) {
    host = SkinTestMemory::At(a, n);
    return true;
}
inline bool TryGetWritablePointerFast(uint32_t a, size_t n, uint8_t*& host) { return TryGetPointerFast(a, n, host); }
template <typename T> T ReadResolvedFallback(uint32_t a) {
    T v{};
    std::memcpy(&v, SkinTestMemory::At(a, sizeof(T)), sizeof(T));
    return v;
}
template <typename T> void WriteResolvedFallback(uint32_t a, T v) { std::memcpy(SkinTestMemory::At(a, sizeof(T)), &v, sizeof(T)); }
#define SKIN_TEST_MEMORY_WIDTH(Bits, Type) \
inline Type ReadStack##Bits(uint32_t a) { Type v; std::memcpy(&v, SkinTestMemory::At(a, sizeof(Type)), sizeof(Type)); return v; } \
inline void WriteStack##Bits(uint32_t a, Type v) { std::memcpy(SkinTestMemory::At(a, sizeof(Type)), &v, sizeof(Type)); } \
inline Type ReadResolved##Bits(uint8_t*, uint32_t, uint32_t a) { return ReadStack##Bits(a); } \
inline void WriteResolved##Bits(uint8_t*, uint32_t, uint32_t a, Type v) { WriteStack##Bits(a, v); }
SKIN_TEST_MEMORY_WIDTH(8, uint8_t)
SKIN_TEST_MEMORY_WIDTH(16, uint16_t)
SKIN_TEST_MEMORY_WIDTH(32, uint32_t)
SKIN_TEST_MEMORY_WIDTH(64, uint64_t)
#undef SKIN_TEST_MEMORY_WIDTH
}
