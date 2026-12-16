// Native skinning: the game's two hand-written paired-single skinning loops, which transform each vertex of a
// skinned model by its bone's matrix on the CPU every frame, in host vectors.
//
// In the merged PGO profile of the eight testers' phones (block counts) they are the hottest translated game code:
// func_801657C4 (positions: float x y z + a u32 bone index in, float x y z out; called from 80291AE8 and 80358D34)
// and func_8016574C (normals: three s16 through GQR6, which OSInit sets to 0x0E070E07, s16 scale 14 both ways, + a
// u16 bone index in, three s16 out; from 80358D84). A big
// battle skins many soldiers, and on the Helio G85 and P35 the game thread then needs 12-21 ms of a 16.7 ms frame.
// Translated, each vertex goes through two psq loads and two psq stores (each a GQR test, a flat-window test, a byte
// swap, NaN quieting or quantizing one value at a time) and six paired multiply-adds that pack and unpack a double
// around each one; the kernels here (basara_skinning_kernel.h) load a vertex in one vector load and one byte
// reversal, keep the matrix in four vector registers, do the three lanes in three fused multiply-adds and store in
// one go: the same operations lane for lane, so the same bytes (see that header for why, and for the NaN case).
//
// Both are static calls the translator does not inline (MKW_STATIC_TRANSLATED_CALL in the shards), so they come
// through ApplyRuntimeCallOptions (abi_bridge.h) with their arguments in the context: r3 src, r4 the matrices,
// r5 dst, r6 the count. A static call hands over only the volatile registers (r0, r1, r3-r6, f0-f2, cr), so the
// hooks read nothing else but GQR0 and GQR6, which translated code keeps in ctx->gqr (mtspr writes them there,
// the translated functions read them at entry). Each hook runs the first vertices natively and moves r3 and r5 on
// and r6 down, so the translated function does the last one or two: its registers come out exactly as the
// original's (r3, r5, r7, r8, r9, f0..f13, ctr, cr0). ctx->gpr[6] keeps the shortened count (the translated
// function never writes r6 back, and no caller reads it back: they reload r3, r5, r7, r8, r9 and cr only).
// A call the kernels do not take (too few vertices to leave the last one or two, a GQR0 other than the SDK's float
// setup, a GQR6 that is not one integer type both ways, a buffer outside plain RAM or overlapping, the flat window
// off) runs translated in full, as before.
//
// tools/b-skin-test builds the kernels with the translated functions' own bodies (from the generated shards) and
// compares memory and every register after random calls, x86-64 and AArch64 (qemu), flush-to-zero on and off.
//
// On unless BASARA_SKIN_NATIVE=0 (env.txt) or BASARA_NO_COUCH_FASTPATHS; network and deterministic (lockstep)
// play keep the translated loops, as the other natives do until shown bit-identical on the phones. One line at
// the first call says which, and one about every 30 s how many vertices were done natively.
#include "skinning.h"

#include "det_clock.h"
#include "memory.h"
#include "netplay_session.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include "basara_skinning_kernel.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// -1 until the first call decides, then 1 native, 0 translated.
std::atomic<int> g_state{-1};

struct Stats {
    std::atomic<uint64_t> positions{0}, normals{0};      // vertices done natively
    std::atomic<uint64_t> nanStops{0};                   // calls cut short at a NaN result
    std::atomic<uint64_t> calls{0}, declined{0};         // calls, and calls left whole to the translated code
    std::atomic<int64_t> lastLogNs{0};
};
Stats g_stats;

using Clock = std::chrono::steady_clock;

int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

