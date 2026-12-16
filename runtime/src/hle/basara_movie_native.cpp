// Native Sofdec decoding: the hottest pieces of the game's MPEG-1 movie decoder, in host code. On the title
// screen (a movie behind the menu) the translated decoder was most of the game thread's time on a phone
// (perf profile of 2026-12-17, Poco X6: the IDCT 80427B0C with its column passes 13.5% of the thread, the
// coefficient decoder 804232D4 10.6%), and every third frame came out at ~30 ms.
//
// What each piece is and why the native one stores the same bytes: hle/basara_movie_kernel.h. The pieces are
// reached only through the decoder's function pointers (bctrl), so they are runtime redirects (abi_bridge.h
// SetRuntimeRedirect): the translated code's indirect calls to these addresses come here instead, without a
// retranslation. A call the native code declines (anything outside what it was shown to match: see each one)
// runs the translated function itself, which the shards still define.
//
//   804275DC  the IDCT dispatch (r3 the block, r4 the shape): DC only, one coefficient, or the AAN transform.
//
// On unless BASARA_MOVIE_NATIVE=0 (env.txt) or BASARA_NO_COUCH_FASTPATHS; network and deterministic (lockstep)
// play keep the translated code, as the other natives do until shown bit-identical on the phones.
// BASARA_MOVIE_COMPARE=1 runs both on every call (the native one on a copy), keeps the translated result and
// counts the calls where they differ. One line at start says which; one about every 30 s, while a movie plays,
// what was done natively.
//
// tools/b-movie-test builds this file with the translated functions' own bodies (from the generated shards) and
// compares memory after random calls, x86-64 and AArch64 (qemu).
#include "basara_movie_kernel.h"

#include "abi_bridge.h"
#include "det_clock.h"
#include "memory.h"
#include "netplay_session.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The translated originals (generated shards), for the calls the native code declines and for compare mode.
extern "C" void func_804275DC(CpuContext* ctx);

