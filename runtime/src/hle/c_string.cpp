// strcmp (MSL, 0x802E1AB4) natively. Loading a scene's effects (nw4r::ef::Resource::RelocateCommand)
// looks every emitter's textures and children up by name, comparing thousands of strings in the one
// frame that loads them: about a quarter of the course intro's slow load frame on a Pixel 3 XL, a
// translated byte loop. The result is the guest's exactly: the difference of the first two bytes
// that differ, as unsigned values (its word loop only finds them faster), or 0 at a shared NUL.
#include "hle_stubs.h"
#include "memory.h"
#include "det_clock.h"
#include "netplay_session.h"
#include "runtime_log.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

// Compared in windows the guest map vouches for whole; a string that runs into an unmapped page
// goes byte by byte, so the guest's own access violation is what it hits.
constexpr uint32_t kWindow = 64;

int32_t CompareSlow(uint32_t a, uint32_t b) {
    while (true) {
        const uint8_t ca = Memory::Read8(a++);
        const uint8_t cb = Memory::Read8(b++);
        if (ca != cb) {
            return static_cast<int32_t>(ca) - static_cast<int32_t>(cb);
        }
        if (ca == 0) {
            return 0;
        }
    }
}

} // namespace

extern "C" int32_t Strcmp_HLE_802e1ab4(uint32_t a, uint32_t b)
{
    while (true) {
        // The inline page-table lookup: effect loading makes thousands of these calls on short names.
        uint8_t* pa = nullptr;
        uint8_t* pb = nullptr;
        if (!MemoryInline::TryGetPointerFast(a, kWindow, pa) || !MemoryInline::TryGetPointerFast(b, kWindow, pb)) {
            return CompareSlow(a, b);
        }
        for (uint32_t i = 0; i < kWindow; ++i) {
            if (pa[i] != pb[i]) {
                return static_cast<int32_t>(pa[i]) - static_cast<int32_t>(pb[i]);
            }
            if (pa[i] == 0) {
                return 0;
            }
        }
        a += kWindow;
        b += kWindow;
    }
}
PPC_NATIVE_OVERRIDE(8038F228, Strcmp_HLE_802e1ab4, int32_t, (uint32_t a, uint32_t b), (a, b));

// nw4r::ef::breffSearchName (0x80294CA0) and breftSearchName (0x80294E90), instruction for
// instruction the same: the first entry of an effect or texture project's name table whose name
// equals `name`, as project-table base + the entry's offset, or 0. Relocating a scene's effects
// calls them for every emitter; translated, each call paid a dispatch per strcmp, three times the
// compare itself, and the lookups were two thirds of the course intro's slowest frame on a Pixel 3 XL.
// Table: at project + *(u32*)project, a u16 count at +4, then per entry a big-endian u16 name
// length, the name (NUL included), and 8 bytes whose first big-endian word is the offset.
namespace {
uint32_t SearchEffectNameTable(uint32_t project, uint32_t name) {
    const uint32_t base = project + Memory::Read32(project);
    const uint32_t count = Memory::Read16(base + 4);
    uint32_t entry = base + 8;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t nameLength = Memory::Read16(entry);
        const uint32_t entryName = entry + 2;
        const uint32_t offset = Memory::Read32(entryName + nameLength);
        entry = entryName + nameLength + 8;
        if (Strcmp_HLE_802e1ab4(name, entryName) == 0) {
            return base + offset;
        }
    }
    return 0;
}
} // namespace

extern "C" uint32_t BreffSearchName_HLE_80294ca0(uint32_t project, uint32_t name)
{
    return SearchEffectNameTable(project, name);
}
#if 0
PPC_NATIVE_OVERRIDE(80294CA0, BreffSearchName_HLE_80294ca0, uint32_t, (uint32_t project, uint32_t name), (project, name));
#endif

extern "C" uint32_t BreftSearchName_HLE_80294e90(uint32_t project, uint32_t name)
{
    return SearchEffectNameTable(project, name);
}
#if 0
PPC_NATIVE_OVERRIDE(80294E90, BreftSearchName_HLE_80294e90, uint32_t, (uint32_t project, uint32_t name), (project, name));
#endif