MKW_PPC_COLD bool Decide() {
    const char* value = std::getenv("BASARA_SKIN_NATIVE");
    const char* why = nullptr;
    if (!BasaraSkinning::kHaveKernels) {
        why = "translated (this build has no FMA vector kernels)";
    } else if (value != nullptr && std::strcmp(value, "0") == 0) {
        why = "translated (BASARA_SKIN_NATIVE=0)";
    } else if (std::getenv("BASARA_NO_COUCH_FASTPATHS") != nullptr) {
        why = "translated (BASARA_NO_COUCH_FASTPATHS)";
    } else if (NetplaySession::Active() || DetClock::Enabled()) {
        why = "translated (network or deterministic play keeps the game's own)";
    } else if (GuestFlat::RequiresCheckedAccess()) {
        why = "translated (large host pages: guest memory goes through the checked path)";
    }
    const int state = why == nullptr ? 1 : 0;
    int expected = -1;
    if (g_state.compare_exchange_strong(expected, state, std::memory_order_relaxed)) {
        if (state != 0) {
            g_stats.lastLogNs.store(NowNs(), std::memory_order_relaxed);
            RT_LOGF(RT_TAG_HLE, "skinning: native (801657C4 positions and 8016574C normals in host vectors, "
                                "bit-identical; BASARA_SKIN_NATIVE=0 turns it off)\n");
        } else {
            RT_LOGF(RT_TAG_HLE, "skinning: %s\n", why);
        }
    }
    return g_state.load(std::memory_order_relaxed) > 0;
}

inline bool On() {
    const int state = g_state.load(std::memory_order_relaxed);
    return state > 0 || (state < 0 && Decide());
}

MKW_PPC_COLD void LogWindow(int64_t now, int64_t last) {
    if (!g_stats.lastLogNs.compare_exchange_strong(last, now, std::memory_order_relaxed)) return;
    const uint64_t positions = g_stats.positions.exchange(0, std::memory_order_relaxed);
    const uint64_t normals = g_stats.normals.exchange(0, std::memory_order_relaxed);
    const uint64_t nanStops = g_stats.nanStops.exchange(0, std::memory_order_relaxed);
    const uint64_t calls = g_stats.calls.exchange(0, std::memory_order_relaxed);
    const uint64_t declined = g_stats.declined.exchange(0, std::memory_order_relaxed);
    RT_LOGF(RT_TAG_HLE,
            "skinning: %.0f s: %llu position and %llu normal vertices native, %llu calls (%llu left whole to the "
            "translated loop, %llu cut short at a NaN)\n",
            (now - last) * 1e-9, static_cast<unsigned long long>(positions), static_cast<unsigned long long>(normals),
            static_cast<unsigned long long>(calls), static_cast<unsigned long long>(declined),
            static_cast<unsigned long long>(nanStops));
}

// Counts a call; every 256th looks at the clock.
inline void Note(std::atomic<uint64_t>& kind, const BasaraSkinning::Outcome& out) {
    const uint64_t calls = g_stats.calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (out.nanStop) g_stats.nanStops.fetch_add(1, std::memory_order_relaxed);
    if (out.done != 0) {
        kind.fetch_add(out.done, std::memory_order_relaxed);
    } else {
        g_stats.declined.fetch_add(1, std::memory_order_relaxed);
    }
    if ((calls & 255u) == 0) {
        const int64_t now = NowNs(), last = g_stats.lastLogNs.load(std::memory_order_relaxed);
        if (now - last >= 30'000'000'000ll) LogWindow(now, last);
    }
}

inline void Advance(CpuContext* ctx, const BasaraSkinning::Outcome& out, uint32_t srcStride, uint32_t dstStride) {
    if (out.done == 0) return;
    ctx->gpr[3] += out.done * srcStride;
    ctx->gpr[5] += out.done * dstStride;
    ctx->gpr[6] -= out.done;
}

} // namespace

void BasaraSkinning_BeforePositions(CpuContext* ctx) {
    if (!On()) return;
    BasaraSkinning::Outcome out;
    // GQR0 0: float loads and stores, unscaled (the SDK's setup, which every psq_l/psq_st ...,0,0 here assumes).
    if (ctx->gqr[0] == 0u) out = BasaraSkinning::Positions(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5], ctx->gpr[6]);
    Advance(ctx, out, 16u, 12u);
    Note(g_stats.positions, out);
}

void BasaraSkinning_BeforeNormals(CpuContext* ctx) {
    if (!On()) return;
    BasaraSkinning::Outcome out;
    // The matrix loads use GQR0's load half (float, unscaled); the vertices GQR6 both ways.
    if ((ctx->gqr[0] & 0xFFFF0000u) == 0u)
        out = BasaraSkinning::Normals(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5], ctx->gpr[6], ctx->gqr[6]);
    Advance(ctx, out, 8u, 6u);
    Note(g_stats.normals, out);
}
