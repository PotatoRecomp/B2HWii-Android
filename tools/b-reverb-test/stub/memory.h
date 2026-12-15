#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
struct Memory {
    static inline uint8_t* ram = nullptr;
    static constexpr uint32_t kBase = 0x80000000u, kSize = 0x01000000u;
    static bool Contains(uint32_t a, size_t n = 1) { return a >= kBase && uint64_t(a) + n <= uint64_t(kBase) + kSize; }
    static uint8_t* GetPointer(uint32_t a, size_t) { return ram + (a - kBase); }
    static bool TryRead32(uint32_t a, uint32_t& v) {
        if (!Contains(a, 4)) return false;
        std::memcpy(&v, ram + (a - kBase), 4);
        v = __builtin_bswap32(v);
        return true;
    }
    static void Write32(uint32_t a, uint32_t v) {
        v = __builtin_bswap32(v);
        std::memcpy(ram + (a - kBase), &v, 4);
    }
};
