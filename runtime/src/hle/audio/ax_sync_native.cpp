// __AXSyncPBs (0x80374F1C) natively. Every 3 ms AX frame __AXOutNewFrame, in the AI DMA callback on the
// game thread, walks the voice stacks (priority 31 down to 1): a running voice is costed in DSP cycles
// (two tables), a voice over the budget is stopped and queued for its callback, every other one copies
// the PB fields its sync flags name from the CPU's copy in its VPB to the DSP's PB (or, for a few, back)
// in __AXSyncPB (0x803749CC), with depop sums in __AXDepopVoice (0x80374858); then the free stack
// (priority 0) is cleared. Basara chains all 96 voices into those stacks, so the walk visits 96 VPBs a
// frame however few play; translated it was 0.29 % of every block count in the five-phone PGO profile of
// 2026-12-15 (func_80374F1C 0.215 %, func_803749CC 0.074 %), each field a checked big-endian load and
// store. SB3Utage made the same walk native (fe83b2d) and measured it at about 39 % of its AX callback on
// a PC battle route; this one is read from Basara's own disassembly (an older SDK: the stack head,
// command-list cycles and callback push are calls here, the SDA layout differs, the per-voice code is
// the same).
//
// It follows the guest instructions one for one on host pointers, every copy a byte copy as the
// lhz/sth, lwz/stw and memcpy pairs are; the DC range calls go to the same natives as the translated
// walk's. A frame runs natively only when the layout is the one AXInit builds (checked first, every
// frame): the PB, ITD and VPB arrays, the SDA block and the tables in guest RAM and apart from one
// another, every VPB on the stacks one of the array's (at most maxVoices of them, so no loop), with its
// PB index below maxVoices and its ITD buffer inside the ITD array. The walk writes only VPB fields at
// 0x08 and 0x1C and past 0x28, the PB and ITD arrays and SDA words, never a stack link, so what was
// checked holds for the whole walk, and the order of the native's writes cannot matter where the
// guest's are to distinct bytes. Any other frame runs the translated walk (logged once). Like the other
// natives it leaves the guest's scratch registers and the dead stack frame below r1 alone; the caller
// is compiled C and reads nothing back.
//
// tools/b-ax-sync-test runs func_80374F1C's own bytes from main.dol (with the helpers and memcpy it
// calls) in a small PowerPC interpreter against this native on random voice stacks and PBs.
//
// On unless BASARA_AX_SYNC_NATIVE=0 or BASARA_NO_COUCH_FASTPATHS (the translated walk, which stays in
// the build: this registers as the address's native, so a translate turns its callers into
// InvokeDirectCpu); network and deterministic (lockstep) play keep the translated one.
// BASARA_AX_SYNC_COMPARE=1 runs both on every frame from the same guest state, keeps the translated
// result and logs once a second how many frames differed.
#include "abi_bridge.h"
#include "det_clock.h"
#include "memory.h"
#include "netplay_session.h"
#include "runtime_log.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

// The translated walk (generated/build_shards/base_common): off, fallback and the compare reference.
extern "C" void func_80374F1C(CpuContext* ctx);
extern "C" void DCInvalidateRange_801a1600(uint32_t addr, uint32_t length);
extern "C" void DCFlushRange_801a162c(uint32_t addr, uint32_t length);

