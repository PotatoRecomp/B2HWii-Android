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
//   804232D4  a non-intra block's coefficients (r3 the decoder, r4 its block state): Huffman, run/level,
//             dequantized and prescaled into the cleared block; returns the IDCT's shape.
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
extern "C" void func_804232D4(CpuContext* ctx);

namespace BasaraMovieNative {

namespace K = BasaraMovieKernel;

namespace {

constexpr uint32_t kIdctEntry = 0x804275DCu;
constexpr uint32_t kCoefNonIntraEntry = 0x804232D4u;

bool g_compare = false;

struct Stats {
    uint64_t idctDc = 0, idctSingle = 0, idctFull = 0, idctDeclined = 0, idctMismatch = 0;
    uint64_t coef = 0, coefDeclined = 0, coefMismatch = 0;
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
            "code; non-intra blocks %llu decoded, %llu left\n",
            seconds, static_cast<unsigned long long>(s.idctDc), static_cast<unsigned long long>(s.idctSingle),
            static_cast<unsigned long long>(s.idctFull), static_cast<unsigned long long>(s.idctDeclined),
            static_cast<unsigned long long>(s.coef), static_cast<unsigned long long>(s.coefDeclined));
    if (g_compare) {
        RT_LOGF(RT_TAG_HLE, "movie compare: IDCT %llu mismatches, non-intra blocks %llu mismatches\n",
                static_cast<unsigned long long>(s.idctMismatch), static_cast<unsigned long long>(s.coefMismatch));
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

// ---------------------------------------------------------------------------------------------------------------
// Coefficient decoder

// The decoder's inputs from the context (r3) and the block state (r4), and the guest ranges it writes; false when
// the call is outside what the native decoder takes (kernel: "What the native decoder declines").
bool ReadCoefInput(uint32_t c, uint32_t s, uint8_t* flat, K::CoefGuest& g, K::CoefInput& in, uint32_t& block) {
    if (!K::InPlainRam(c + 0x980u, 0x38u) || !K::InPlainRam(s, 0x28u)) return false;
    const auto r = [&](uint32_t a) { return K::LoadU32Fast(flat + a); };
    block = r(s + 0x1Cu);
    const uint32_t quant = r(s + 0x20u);
    in.qscale = r(s + 0x24u);
    in.r0 = r(c + 0x980u);
    in.r6 = r(c + 0x984u);
    in.r7 = r(c + 0x988u);
    in.r8 = r(c + 0x98Cu);
    for (uint32_t i = 0; i < 7; ++i) in.table[i] = r(c + 0x990u + 4u * i);
    const uint32_t scan = r(c + 0x9ACu);
    const uint32_t prescale = r(c + 0x9B4u);
    if (!K::InPlainRam(block, 128u)) return false;
    g.flat = flat;
    g.writtenLo[0] = block;
    g.writtenHi[0] = uint64_t{block} + 128u;
    g.writtenLo[1] = s;
    g.writtenHi[1] = uint64_t{s} + 0x18u;
    if (g.writtenLo[0] < g.writtenHi[1] && g.writtenLo[1] < g.writtenHi[0]) return false;
    // What the guest reads again while it decodes must not be in what it writes.
    if (!g.Readable(s + 0x1Cu, 12u) || !g.Readable(c + 0x980u, 0x38u) || !g.Readable(scan, 64u) ||
        !g.Readable(quant, 64u) || !g.Readable(prescale, 128u)) {
        return false;
    }
    in.scan = flat + scan;
    in.quant = flat + quant;
    in.prescale = flat + prescale;
    return true;
}

void CommitCoef(CpuContext* ctx, uint8_t* flat, uint32_t block, const K::CoefResult& out) {
    const uint32_t c = ctx->gpr[3], s = ctx->gpr[4];
    out.Block(flat + block);
    for (uint32_t i = 0; i < 6; ++i) K::StoreU32(flat + s + 4u * i, out.field[i]);
    K::StoreU32(flat + c + 0x980u, out.r0);
    K::StoreU32(flat + c + 0x984u, out.r6);
    K::StoreU32(flat + c + 0x988u, out.r7);
    K::StoreU32(flat + c + 0x98Cu, out.r8);
    ctx->gpr[3] = out.field[5];
}

void CoefNonIntra(CpuContext* ctx) {
    Tick();
    const uint32_t c = ctx->gpr[3], s = ctx->gpr[4];
    if (GuestFlat::RequiresCheckedAccess()) {
        ++g_stats.coefDeclined;
        func_804232D4(ctx);
        return;
    }
    uint8_t* const flat = MKW_FLAT_GUEST_BASE;
    K::CoefGuest guest;
    K::CoefInput in;
    K::CoefResult out;
    uint32_t block = 0;
    const bool native = ReadCoefInput(c, s, flat, guest, in, block) && K::DecodeNonIntraBlock(guest, in, out);
    if (!g_compare) {
        if (native) {
            CommitCoef(ctx, flat, block, out);
            ++g_stats.coef;
        } else {
            ++g_stats.coefDeclined;
            func_804232D4(ctx);
        }
        return;
    }
    func_804232D4(ctx);
    if (!native) {
        ++g_stats.coefDeclined;
        return;
    }
    ++g_stats.coef;
    uint8_t expected[128];
    out.Block(expected);
    bool same = ctx->gpr[3] == out.field[5] && std::memcmp(flat + block, expected, sizeof(expected)) == 0;
    for (uint32_t i = 0; i < 6; ++i) same = same && K::LoadU32(flat + s + 4u * i) == out.field[i];
    same = same && K::LoadU32(flat + c + 0x980u) == out.r0 && K::LoadU32(flat + c + 0x984u) == out.r6 &&
           K::LoadU32(flat + c + 0x988u) == out.r7 && K::LoadU32(flat + c + 0x98Cu) == out.r8;
    if (!same && g_stats.coefMismatch++ < 4) {
        RT_LOGF(RT_TAG_HLE, "movie compare: non-intra block at 0x%08X (decoder 0x%08X) differs from the translated "
                            "result\n", block, c);
    }
}

// The dispatch properties the generated table gives the translated entries: no non-volatile register guard
// (the natives touch none).
const RawDispatchRecord kRecords[] = {
    {kIdctEntry, &Idct, 0, false},
    {kCoefNonIntraEntry, &CoefNonIntra, 0, false},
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
    RT_LOGF(RT_TAG_HLE, "movie native: %s (Sofdec IDCT 804275DC in host %s, non-intra coefficients 804232D4; "
                        "BASARA_MOVIE_NATIVE=0 turns it off)\n",
            compare ? "compare (native and translated on every call, the translated result kept)" : "on",
            K::kIdctVector ? "vectors" : "code");
}

}  // namespace BasaraMovieNative
