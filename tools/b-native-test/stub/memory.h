#pragma once
// Stand-in for runtime/include/memory.h in the native host checks: guest RAM is ppc_interp.h's flat
// 24 MiB at 0x80000000 (include ppc_interp.h first). The flat window can be switched off
// (g_checkedAccess, a checked-access build), and stores into the MMIO window are logged instead of
// landing, as the runtime's write policy hands them to the devices.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../../runtime/include/isa/ppc_isa_cr.h"

namespace NativeTestMemory {
inline bool g_checkedAccess = false;
struct MmioStore {
    uint32_t address;
    uint8_t value;
};
inline std::vector<MmioStore> g_mmioStores;
inline bool IsMmio(uint32_t a) { return (a & 0xFE000000u) == 0xCC000000u; }
} // namespace NativeTestMemory

namespace GuestFlat {
inline bool RequiresCheckedAccess() noexcept { return NativeTestMemory::g_checkedAccess; }
}
#define MKW_FLAT_GUEST_BASE (reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(ppc::g_ram) - ppc::kBase))

struct Memory {
    static uint8_t Read8(uint32_t a) { return static_cast<uint8_t>(ppc::R8(a)); }
    static uint16_t Read16(uint32_t a) { return static_cast<uint16_t>(ppc::R16(a)); }
    static uint32_t Read32(uint32_t a) { return ppc::R32(a); }
    // The runtime's exception-safe pair (hle code): false outside guest RAM instead of throwing.
    static bool TryRead32(uint32_t a, uint32_t& v) noexcept {
        if (a < ppc::kBase || uint64_t(a) + 4 > uint64_t(ppc::kBase) + ppc::kSize) return false;
        v = ppc::R32(a);
        return true;
    }
    static bool TryWrite32(uint32_t a, uint32_t v) noexcept {
        if (a < ppc::kBase || uint64_t(a) + 4 > uint64_t(ppc::kBase) + ppc::kSize) return false;
        ppc::W32(a, v);
        return true;
    }
    static void Write8(uint32_t a, uint8_t v) {
        if (NativeTestMemory::IsMmio(a)) NativeTestMemory::g_mmioStores.push_back({a, v});
        else ppc::W8(a, v);
    }
};

namespace MemoryInline {
inline bool TryGetPointerFast(uint32_t a, size_t n, uint8_t*& p) {
    if (a < ppc::kBase || uint64_t(a) + n > uint64_t(ppc::kBase) + ppc::kSize) { p = nullptr; return false; }
    p = ppc::g_ram + (a - ppc::kBase);
    return true;
}
inline uint8_t FlatRead8(uint32_t a) { return Memory::Read8(a); }
inline void FlatWrite8(uint32_t a, uint8_t v) { Memory::Write8(a, v); }
} // namespace MemoryInline