namespace AxSyncNative {
namespace {

// SDA globals (r13 = 0x80667C80) and tables, from the disassembly.
constexpr uint32_t kSdaFirst = 0x80662C08u;
constexpr uint32_t kCallbackStack = 0x80662C08u;      // __AXPushCallbackStack (0x8037277C)
constexpr uint32_t kCommandListCycles = 0x80662C64u;  // __AXGetCommandListCycles (0x803732D4)
constexpr uint32_t kPbArrayPtr = 0x80662D08u;         // the DSP's PBs, 0x140 bytes each
constexpr uint32_t kItdArrayPtr = 0x80662D0Cu;        // 0x40 bytes a voice
constexpr uint32_t kVpbArrayPtr = 0x80662D10u;        // 0x168 bytes a voice: links, index, flags, then a PB
constexpr uint32_t kMaxVoices = 0x80662D14u;          // 96 (__AXAllocInit, 0x80375274)
constexpr uint32_t kNumVoices = 0x80662D18u;          // voices synced this frame
constexpr uint32_t kCyclesUsed = 0x80662D1Cu;
constexpr uint32_t kCyclesMax = 0x80662D20u;
constexpr uint32_t kSdaEnd = 0x80662D24u;
constexpr uint32_t kStackHeads = 0x805A6D10u;        // __AXGetStackHead (0x80372540): 32 priorities
constexpr uint32_t kMixCycleTable = 0x804ED560u;     // 32 words
constexpr uint32_t kRemoteCycleTable = 0x804ED5E0u;  // 4 words
constexpr uint32_t kPbSize = 0x140u;
constexpr uint32_t kItdSize = 0x40u;
constexpr uint32_t kVpbSize = 0x168u;
constexpr uint32_t kPbCopy = 0x28u;  // the VPB's PB

uint16_t L16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
uint32_t L32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}
void S16(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}
void S32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}
uint32_t RotL(uint32_t v, unsigned n) { return n == 0 ? v : (v << n) | (v >> (32u - n)); }

// One frame's guest state as host pointers, once Prepare has checked the layout.
struct Frame {
    uint8_t* sda = nullptr;
    const uint8_t* heads = nullptr;
    const uint8_t* mixTable = nullptr;
    const uint8_t* remoteTable = nullptr;
    uint8_t* pb = nullptr;
    uint8_t* itd = nullptr;
    uint8_t* vpb = nullptr;
    uint32_t pbGuest = 0, itdGuest = 0, vpbGuest = 0, max = 0;
    uint32_t voices = 0;  // VPBs on the stacks

    uint8_t* Sda(uint32_t address) const { return sda + (address - kSdaFirst); }
    uint8_t* Vpb(uint32_t address) const { return vpb + (address - vpbGuest); }
    uint8_t* Pb(const uint8_t* v) const { return pb + L32(v + 0x18) * kPbSize; }
};

uint8_t* Host(uint32_t address, uint32_t size) {
    return Memory::Contains(address, size) ? Memory::GetPointer(address, size) : nullptr;
}

bool Apart(uint32_t a, uint32_t aSize, uint32_t b, uint32_t bSize) {
    return static_cast<uint64_t>(a) + aSize <= b || static_cast<uint64_t>(b) + bSize <= a;
}

bool Prepare(Frame& f) {
    f.sda = Host(kSdaFirst, kSdaEnd - kSdaFirst);
    f.heads = Host(kStackHeads, 32 * 4);
    f.mixTable = Host(kMixCycleTable, 32 * 4);
    f.remoteTable = Host(kRemoteCycleTable, 4 * 4);
    if (f.sda == nullptr || f.heads == nullptr || f.mixTable == nullptr || f.remoteTable == nullptr) return false;
    f.pbGuest = L32(f.Sda(kPbArrayPtr));
    f.itdGuest = L32(f.Sda(kItdArrayPtr));
    f.vpbGuest = L32(f.Sda(kVpbArrayPtr));
    f.max = L32(f.Sda(kMaxVoices));
    if (f.max == 0 || f.max > 256) return false;
    const uint32_t pbBytes = f.max * kPbSize, itdBytes = f.max * kItdSize, vpbBytes = f.max * kVpbSize;
    f.pb = Host(f.pbGuest, pbBytes);
    f.itd = Host(f.itdGuest, itdBytes);
    f.vpb = Host(f.vpbGuest, vpbBytes);
    if (f.pb == nullptr || f.itd == nullptr || f.vpb == nullptr) return false;
    // Everything the walk writes apart from everything else it reads or writes.
    const struct {
        uint32_t address, size;
    } ranges[] = {{f.pbGuest, pbBytes},       {f.itdGuest, itdBytes},     {f.vpbGuest, vpbBytes},
                  {kSdaFirst, kSdaEnd - kSdaFirst}, {kStackHeads, 32 * 4}, {kMixCycleTable, 32 * 4},
                  {kRemoteCycleTable, 4 * 4}};
    for (size_t i = 0; i < 4; ++i) {
        for (size_t j = i + 1; j < sizeof(ranges) / sizeof(ranges[0]); ++j) {
            if (!Apart(ranges[i].address, ranges[i].size, ranges[j].address, ranges[j].size)) return false;
        }
    }
    f.voices = 0;
    for (uint32_t priority = 0; priority < 32; ++priority) {
        for (uint32_t v = L32(f.heads + priority * 4); v != 0;) {
            const uint32_t at = v - f.vpbGuest;
            if (at >= vpbBytes || at % kVpbSize != 0 || ++f.voices > f.max) return false;
            const uint8_t* p = f.Vpb(v);
            if (L32(p + 0x18) >= f.max || L32(p + 0x24) - f.itdGuest > itdBytes - kItdSize) return false;
            v = L32(p);
        }
    }
    return true;
}

