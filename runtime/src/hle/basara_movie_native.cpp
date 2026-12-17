// Native Sofdec decoding: the hottest pieces of the game's MPEG-1 movie decoder, in host code. On the title
// screen (a movie behind the menu) the translated decoder was most of the game thread's time on a phone
// (perf profile of 2026-12-17, Poco X6: the IDCT 80427B0C with its column passes 13.5% of the thread, the
// coefficient decoders 804232D4 10.6% and 8041C674 3.8%), and every third frame came out at ~30 ms.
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
//   8041C674  an intra block's: its DC (size, differential, predictor), then the same loop.
//
// On unless BASARA_MOVIE_NATIVE=0 (env.txt) or BASARA_NO_COUCH_FASTPATHS; network and deterministic (lockstep)
// play keep the translated code, as the other natives do until shown bit-identical on the phones.
// BASARA_MOVIE_COMPARE=1 runs both on every call (the native one first, its result noted and the memory put
// back, or on a copy), keeps the translated result and counts the calls where they differ. One line at start says which; one about every 30 s, while a movie plays,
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
extern "C" void func_8041C674(CpuContext* ctx);

namespace BasaraMovieNative {

namespace K = BasaraMovieKernel;

namespace {

constexpr uint32_t kIdctEntry = 0x804275DCu;
constexpr uint32_t kCoefNonIntraEntry = 0x804232D4u;
constexpr uint32_t kCoefIntraEntry = 0x8041C674u;

bool g_compare = false;

struct Stats {
    uint64_t idctDc = 0, idctSingle = 0, idctFull = 0, idctDeclined = 0, idctMismatch = 0;
    uint64_t coef = 0, coefDeclined = 0, coefIntra = 0, coefIntraDeclined = 0, coefMismatch = 0;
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
            "code; blocks: %llu non-intra and %llu intra decoded, %llu and %llu left\n",
            seconds, static_cast<unsigned long long>(s.idctDc), static_cast<unsigned long long>(s.idctSingle),
            static_cast<unsigned long long>(s.idctFull), static_cast<unsigned long long>(s.idctDeclined),
            static_cast<unsigned long long>(s.coef), static_cast<unsigned long long>(s.coefIntra),
            static_cast<unsigned long long>(s.coefDeclined), static_cast<unsigned long long>(s.coefIntraDeclined));
    if (g_compare) {
        RT_LOGF(RT_TAG_HLE, "movie compare: IDCT %llu mismatches, blocks %llu mismatches\n",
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

// The addresses of the last call whose ranges ReadCoefInput checked in full (one set for each decoder): the
// decoder context, its block state and the tables they point at stay the same through a movie, only the block (one
// of six), the stream position and an intra block's predictor change from call to call.
struct CoefCheckedSet {
    bool valid = false;
    uint32_t c = 0, s = 0, scan = 0, quant = 0, prescale = 0;
};
CoefCheckedSet g_coefChecked[2];

// The decoder's inputs from the context (r3) and the block state (r4), and the guest ranges it writes; false when
// the call is outside what the native decoder takes (kernel: "What the native decoder declines").
bool ReadCoefInput(bool intra, uint32_t c, uint32_t s, uint8_t* flat, K::CoefGuest& g, K::CoefInput& in,
                   uint32_t& block, uint32_t& predictorAddr) {
    const uint32_t stateBytes = intra ? 0x30u : 0x28u;
    CoefCheckedSet& checked = g_coefChecked[intra ? 1 : 0];
    const bool known = checked.valid && checked.c == c && checked.s == s;
    if (!known && (!K::InPlainRam(c + 0x980u, 0x38u) || !K::InPlainRam(s, stateBytes))) return false;
    const auto r = [&](uint32_t a) { return K::LoadU32Fast(flat + a); };
    block = r(s + 0x1Cu);
    const uint32_t quant = r(s + 0x20u);
    const uint32_t scan = r(c + 0x9ACu);
    const uint32_t prescale = r(c + 0x9B4u);
    if (!K::InPlainRam(block, 128u)) return false;
    g.flat = flat;
    g.AddWritten(block, 128u);
    if (g.Overlaps(s, 0x18u)) return false;
    g.AddWritten(s, 0x18u);
    if (intra) {
        predictorAddr = r(s + 0x28u);
        if (!K::InPlainRam(predictorAddr, 4u) || g.Overlaps(predictorAddr, 4u)) return false;
        g.AddWritten(predictorAddr, 4u);
    }
    // What the guest reads again while it decodes must not be in what it writes: the ranges themselves are plain
    // RAM (checked once for this set), and none of them under the block or the predictor (checked every call).
    const bool sameSet = known && checked.scan == scan && checked.quant == quant && checked.prescale == prescale;
    if (sameSet) {
        if (g.Overlaps(s + 0x1Cu, stateBytes - 0x1Cu) || g.Overlaps(c + 0x980u, 0x38u) || g.Overlaps(scan, 64u) ||
            g.Overlaps(quant, 64u) || g.Overlaps(prescale, 128u)) {
            return false;
        }
    } else {
        if (!g.Readable(s + 0x1Cu, stateBytes - 0x1Cu) || !g.Readable(c + 0x980u, 0x38u) ||
            !g.Readable(scan, 64u) || !g.Readable(quant, 64u) || !g.Readable(prescale, 128u)) {
            checked.valid = false;
            return false;
        }
        checked = {true, c, s, scan, quant, prescale};
    }
    in.qscale = r(s + 0x24u);
    in.r0 = r(c + 0x980u);
    in.r6 = r(c + 0x984u);
    in.r7 = r(c + 0x988u);
    in.r8 = r(c + 0x98Cu);
    for (uint32_t i = 0; i < 7; ++i) in.table[i] = r(c + 0x990u + 4u * i);
    if (intra) {
        in.dcSizeTable = r(s + 0x2Cu);
        in.dcMaskTable = r(c + 0x9B0u);
        in.predictor = r(predictorAddr);
    }
    in.block = flat + block;
    in.scan = flat + scan;
    in.quant = flat + quant;
    in.prescale = flat + prescale;
    return true;
}

// The rest of what the guest leaves, once the decoder has finished (it has stored the block itself).
void CommitCoef(bool intra, CpuContext* ctx, uint8_t* flat, uint32_t predictorAddr, const K::CoefResult& out) {
    const uint32_t c = ctx->gpr[3], s = ctx->gpr[4];
    if (intra) K::StoreU32(flat + predictorAddr, out.predictor);
    for (uint32_t i = out.fieldsWritten ? 0u : 4u; i < 6; ++i) K::StoreU32(flat + s + 4u * i, out.field[i]);
    K::StoreU32(flat + c + 0x980u, out.r0);
    K::StoreU32(flat + c + 0x984u, out.r6);
    K::StoreU32(flat + c + 0x988u, out.r7);
    K::StoreU32(flat + c + 0x98Cu, out.r8);
    ctx->gpr[3] = out.field[5];
}

template <bool Intra>
void Coef(CpuContext* ctx, void (*translated)(CpuContext*)) {
    Tick();
    const uint32_t c = ctx->gpr[3], s = ctx->gpr[4];
    uint64_t& done = Intra ? g_stats.coefIntra : g_stats.coef;
    uint64_t& declined = Intra ? g_stats.coefIntraDeclined : g_stats.coefDeclined;
    if (GuestFlat::RequiresCheckedAccess()) {
        ++declined;
        translated(ctx);
        return;
    }
    uint8_t* const flat = MKW_FLAT_GUEST_BASE;
    K::CoefGuest guest;
    K::CoefInput in;
    K::CoefResult out;
    uint32_t block = 0, predictorAddr = 0;
    if (!g_compare) {
        if (ReadCoefInput(Intra, c, s, flat, guest, in, block, predictorAddr) && K::DecodeBlock<Intra>(guest, in, out)) {
            CommitCoef(Intra, ctx, flat, predictorAddr, out);
            ++done;
        } else {
            ++declined;
            translated(ctx);  // whatever the decoder stored to the block, it stores again (kernel)
        }
        return;
    }
    // Compare mode: the native result from the memory as it is, then that memory back and the translated function.
    bool native = ReadCoefInput(Intra, c, s, flat, guest, in, block, predictorAddr);
    uint8_t before[128 + 0x18 + 16 + 4], after[sizeof(before)];
    const auto snapshot = [&](uint8_t* to) {
        std::memcpy(to, flat + block, 128);
        std::memcpy(to + 128, flat + s, 0x18);
        std::memcpy(to + 128 + 0x18, flat + c + 0x980u, 16);
        std::memcpy(to + 128 + 0x18 + 16, flat + (Intra ? predictorAddr : c + 0x980u), 4);
    };
    const auto restore = [&](const uint8_t* from) {
        std::memcpy(flat + block, from, 128);
        std::memcpy(flat + s, from + 128, 0x18);
        std::memcpy(flat + c + 0x980u, from + 128 + 0x18, 16);
        if (Intra) std::memcpy(flat + predictorAddr, from + 128 + 0x18 + 16, 4);
    };
    if (native) {
        snapshot(before);
        native = K::DecodeBlock<Intra>(guest, in, out);
        if (native) {
            CpuContext probe = *ctx;
            CommitCoef(Intra, &probe, flat, predictorAddr, out);
            snapshot(after);
        }
        restore(before);
    }
    translated(ctx);
    if (!native) {
        ++declined;
        return;
    }
    ++done;
    uint8_t now[sizeof(before)];
    snapshot(now);
    if ((ctx->gpr[3] != out.field[5] || std::memcmp(now, after, sizeof(now)) != 0) && g_stats.coefMismatch++ < 4) {
        RT_LOGF(RT_TAG_HLE, "movie compare: %s block at 0x%08X (decoder 0x%08X) differs from the translated result\n",
                Intra ? "intra" : "non-intra", block, c);
    }
}

void CoefNonIntra(CpuContext* ctx) { Coef<false>(ctx, &func_804232D4); }
void CoefIntra(CpuContext* ctx) { Coef<true>(ctx, &func_8041C674); }

// The dispatch properties the generated table gives the translated entries: no non-volatile register guard
// (the natives touch none).
const RawDispatchRecord kRecords[] = {
    {kIdctEntry, &Idct, 0, false},
    {kCoefNonIntraEntry, &CoefNonIntra, 0, false},
    {kCoefIntraEntry, &CoefIntra, 0, false},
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
    RT_LOGF(RT_TAG_HLE, "movie native: %s (Sofdec IDCT 804275DC in host %s, coefficients 804232D4 and 8041C674; "
                        "BASARA_MOVIE_NATIVE=0 turns it off)\n",
            compare ? "compare (native and translated on every call, the translated result kept)" : "on",
            K::kIdctVector ? "vectors" : "code");
}

}  // namespace BasaraMovieNative
