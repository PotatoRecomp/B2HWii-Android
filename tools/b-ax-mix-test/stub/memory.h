#pragma once
// Guest memory for the AX mix test: MEM1 (24 MB) and a 16 MB MEM2, each image owned by the
// driver, which points these at the image of the version under test before every call.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
namespace GuestFlat {
inline void NoteHostAccess(uint32_t, uint64_t, const void*) noexcept {}
}
namespace MemoryInline {
inline uint16_t ByteSwap16(uint16_t v) { return __builtin_bswap16(v); }
inline uint32_t ByteSwap32(uint32_t v) { return __builtin_bswap32(v); }
}
struct Memory {
    struct AccessViolation : std::runtime_error {
        AccessViolation() : std::runtime_error("access violation") {}
    };
    static inline uint8_t* mem1 = nullptr;
    static inline uint32_t lastViolation = 0;
    static inline uint8_t* mem2 = nullptr;
    static constexpr size_t kMem1Size = 0x01800000u;
    static constexpr size_t kMem2Size = 0x01000000u;
    static constexpr uint32_t kMem1CachedBase = 0x80000000u;
    static constexpr uint32_t kMem1UncachedBase = 0xC0000000u;
    static constexpr uint32_t kMem2PhysicalBase = 0x10000000u;
    static constexpr uint32_t kMem2CachedBase = 0x90000000u;
    static constexpr uint32_t kMem2UncachedBase = 0xD0000000u;
    static uint8_t* Host(uint32_t a, size_t n) {
        const uint32_t m1 = a & 0x3FFFFFFFu;
        if ((a & 0x80000000u) && m1 < kMem1Size && n <= kMem1Size - m1) return mem1 + m1;
        const uint32_t m2 = a & 0x0FFFFFFFu;
        if ((a >> 28) == 0x9u || (a >> 28) == 0xDu) {
            if (m2 < kMem2Size && n <= kMem2Size - m2) return mem2 + m2;
        }
        return nullptr;
    }
    static bool Contains(uint32_t a, size_t n = 1) { return Host(a, n) != nullptr; }
    static uint8_t* GetPointer(uint32_t a, size_t n) {
        if (uint8_t* h = Host(a, n)) return h;
        lastViolation = a;
        throw AccessViolation();
    }
    static uint8_t Read8(uint32_t a) { return *GetPointer(a, 1); }
    static uint16_t Read16(uint32_t a) { uint16_t v; std::memcpy(&v, GetPointer(a, 2), 2); return __builtin_bswap16(v); }
    static uint32_t Read32(uint32_t a) { uint32_t v; std::memcpy(&v, GetPointer(a, 4), 4); return __builtin_bswap32(v); }
    static void Write16(uint32_t a, uint16_t v) { v = __builtin_bswap16(v); std::memcpy(GetPointer(a, 2), &v, 2); }
    static void Write32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(GetPointer(a, 4), &v, 4); }
    static bool TryRead32(uint32_t a, uint32_t& v) { if (!Contains(a, 4)) return false; v = Read32(a); return true; }
    static bool TryWrite32(uint32_t a, uint32_t v) { if (!Contains(a, 4)) return false; Write32(a, v); return true; }
};