// __AXDepopVoice (0x80374858): each accumulator += the PB's signed 16-bit depop value.
void DepopVoice(const Frame& f, const uint8_t* pb) {
    // (accumulator, PB offset) as the guest pairs them.
    static constexpr struct {
        uint32_t accumulator, offset;
    } kPairs[] = {
        {0x80662D04u, 0x52}, {0x80662CF8u, 0x54}, {0x80662CECu, 0x56}, {0x80662CE0u, 0x58},
        {0x80662D00u, 0x5A}, {0x80662CF4u, 0x5C}, {0x80662CE8u, 0x5E}, {0x80662CDCu, 0x60},
        {0x80662CFCu, 0x62}, {0x80662CF0u, 0x64}, {0x80662CE4u, 0x66}, {0x80662CD8u, 0x68},
        {0x80662CD4u, 0xFA}, {0x80662CD0u, 0xFC}, {0x80662CCCu, 0xFE}, {0x80662CC8u, 0x100},
        {0x80662CC4u, 0x102}, {0x80662CC0u, 0x104}, {0x80662CBCu, 0x106}, {0x80662CB8u, 0x108},
    };
    for (const auto& pair : kPairs) {
        uint8_t* acc = f.Sda(pair.accumulator);
        S32(acc, L32(acc) + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(L16(pb + pair.offset)))));
    }
}

// to[off, off + n) = from[off, off + n): the lhz/sth, lwz/stw and memcpy (0x80004338) copies; the two
// PBs are in different arrays.
void Copy(uint8_t* to, const uint8_t* from, uint32_t off, uint32_t n) { std::memcpy(to + off, from + off, n); }