// memcpy (MSL, 0x80004338) natively: a byte loop in the guest (lbzu/stbu, forward when the source
// is not below the destination, backward from the end otherwise, so a memmove), called from 528
// sites, 112 million calls and 1.24 billion bytes in the five-phone PGO profile of 2026-12-15, every
// byte a flat load, a flat store and the XER[CA] and cr0 updates of addic. Both ranges plain flat
// guest memory (no 32-bit wrap, nothing in the MMIO window, no checked-access build) take one host
// memmove, which leaves what the guest's loop leaves for any overlap; anything else runs the guest's
// loop byte for byte through the same flat accessors. The guest's scratch registers are set as its
// loop leaves them (r0 the last byte moved, r4/r6 the final cursors, r5 = 0, cr0 = EQ with XER[SO],
// XER[CA] = 1); r3, the destination, is returned untouched.
// On unless BASARA_MEMCPY_NATIVE=0 (the guest's loop for every call); network and deterministic
// (lockstep) play keep the loop as well.
namespace {

std::atomic<int8_t> g_memcpyNative{-1};

MKW_PPC_COLD bool MemcpyNativeInit() noexcept {
    const char* v = std::getenv("BASARA_MEMCPY_NATIVE");
    const char* why = "native (one host memmove for plain flat ranges; BASARA_MEMCPY_NATIVE=0 turns it off)";
    bool on = true;
    if (v != nullptr && std::strcmp(v, "0") == 0) {
        on = false;
        why = "translated loop (BASARA_MEMCPY_NATIVE=0)";
    } else if (NetplaySession::Active() || DetClock::Enabled()) {
        on = false;
        why = "translated loop (network or deterministic play)";
    }
    if (g_memcpyNative.exchange(on ? 1 : 0, std::memory_order_relaxed) < 0) {
        RT_LOGF(RT_TAG_RUNTIME, "memcpy: %s\n", why);
    }
    return on;
}

// [address, address + length) as one host range: no wrap, and nothing in the MMIO window
// (0xCC000000..0xCDFFFFFF), whose stores take the write policy and whose loads report.
bool FlatCopyRange(uint32_t address, uint32_t length) {
    const uint64_t end = static_cast<uint64_t>(address) + length;
    return end <= 0x1'0000'0000ull && (end <= 0xCC000000u || address >= 0xCE000000u);
}

} // namespace

extern "C" void Memcpy_HLE_80004338(CpuContext* ctx)
{
    const uint32_t dst = ctx->gpr[3], src = ctx->gpr[4], n = ctx->gpr[5];
    const bool backward = src < dst;  // cmplw r4, r3; blt
    if (n != 0) {
        int8_t on = g_memcpyNative.load(std::memory_order_relaxed);
        if (on < 0) [[unlikely]] {
            on = MemcpyNativeInit() ? 1 : 0;
        }
        if (on > 0 && !GuestFlat::RequiresCheckedAccess() && FlatCopyRange(src, n) && FlatCopyRange(dst, n)) {
            // The byte the guest's last lbzu loads is never one its loop has overwritten by then.
            ctx->gpr[0] = MemoryInline::FlatRead8(backward ? src : src + (n - 1u));
            std::memmove(MKW_FLAT_GUEST_BASE + dst, MKW_FLAT_GUEST_BASE + src, n);
        } else if (backward) {
            uint32_t r0 = 0;
            for (uint32_t i = n; i-- != 0;) {
                r0 = MemoryInline::FlatRead8(src + i);
                MemoryInline::FlatWrite8(dst + i, static_cast<uint8_t>(r0));
            }
            ctx->gpr[0] = r0;
        } else {
            uint32_t r0 = 0;
            for (uint32_t i = 0; i != n; ++i) {
                r0 = MemoryInline::FlatRead8(src + i);
                MemoryInline::FlatWrite8(dst + i, static_cast<uint8_t>(r0));
            }
            ctx->gpr[0] = r0;
        }
    }
    ctx->gpr[4] = backward ? src : src - 1u + n;
    ctx->gpr[5] = 0;
    ctx->gpr[6] = backward ? dst : dst - 1u + n;
    ctx->xer |= 0x20000000u;  // the last addic. r5, r5, -1 ran with r5 = 1
    SetCRResident(ctx->cr, ctx->xer, 0, static_cast<int32_t>(0), static_cast<int32_t>(0));
}
PPC_NATIVE_OVERRIDE_VOID(80004338, Memcpy_HLE_80004338, (CpuContext* ctx), (ctx));