namespace BasaraMovieNative {

namespace K = BasaraMovieKernel;

namespace {

constexpr uint32_t kIdctEntry = 0x804275DCu;

bool g_compare = false;

struct Stats {
    uint64_t idctDc = 0, idctSingle = 0, idctFull = 0, idctDeclined = 0, idctMismatch = 0;
    int64_t windowStartNs = 0;
};
Stats g_stats;

int64_t NowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

MKW_PPC_COLD void LogWindow(int64_t now) {
    Stats& s = g_stats;
    const double seconds = (now - s.windowStartNs) * 1e-9;
    RT_LOGF(RT_TAG_HLE,
            "movie native: %.0f s: IDCT %llu DC-only, %llu one-coefficient, %llu full, %llu left to the translated "
            "code\n",
            seconds, static_cast<unsigned long long>(s.idctDc), static_cast<unsigned long long>(s.idctSingle),
            static_cast<unsigned long long>(s.idctFull), static_cast<unsigned long long>(s.idctDeclined));
    if (g_compare) {
        RT_LOGF(RT_TAG_HLE, "movie compare: IDCT %llu mismatches\n",
                static_cast<unsigned long long>(s.idctMismatch));
    }
    const int64_t start = now;
    s = Stats{};
    s.windowStartNs = start;
}

// Every 4096th call looks at the clock.
inline void Tick() {
    static uint32_t s_calls = 0;
    if ((++s_calls & 4095u) != 0) return;
    const int64_t now = NowNs();
    if (now - g_stats.windowStartNs >= 30'000'000'000ll) LogWindow(now);
}

// ---------------------------------------------------------------------------------------------------------------
// IDCT

// The coefficients each pattern's row pass reads (kernel IdctAllowedFromEntry), from the guest's table.
uint64_t g_idctAllowed[64];
bool g_idctAllowedReady = false;

MKW_PPC_COLD void LoadIdctAllowed(const uint8_t* flat) {
    for (uint32_t p = 0; p < 64; ++p) {
        g_idctAllowed[p] = K::IdctAllowedFromEntry(flat + K::kIdctPatternTable + 16u * p);
    }
    g_idctAllowedReady = true;
}

// The native IDCT of the block at `block` (host bytes of the guest's), shape `code` (r4). False: declined, the
// block untouched.
bool IdctNative(uint8_t* block, int32_t code, uint8_t* flat) {
    if (code == 0) {
        K::IdctDcOnly(block);
        ++g_stats.idctDc;
        return true;
    }
    if (code > 0) {
        if (code > 63) return false;  // past the impulse table (8062F280 + 64 * 128)
        K::IdctSingle(block, static_cast<uint32_t>(code), flat + K::kIdctImpulseTable + 128u * code);
        ++g_stats.idctSingle;
        return true;
    }
    if (code < -63) return false;  // past the pattern table (the guest would read the column table as one)
    if (!g_idctAllowedReady) LoadIdctAllowed(flat);
    if ((K::IdctNonzero(block) & ~g_idctAllowed[-code]) != 0) return false;
    K::IdctFull(block);
    ++g_stats.idctFull;
    return true;
}

void Idct(CpuContext* ctx) {
    Tick();
    const uint32_t blockAddr = ctx->gpr[3];
    if (GuestFlat::RequiresCheckedAccess() || !K::InPlainRam(blockAddr, 128u)) {
        ++g_stats.idctDeclined;
        func_804275DC(ctx);
        return;
    }
    uint8_t* const flat = MKW_FLAT_GUEST_BASE;
    uint8_t* const block = flat + blockAddr;
    const int32_t code = static_cast<int32_t>(ctx->gpr[4]);
    if (!g_compare) {
        if (!IdctNative(block, code, flat)) {
            ++g_stats.idctDeclined;
            func_804275DC(ctx);
        }
        return;
    }
    uint8_t copy[128];
    std::memcpy(copy, block, sizeof(copy));
    const bool native = IdctNative(copy, code, flat);
    func_804275DC(ctx);
    if (!native) {
        ++g_stats.idctDeclined;
    } else if (std::memcmp(copy, block, sizeof(copy)) != 0) {
        if (g_stats.idctMismatch++ < 4) {
            RT_LOGF(RT_TAG_HLE, "movie compare: IDCT shape %d at 0x%08X differs from the translated result\n",
                    code, blockAddr);
        }
    }
}

// The dispatch properties the generated table gives the translated entries: no non-volatile register guard
// (the natives touch none).
const RawDispatchRecord kRecords[] = {
    {kIdctEntry, &Idct, 0, false},
};

bool EnvIs(const char* name, const char* value) {
    const char* v = std::getenv(name);
    return v != nullptr && std::strcmp(v, value) == 0;
}

}  // namespace

void Install() {
    // Read once, at startup: the choice holds for the whole run.
    const bool compare = EnvIs("BASARA_MOVIE_COMPARE", "1");
    const bool native = !EnvIs("BASARA_MOVIE_NATIVE", "0") && std::getenv("BASARA_NO_COUCH_FASTPATHS") == nullptr;
    if (!native && !compare) {
        RT_LOGF(RT_TAG_HLE, "movie native: off (BASARA_MOVIE_NATIVE=0 or BASARA_NO_COUCH_FASTPATHS): the movie "
                            "decoder runs translated\n");
        return;
    }
    // Compare mode keeps the translated result, so it may run in network play as well.
    if (!compare && (NetplaySession::Active() || DetClock::Enabled())) {
        RT_LOGF(RT_TAG_HLE, "movie native: off (network or deterministic play keeps the game's own decoder)\n");
        return;
    }
    g_compare = compare;
    g_stats.windowStartNs = NowNs();
    // Consulted on an indirect-dispatch memo miss (a redirect never enters the memo), installed before any guest
    // code runs. Nothing calls these addresses statically (checked in the translated shards 2026-12-17).
    for (const RawDispatchRecord& record : kRecords) TranslatedFunctionRegistry::SetRuntimeRedirect(&record);
    RT_LOGF(RT_TAG_HLE, "movie native: %s (Sofdec IDCT 804275DC in host %s; BASARA_MOVIE_NATIVE=0 turns it off)\n",
            compare ? "compare (native and translated on every call, the translated result kept)" : "on",
            K::kIdctVector ? "vectors" : "code");
}

}  // namespace BasaraMovieNative