// __AXSyncPB (0x803749CC): the DSP's PB of this voice from its VPB copy, field groups by sync flag.
void SyncPB(const Frame& f, uint8_t* v) {
    uint8_t* numVoices = f.Sda(kNumVoices);
    S32(numVoices, L32(numVoices) + 1u);
    uint8_t* dst = f.Pb(v);
    uint8_t* src = v + kPbCopy;
    const uint32_t flags = L32(v + 0x1C);
    if (flags == 0) {  // 0x80374A18: nothing to send; the DSP's state, loop flag and position come back
        Copy(src, dst, 0x10, 2);
        Copy(src, dst, 0x6A, 2);
        Copy(src, dst, 0x7A, 4);
        return;
    }
    if (flags & 0x80000000u) {  // 0x80374A44: the whole PB
        Copy(dst, src, 0, kPbSize);
        return;
    }
    if (flags & 0x1u) Copy(dst, src, 0x08, 4);
    if (flags & 0x2u) Copy(dst, src, 0x0C, 4);
    if (flags & 0x4u) {
        Copy(dst, src, 0x10, 2);
    } else {
        Copy(src, dst, 0x10, 2);
    }
    if (flags & 0x8u) Copy(dst, src, 0x12, 2);
    if (flags & 0x10u) Copy(dst, src, 0x14, 0x30);
    if (flags & 0x40u) {
        Copy(dst, src, 0x4E, 4);
    } else if (flags & 0x20u) {  // 0x80374AE8: the whole mix block, then the voice's ITD buffer cleared
        Copy(dst, src, 0x44, 0x0E);
        std::memset(f.itd + (L32(v + 0x24) - f.itdGuest), 0, kItdSize);
    }
    if (flags & 0x80u) Copy(dst, src, 0x52, 0x18);
    if (flags & 0x200u) {
        Copy(src, dst, 0x6A, 2);
        Copy(dst, src, 0x6C, 2);
    } else if (flags & 0x100u) {
        Copy(dst, src, 0x6A, 4);
    }
    if (flags & 0x7800u) {  // 0x80374BBC
        if (flags & 0x800u) Copy(dst, src, 0x6E, 2);
        if (flags & 0x1000u) Copy(dst, src, 0x72, 4);
        if (flags & 0x2000u) Copy(dst, src, 0x76, 4);
        if (flags & 0x4000u) {
            Copy(dst, src, 0x7A, 4);
        } else {
            Copy(src, dst, 0x7A, 4);
        }
    } else if (flags & 0x400u) {
        Copy(dst, src, 0x6E, 0x10);
    } else {
        Copy(src, dst, 0x7A, 4);
    }
    if (flags & 0x8000u) Copy(dst, src, 0x7E, 0x28);
    if (flags & 0x20000u) {
        Copy(dst, src, 0xA6, 4);
    } else if (flags & 0x10000u) {
        Copy(dst, src, 0xA6, 0x0E);
    }
    if (flags & 0x40000u) Copy(dst, src, 0xB4, 6);
    if (flags & 0x100000u) {
        Copy(dst, src, 0xBE, 4);
    } else if (flags & 0x80000u) {
        Copy(dst, src, 0xBA, 8);
    }
    if (flags & 0x400000u) {
        Copy(dst, src, 0xCC, 0x0A);
    } else if (flags & 0x200000u) {
        Copy(dst, src, 0xC2, 0x14);
    }
    if (flags & 0x800000u) Copy(dst, src, 0xD6, 2);
    if (flags & 0x1000000u) Copy(dst, src, 0xD8, 2);
    if (flags & 0x2000000u) Copy(dst, src, 0xDA, 0x20);
    if (flags & 0x4000000u) Copy(dst, src, 0xFA, 0x10);
    if (flags & 0x8000000u) Copy(dst, src, 0x10A, 0x0A);
    if (flags & 0x20000000u) {
        Copy(dst, src, 0x118, 4);
    } else if (flags & 0x40000000u) {
        Copy(dst, src, 0x11E, 0x0A);
    } else if (flags & 0x10000000u) {
        Copy(dst, src, 0x114, 0x14);
    }
}

// The DSP cycles of a running voice (0x80374FD4..0x80375120).
uint32_t VoiceCycles(const Frame& f, const uint8_t* v) {
    uint32_t cycles = 0x183;
    if (L16(v + 0xE2) != 0) cycles += 0x135;
    if (L16(v + 0xEA) != 0) cycles += 0x400;
    if (L16(v + 0x6C) == 1) cycles += 0x1B;
    const uint32_t srcType = L16(v + 0x30);
    const uint32_t ratio = static_cast<uint32_t>(L16(v + 0xCE)) << 16 | L16(v + 0xD0);
    const uint32_t scaled = ((ratio << 9) + 0x10000u - 0x8000u) >> 16;
    cycles += srcType == 0 ? scaled + 0x619u : srcType == 1 ? scaled + 0x5BAu : 0x25Du;
    const uint32_t mix = L32(v + 0x34);
    for (const unsigned rot : {13u, 2u, 8u, 18u}) cycles += L32(f.mixTable + (RotL(mix, rot) & 0x7Cu));
    if (L16(v + 0xFE) == 1) {
        cycles += 0x265;
        const uint32_t lpf = L16(v + 0x13C);
        if (lpf == 1) {
            cycles += 0x76;
        } else if (lpf == 2) {
            cycles += 0x342;
        }
        const uint32_t remote = L16(v + 0x100);
        for (const unsigned rot : {30u, 2u, 20u, 22u, 24u, 26u, 28u, 0u}) {
            cycles += L32(f.remoteTable + (RotL(remote, rot) & 0xCu));
        }
    }
    return cycles;
}

