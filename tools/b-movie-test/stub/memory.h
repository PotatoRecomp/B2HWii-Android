#pragma once
// tools/b-movie-test: guest memory in place of the runtime's memory.h and memory_access.h: one host reservation
// behind the whole 4 GiB guest space (pages appear as they are touched), reached as the runtime's flat window is,
// MKW_FLAT_GUEST_BASE + address, big-endian. The checked paths (Memory::*, the resolved fallbacks) use the same
// bytes; nothing here is MMIO.
#include "isa/big_endian.h"

#include <sys/mman.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace MovieTestMemory {
inline constexpr uint64_t kSpan = 0x1'0000'0000ull + 0x10000u;
inline uint8_t* Reserve() {
    void* p = mmap(nullptr, kSpan, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) {
        std::fprintf(stderr, "mmap failed\n");
        std::exit(2);
    }
    return static_cast<uint8_t*>(p);
}
inline uint8_t* const g_flat = Reserve();
inline uint8_t* At(uint32_t a, size_t n) {
    if (uint64_t(a) + n > kSpan) {
        std::fprintf(stderr, "guest access outside the test reservation: %08X\n", a);
        std::abort();
    }
    return g_flat + a;
}
}  // namespace MovieTestMemory

namespace GuestFlat {
inline bool g_testCheckedAccess = false;
inline bool RequiresCheckedAccess() noexcept { return g_testCheckedAccess; }
}  // namespace GuestFlat
#define MKW_FLAT_GUEST_BASE (MovieTestMemory::g_flat)

class Memory {
public:
    static uint8_t Read8(uint32_t a) { return *MovieTestMemory::At(a, 1); }
    static uint16_t Read16(uint32_t a) { return BigEndian::Read16(MovieTestMemory::At(a, 2)); }
    static uint32_t Read32(uint32_t a) { return BigEndian::Read32(MovieTestMemory::At(a, 4)); }
    static uint64_t Read64(uint32_t a) {
        const uint8_t* p = MovieTestMemory::At(a, 8);
        return (uint64_t(BigEndian::Read32(p)) << 32) | BigEndian::Read32(p + 4);
    }
    static void Write8(uint32_t a, uint8_t v) { *MovieTestMemory::At(a, 1) = v; }
    static void Write16(uint32_t a, uint16_t v) { BigEndian::Write16(MovieTestMemory::At(a, 2), v); }
    static void Write32(uint32_t a, uint32_t v) { BigEndian::Write32(MovieTestMemory::At(a, 4), v); }
    static void Write64(uint32_t a, uint64_t v) { BigEndian::Write64(MovieTestMemory::At(a, 8), v); }
    static uint8_t* GetPointer(uint32_t a, size_t n) { return MovieTestMemory::At(a, n); }
};

namespace MemoryInline {
template <typename T> inline T Swap(T v) {
    if constexpr (sizeof(T) == 1) return v;
    else if constexpr (sizeof(T) == 2) return static_cast<T>(__builtin_bswap16(static_cast<uint16_t>(v)));
    else if constexpr (sizeof(T) == 4) return static_cast<T>(__builtin_bswap32(static_cast<uint32_t>(v)));
    else return static_cast<T>(__builtin_bswap64(static_cast<uint64_t>(v)));
}
template <typename T> inline T Load(uint32_t a) {
    T v;
    std::memcpy(&v, MovieTestMemory::At(a, sizeof(T)), sizeof(T));
    return Swap(v);
}
template <typename T> inline void Store(uint32_t a, T v) {
    v = Swap(v);
    std::memcpy(MovieTestMemory::At(a, sizeof(T)), &v, sizeof(T));
}
inline uint8_t FlatRead8(uint32_t a) { return Load<uint8_t>(a); }
inline uint16_t FlatRead16(uint32_t a) { return Load<uint16_t>(a); }
inline uint32_t FlatRead32(uint32_t a) { return Load<uint32_t>(a); }
inline void FlatWrite8(uint32_t a, uint8_t v) { Store(a, v); }
inline void FlatWrite16(uint32_t a, uint16_t v) { Store(a, v); }
inline void FlatWrite32(uint32_t a, uint32_t v) { Store(a, v); }
inline void FlatWriteRam8(uint32_t a, uint8_t v) { Store(a, v); }
inline void FlatWriteRam16(uint32_t a, uint16_t v) { Store(a, v); }
inline void FlatWriteRam32(uint32_t a, uint32_t v) { Store(a, v); }
inline uint8_t* ResolveRangeHost(uint32_t base, int32_t minOffset, uint32_t length, bool, bool) {
    const uint32_t start = base + static_cast<uint32_t>(minOffset);
    if (length == 0 || length > (1u << 20) || start > UINT32_MAX - (length - 1)) return nullptr;
    return MovieTestMemory::At(start, length);
}
template <typename T> inline T ReadResolvedT(uint8_t* host, uint32_t offset, uint32_t address) {
    if (host == nullptr) return Load<T>(address);
    T v;
    std::memcpy(&v, host + offset, sizeof(T));
    return Swap(v);
}
template <typename T> inline void WriteResolvedT(uint8_t* host, uint32_t offset, uint32_t address, T v) {
    if (host == nullptr) { Store(address, v); return; }
    v = Swap(v);
    std::memcpy(host + offset, &v, sizeof(T));
}
inline uint8_t ReadResolved8(uint8_t* h, uint32_t o, uint32_t a) { return ReadResolvedT<uint8_t>(h, o, a); }
inline uint16_t ReadResolved16(uint8_t* h, uint32_t o, uint32_t a) { return ReadResolvedT<uint16_t>(h, o, a); }
inline uint32_t ReadResolved32(uint8_t* h, uint32_t o, uint32_t a) { return ReadResolvedT<uint32_t>(h, o, a); }
inline void WriteResolved8(uint8_t* h, uint32_t o, uint32_t a, uint8_t v) { WriteResolvedT(h, o, a, v); }
inline void WriteResolved16(uint8_t* h, uint32_t o, uint32_t a, uint16_t v) { WriteResolvedT(h, o, a, v); }
inline void WriteResolved32(uint8_t* h, uint32_t o, uint32_t a, uint32_t v) { WriteResolvedT(h, o, a, v); }
struct ResolvedLoadPair {
    uint32_t first = 0;
    uint32_t second = 0;
    bool valid = false;
};
inline ResolvedLoadPair ReadResolvedPair16(uint8_t* host, uint32_t offset) {
    if (host == nullptr) return {};
    const uint32_t packed = ReadResolvedT<uint32_t>(host, offset, 0);
    return {packed >> 16, packed & 0xFFFFu, true};
}
inline ResolvedLoadPair ReadResolvedPair32(uint8_t* host, uint32_t offset) {
    if (host == nullptr) return {};
    const uint64_t packed = ReadResolvedT<uint64_t>(host, offset, 0);
    return {static_cast<uint32_t>(packed >> 32), static_cast<uint32_t>(packed), true};
}
inline bool WriteResolvedPair16(uint8_t* host, uint32_t offset, uint32_t packed) {
    if (host == nullptr) return false;
    WriteResolvedT<uint32_t>(host, offset, 0, packed);
    return true;
}
inline bool WriteResolvedPair32(uint8_t* host, uint32_t offset, uint64_t packed) {
    if (host == nullptr) return false;
    WriteResolvedT<uint64_t>(host, offset, 0, packed);
    return true;
}
}  // namespace MemoryInline