// The walk (0x80374F1C), r3 = the DSP cycles the caller keeps back.
void Run(const Frame& f, uint32_t lessDspCycles) {
    S32(f.Sda(kNumVoices), 0);
    DCInvalidateRange_801a1600(f.pbGuest, f.max * kPbSize);
    DCInvalidateRange_801a1600(f.itdGuest, f.max << 6);
    uint32_t cycles = L32(f.Sda(kCommandListCycles)) + f.max * 0x258u + lessDspCycles + 0x20u;
    for (uint32_t priority = 31; priority != 0; --priority) {
        for (uint32_t address = L32(f.heads + priority * 4); address != 0;) {
            uint8_t* v = f.Vpb(address);
            if (L16(v + 0x6C) == 1) cycles += 0x81;
            if (L32(v + 0x20) != 0) DepopVoice(f, f.Pb(v));
            if (L16(v + 0x38) == 1) {  // running
                cycles += VoiceCycles(f, v);
                if (L32(f.Sda(kCyclesMax)) > cycles) {
                    SyncPB(f, v);
                } else {  // 0x8037513C: over the DSP's budget: stopped, and its callback queued
                    uint8_t* pb = f.Pb(v);
                    if (L16(pb + 0x10) == 1) DepopVoice(f, pb);
                    S16(v + 0x38, 0);
                    S16(pb + 0x10, 0);
                    uint8_t* stack = f.Sda(kCallbackStack);
                    S32(v + 0x08, L32(stack));
                    S32(stack, address);
                }
            } else {
                SyncPB(f, v);
            }
            S32(v + 0x1C, 0);
            S32(v + 0x20, 0);
            address = L32(v);
        }
    }
    S32(f.Sda(kCyclesUsed), cycles);
    for (uint32_t address = L32(f.heads); address != 0;) {  // the free stack
        uint8_t* v = f.Vpb(address);
        if (L32(v + 0x20) != 0) DepopVoice(f, f.Pb(v));
        S32(v + 0x20, 0);
        S16(f.Pb(v) + 0x10, 0);
        address = L32(v);
    }
    DCFlushRange_801a162c(f.pbGuest, f.max * kPbSize);
    DCFlushRange_801a162c(f.itdGuest, f.max << 6);
}

enum Mode : int8_t { kUnset = -1, kTranslated = 0, kNative = 1, kCompare = 2 };
Mode g_mode = kUnset;

bool EnvIs(const char* name, const char* value) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, value) == 0;
}

// Decided at the first frame, after network and lockstep play are: the choice holds for the run.
MKW_PPC_COLD Mode Decide() {
    Mode mode = kNative;
    const char* why = "native (__AXSyncPBs on host pointers; BASARA_AX_SYNC_NATIVE=0 turns it off)";
    if (EnvIs("BASARA_AX_SYNC_COMPARE", "1")) {
        mode = kCompare;
        why = "compare (native and translated walk on every frame from the same state, the translated result "
              "kept; a line a second)";
    } else if (EnvIs("BASARA_AX_SYNC_NATIVE", "0") || std::getenv("BASARA_NO_COUCH_FASTPATHS") != nullptr) {
        mode = kTranslated;
        why = "translated (BASARA_AX_SYNC_NATIVE=0 or BASARA_NO_COUCH_FASTPATHS)";
    } else if (NetplaySession::Active() || DetClock::Enabled()) {
        mode = kTranslated;
        why = "translated (network or deterministic play keeps the game's own)";
    }
    RT_LOGF(RT_TAG_AUDIO, "ax sync: %s\n", why);
    return mode;
}

// BASARA_AX_SYNC_COMPARE=1: the native walk runs first on the live state and its result is copied
// aside; the state is put back, the translated walk runs, and its result stays. Every byte either may
// write (the three arrays and the SDA block) is compared.
using Clock = std::chrono::steady_clock;
struct CompareStats {
    Clock::time_point windowStart{};
    uint32_t frames = 0, differed = 0;
    uint64_t visits = 0, nativeNanos = 0, translatedNanos = 0;
    uint64_t totalFrames = 0, totalDiffered = 0;
    uint32_t detailsLogged = 0;
};
CompareStats g_stats;
std::vector<uint8_t> g_before, g_native;

void Compare(const Frame& f, CpuContext* ctx) {
    const struct {
        uint8_t* host;
        uint32_t guest, size;
    } ranges[] = {{f.pb, f.pbGuest, f.max * kPbSize},
                  {f.itd, f.itdGuest, f.max * kItdSize},
                  {f.vpb, f.vpbGuest, f.max * kVpbSize},
                  {f.sda, kSdaFirst, kSdaEnd - kSdaFirst}};
    size_t total = 0;
    for (const auto& r : ranges) total += r.size;
    g_before.resize(total);
    g_native.resize(total);
    size_t at = 0;
    for (const auto& r : ranges) {
        std::memcpy(g_before.data() + at, r.host, r.size);
        at += r.size;
    }
    const Clock::time_point nativeStart = Clock::now();
    Run(f, ctx->gpr[3]);
    const Clock::time_point nativeEnd = Clock::now();
    at = 0;
    for (const auto& r : ranges) {
        std::memcpy(g_native.data() + at, r.host, r.size);
        std::memcpy(r.host, g_before.data() + at, r.size);
        at += r.size;
    }
    func_80374F1C(ctx);
    const Clock::time_point translatedEnd = Clock::now();
    at = 0;
    bool differed = false;
    for (const auto& r : ranges) {
        const uint8_t* mine = g_native.data() + at;
        at += r.size;
        if (std::memcmp(r.host, mine, r.size) == 0) continue;
        differed = true;
        uint32_t first = 0;
        while (r.host[first] == mine[first]) ++first;
        if (g_stats.detailsLogged < 8) {
            ++g_stats.detailsLogged;
            RT_LOGF(RT_TAG_AUDIO, "ax sync compare: frame %llu differs at %08X: translated %02X, native %02X\n",
                    static_cast<unsigned long long>(g_stats.totalFrames), r.guest + first, r.host[first], mine[first]);
        }
    }
    ++g_stats.frames;
    ++g_stats.totalFrames;
    g_stats.visits += f.voices;
    if (differed) {
        ++g_stats.differed;
        ++g_stats.totalDiffered;
    }
    g_stats.nativeNanos += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(nativeEnd - nativeStart).count());
    g_stats.translatedNanos += static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(translatedEnd - nativeEnd).count());
    const Clock::time_point now = Clock::now();
    if (g_stats.windowStart.time_since_epoch().count() == 0) g_stats.windowStart = now;
    if (now - g_stats.windowStart < std::chrono::seconds(1)) return;
    const double perFrame = 1e-3 / g_stats.frames;
    RT_LOGF(RT_TAG_AUDIO,
            "ax sync compare: %u frames, %.1f voices a frame, %u differ: %s (%llu of %llu since start); native "
            "%.1f us, translated %.1f us a frame\n",
            g_stats.frames, static_cast<double>(g_stats.visits) / g_stats.frames, g_stats.differed,
            g_stats.differed == 0 ? "bit-identical" : "DIFFERENT", static_cast<unsigned long long>(g_stats.totalDiffered),
            static_cast<unsigned long long>(g_stats.totalFrames), g_stats.nativeNanos * perFrame,
            g_stats.translatedNanos * perFrame);
    g_stats.windowStart = now;
    g_stats.frames = g_stats.differed = 0;
    g_stats.visits = g_stats.nativeNanos = g_stats.translatedNanos = 0;
}

} // namespace
} // namespace AxSyncNative

extern "C" void AXSyncPBs_HLE_80374f1c(CpuContext* ctx) {
    using namespace AxSyncNative;
    if (g_mode == kUnset) [[unlikely]] {
        g_mode = Decide();
    }
    if (g_mode == kTranslated) {
        func_80374F1C(ctx);
        return;
    }
    Frame f;
    if (!Prepare(f)) [[unlikely]] {
        static bool s_logged = false;
        if (!s_logged) {
            s_logged = true;
            RT_LOGF(RT_TAG_AUDIO, "ax sync: a frame ran the translated walk (voice stacks or arrays not as AXInit "
                                  "builds them); logged once\n");
        }
        func_80374F1C(ctx);
        return;
    }
    if (g_mode == kCompare) {
        Compare(f, ctx);
        return;
    }
    Run(f, static_cast<uint32_t>(ctx->gpr[3]));
}

REGISTER_NATIVE_FUNCTION_AS(0x80374F1C, AXSyncPBs_HLE_80374f1c, "AXSyncPBs_HLE_80374f1c");
