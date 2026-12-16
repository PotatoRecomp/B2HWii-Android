#include "isa/ppc_isa_quantized.h"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

static uint64_t checksum = 0;
static unsigned checks = 0;
static void Require(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
static void Hash(uint64_t value) { checksum = (checksum ^ value) * 1099511628211ull; }

// The reserved-encoding entry points the generic bodies end in (ppc_helpers.cpp in the runtime,
// which re-reads the GQR from the context): here they only count.
static unsigned reservedRoutes = 0;
extern "C" double PPC_PsqL(uint32_t, uint32_t, uint32_t) { ++reservedRoutes; return 0.0; }
extern "C" void PPC_PsqSt(uint32_t, double, uint32_t, uint32_t) { ++reservedRoutes; }

template <uint32_t W> static double ReferenceLoad(uint32_t type, uint32_t scale, uint32_t addr) {
    if constexpr (W == 0u) {
        switch (type) {
        case 0: return PpcLoadPairPsqFloatFastInline(addr);
        case 4: return PpcLoadPairPsqIntegerFastInline<uint8_t>(addr, scale);
        case 5: return PpcLoadPairPsqIntegerFastInline<uint16_t>(addr, scale);
        case 6: return PpcLoadPairPsqIntegerFastInline<int8_t>(addr, scale);
        case 7: return PpcLoadPairPsqIntegerFastInline<int16_t>(addr, scale);
        }
    } else {
        switch (type) {
        case 0: return PpcLoadSinglePsqFloatFastInline(addr);
        case 4: return PpcLoadSinglePsqQuantizedFastInline<uint8_t>(addr, scale);
        case 5: return PpcLoadSinglePsqQuantizedFastInline<uint16_t>(addr, scale);
        case 6: return PpcLoadSinglePsqQuantizedFastInline<int8_t>(addr, scale);
        case 7: return PpcLoadSinglePsqQuantizedFastInline<int16_t>(addr, scale);
        }
    }
    std::abort();
}
template <uint32_t W> static void ReferenceStore(uint32_t type, uint32_t scale, uint32_t addr, double value) {
    if constexpr (W == 0u) {
        switch (type) {
        case 0: PpcStorePairPsqFloatFastInline(addr, value); return;
        case 4: PpcStorePairPsqQuantizedFastInline<uint8_t>(addr, value, scale); return;
        case 5: PpcStorePairPsqQuantizedFastInline<uint16_t>(addr, value, scale); return;
        case 6: PpcStorePairPsqQuantizedFastInline<int8_t>(addr, value, scale); return;
        case 7: PpcStorePairPsqQuantizedFastInline<int16_t>(addr, value, scale); return;
        }
    } else {
        switch (type) {
        case 0: PpcStoreSinglePsqFloatFastInline(addr, value); return;
        case 4: PpcStoreSinglePsqQuantizedFastInline<uint8_t>(addr, value, scale); return;
        case 5: PpcStoreSinglePsqQuantizedFastInline<uint16_t>(addr, value, scale); return;
        case 6: PpcStoreSinglePsqQuantizedFastInline<int8_t>(addr, value, scale); return;
        case 7: PpcStoreSinglePsqQuantizedFastInline<int16_t>(addr, value, scale); return;
        }
    }
    std::abort();
}

template <uint32_t W, uint32_t I> static void Check() {
    constexpr uint32_t edges[] = {
        0, 0x80000000u, 1, 0x80000001u, 0x007FFFFFu, 0x00800000u,
        0x3F000000u, 0xBF000000u, 0x3F800000u, 0xBF800000u,
        0x437F0000u, 0x477FFF00u, 0xC7000000u, 0x7F7FFFFFu,
        0x7F800000u, 0xFF800000u, 0x7F800001u, 0x7FC01234u, 0xFFC01234u
    };
    for (uint32_t type : {0u, 4u, 5u, 6u, 7u}) for (uint32_t scale = 0; scale < 64; ++scale)
    for (unsigned n = 0; n < std::size(edges); ++n) {
        // Include ignored GQR bits and a different type/scale in the unused half.
        const uint32_t half = (scale << 8) | type | 0xC0F8u;
        const uint32_t loadGqr = (half << 16) | 0x2105u;
        const uint32_t storeGqr = half | 0x21050000u;
        const uint64_t raw = (uint64_t(edges[n]) << 32) | edges[(n + 7) % std::size(edges)];
        const double value = PpcBitCastToDoubleInline(raw);
        for (unsigned mode = 0; mode < 5; ++mode) {
            const uint32_t addr = mode == 0 ? 32u : mode == 1 ? 0xCC008000u : mode == 2 ? 0u : 0xFFFFFF00u;
            constexpr uint32_t offset = 17;
            PsqTestMemory::directStack = mode == 4;
            PsqTestMemory::bytes.fill(0xCD);
            BigEndian::Write64(PsqTestMemory::Pointer(addr), raw);
            const auto expected = PpcBitCastToU64Inline(ReferenceLoad<W>(type, scale, addr));
            PsqTestMemory::accesses = 0;
            double loaded;
            if (mode == 0) loaded = PPC_PsqLResolvedStateInline<W, I>(loadGqr, PsqTestMemory::Pointer(addr) - offset, offset, addr);
            else if (mode == 1) loaded = PPC_PsqLResolvedStateInline<W, I>(loadGqr, nullptr, offset, addr);
            else if (mode == 2) loaded = PPC_PsqLStateInline<W, I, false>(loadGqr, addr);
            else loaded = PPC_PsqLStateInline<W, I, true>(loadGqr, addr);
            Require(PpcBitCastToU64Inline(loaded) == expected, "load bits / lane order");
            Hash(expected);
            const size_t width = (type == 0 ? 4u : (type == 4 || type == 6) ? 1u : 2u) * (2u - W);
            Require(PsqTestMemory::accesses == ((mode == 0 || mode == 4) ? 0u : 1u), "load route");
            if (PsqTestMemory::accesses) Require(PsqTestMemory::address == addr && PsqTestMemory::width == width, "load slow address / width");

            PsqTestMemory::bytes.fill(0xCD);
            ReferenceStore<W>(type, scale, addr, value);
            const auto expectedBytes = PsqTestMemory::bytes;
            PsqTestMemory::bytes.fill(0xCD);
            PsqTestMemory::accesses = 0;
            if (mode == 0) PPC_PsqStResolvedStateInline<W, I>(storeGqr, PsqTestMemory::Pointer(addr) - offset, offset, addr, value);
            else if (mode == 1) PPC_PsqStResolvedStateInline<W, I>(storeGqr, nullptr, offset, addr, value);
            else if (mode == 2) PPC_PsqStStateInline<W, I, false>(storeGqr, addr, value);
            else PPC_PsqStStateInline<W, I, true>(storeGqr, addr, value);
            Require(PsqTestMemory::bytes == expectedBytes, "store bits / untouched lanes");
            Hash(PsqTestMemory::ReadHost<uint64_t>(PsqTestMemory::Pointer(addr)));
            Require(PsqTestMemory::accesses == ((mode == 0 || mode == 4) ? 0u : 1u), "store route");
            if (PsqTestMemory::accesses) Require(PsqTestMemory::address == addr && PsqTestMemory::width == width, "store slow address / width");

            // The GQR-hoisted forms the translated code calls against the cold generic bodies they
            // fall back to: same bits, same route (reserved encodings reach PPC_PsqL/PPC_PsqSt alike),
            // on the checked route here and, below, through the flat window (a plain address, and an
            // MMIO store the write policy keeps off the window).
            if (mode == 2 || mode == 3) {
                for (int route = 0; route < 3; ++route) {
                    const uint32_t at = route == 0 ? addr : route == 1 ? 32u : 0xCC008000u;
                    PsqTestMemory::checkedAccess = route == 0;
                    for (const uint32_t gqr : {loadGqr, storeGqr, loadGqr | storeGqr}) {
                        if (route != 2) {
                            PsqTestMemory::bytes.fill(0xCD);
                            BigEndian::Write64(PsqTestMemory::Pointer(at), raw);
                            reservedRoutes = 0;
                            PsqTestMemory::accesses = 0;
                            const auto generic = PpcBitCastToU64Inline(PPC_PsqLGeneric<W, I>(gqr, at));
                            const unsigned genericRoute = PsqTestMemory::accesses + 16u * reservedRoutes;
                            reservedRoutes = 0;
                            PsqTestMemory::accesses = 0;
                            Require(PpcBitCastToU64Inline(PPC_PsqLGqrInline<W, I>(gqr, at)) == generic, "hoisted load bits");
                            Require(PsqTestMemory::accesses + 16u * reservedRoutes == genericRoute, "hoisted load route");
                            Hash(generic);
                        }

                        PsqTestMemory::bytes.fill(0xCD);
                        reservedRoutes = 0;
                        PsqTestMemory::accesses = 0;
                        PPC_PsqStGeneric<W, I>(gqr, at, value);
                        const auto genericBytes = PsqTestMemory::bytes;
                        const unsigned genericStoreRoute = PsqTestMemory::accesses + 16u * reservedRoutes;
                        PsqTestMemory::bytes.fill(0xCD);
                        reservedRoutes = 0;
                        PsqTestMemory::accesses = 0;
                        PPC_PsqStGqrInline<W, I>(gqr, at, value);
                        Require(PsqTestMemory::bytes == genericBytes, "hoisted store bits");
                        Require(PsqTestMemory::accesses + 16u * reservedRoutes == genericStoreRoute, "hoisted store route");
                    }
                }
                PsqTestMemory::checkedAccess = true;

                // The stack-form store (the GQR from the context) against its generic body, through
                // the checked stack accessors and directly.
                for (const bool direct : {false, true}) {
                    PsqTestMemory::directStack = direct;
                    for (const uint32_t gqr : {loadGqr, storeGqr, loadGqr | storeGqr}) {
                        CpuContext stackCtx{};
                        stackCtx.gqr[I] = gqr;
                        PsqTestMemory::bytes.fill(0xCD);
                        reservedRoutes = 0;
                        PsqTestMemory::accesses = 0;
                        PPC_PsqStStackGeneric<W, I>(gqr, addr, value);
                        const auto genericBytes = PsqTestMemory::bytes;
                        const unsigned genericRoute = PsqTestMemory::accesses + 16u * reservedRoutes;
                        PsqTestMemory::bytes.fill(0xCD);
                        reservedRoutes = 0;
                        PsqTestMemory::accesses = 0;
                        PPC_PsqStStackInline<W, I>(&stackCtx, addr, value);
                        Require(PsqTestMemory::bytes == genericBytes, "stack store bits");
                        Require(PsqTestMemory::accesses + 16u * reservedRoutes == genericRoute, "stack store route");
                    }
                }
                PsqTestMemory::directStack = false;
            }
        }
    }
}

// The lane rules the float psq paths apply, against the per-lane forms they replace on AArch64:
// the SWAR word forms against PpcLoadPsqFloatBitsInline / PpcStorePsqFloatBitsInline (both lanes,
// with differing partners so a carry between lanes would show), and psq_st w=1's word against the
// FCVT widening plus FTZ narrowing it replaces, under the host's flush-to-zero mode both off and on
// (FPCR.FZ / MXCSR FTZ+DAZ: the widening's input flush). PSQ_TEST_EXHAUSTIVE=1 walks all 2^32
// lane values; the default walks every exponent and sign with the low and high 4096 fractions of
// each, plus a stride of the rest.
static uint32_t Partner(uint32_t v) { return (v * 0x9E3779B1u) ^ (v >> 7); }
static void CheckLaneValue(uint32_t v) {
    const uint32_t w = Partner(v);
    Require(PpcLoadPsqFloatLanesSwarInline<uint32_t>(v) == PpcLoadPsqFloatBitsInline(v), "swar load lane");
    Require(PpcStorePsqFloatLanesSwarInline<uint32_t>(v) == PpcStorePsqFloatBitsInline(v), "swar store lane");
    const uint64_t pair = (uint64_t(v) << 32) | w;
    Require(PpcLoadPsqFloatLanesSwarInline<uint64_t>(pair) ==
                ((uint64_t(PpcLoadPsqFloatBitsInline(v)) << 32) | PpcLoadPsqFloatBitsInline(w)), "swar load pair");
    Require(PpcStorePsqFloatLanesSwarInline<uint64_t>(pair) ==
                ((uint64_t(PpcStorePsqFloatBitsInline(v)) << 32) | PpcStorePsqFloatBitsInline(w)), "swar store pair");
    Require(PpcLoadPairPsqFloatBitsPackedInline(pair) ==
                ((uint64_t(PpcLoadPsqFloatBitsInline(v)) << 32) | PpcLoadPsqFloatBitsInline(w)), "packed load pair");
    Require(PpcStorePairPsqFloatBitsPackedInline(pair) ==
                ((uint64_t(PpcStorePsqFloatBitsInline(v)) << 32) | PpcStorePsqFloatBitsInline(w)), "packed store pair");
    // ps0 is the high word of the packed double.
    const double packed = PpcBitCastToDoubleInline(pair);
    const uint32_t reference = PpcConvertToSingleFTZInline(
        PpcBitCastToU64Inline(static_cast<double>(PpcBitCastToFloatInline(v))));
    Require(PpcStoreSinglePsqFloatBitsInline(packed) == reference, "single store word");
    Require(reference == PpcStorePsqFloatBitsInline(v), "single store word is the lane rule");
}

static void CheckLaneRules() {
    const char* env = std::getenv("PSQ_TEST_EXHAUSTIVE");
    const bool exhaustive = env != nullptr && *env == '1';
    const auto saved = MkwGetHostFpControl();
    for (const bool flush : {false, true}) {
        MkwSetHostFpControl(flush ? (saved | kMkwFpControlFlushToZeroBits) : (saved & ~kMkwFpControlFlushToZeroBits));
        if (exhaustive) {
            uint32_t v = 0;
            do { CheckLaneValue(v); } while (++v != 0);
        } else {
            for (uint32_t signExp = 0; signExp < 512; ++signExp)
                for (uint32_t f = 0; f < 4096; ++f) {
                    CheckLaneValue((signExp << 23) | f);
                    CheckLaneValue((signExp << 23) | (0x7FFFFFu - f));
                }
            for (uint64_t v = 0; v <= 0xFFFFFFFFull; v += 65521u) CheckLaneValue(static_cast<uint32_t>(v));
        }
    }
    MkwRestoreHostMxcsr(saved);
}

// The merged MMIO-window test in PpcTryGetPsqWritableHostInline against the two
// FlatWriteNeedsPolicy endpoint tests it replaces, around both window edges and the wrap.
static void CheckWritableWindow() {
    PsqTestMemory::checkedAccess = false;
    const auto policy = [](uint32_t a) { return (a & 0xFE000000u) == 0xCC000000u; };
    for (const uint32_t center : {0xCC000000u, 0xCE000000u, 0x00000000u, 0xFFFFFFF8u}) {
        for (uint32_t d = 0; d < 64; ++d) {
            const uint32_t addr = center - 32u + d;
            const bool refused = addr > UINT32_MAX - 7u || policy(addr) || policy(addr + 7u);
            Require((PpcTryGetPsqWritableHostInline(addr) == nullptr) == refused, "write window");
        }
    }
    PsqTestMemory::checkedAccess = true;
}

// The stack forms through the flat window (no checked access) against the same entry points on the
// checked stack accessors: the same bits and bytes, and no Memory::* access, for every type, at a
// low address the shim's flat base covers. Without checked access the shim's stack accessors are
// not direct (they record an access), so equal routes mean every stack form took the flat window.
template <uint32_t W, uint32_t I> static void CheckFlatStack() {
    constexpr uint32_t edges[] = {0, 0x80000000u, 1, 0x807FFFFFu, 0x3F800000u, 0xBF000000u,
                                  0x7F800000u, 0x7F800001u, 0xFFC01234u, 0x477FFF00u, 0xC7000000u};
    constexpr uint32_t addr = 40;
    for (uint32_t type : {0u, 4u, 5u, 6u, 7u}) for (uint32_t scale : {0u, 3u, 61u})
    for (unsigned n = 0; n < std::size(edges); ++n) {
        const uint64_t raw = (uint64_t(edges[n]) << 32) | edges[(n + 3) % std::size(edges)];
        const double value = PpcBitCastToDoubleInline(raw);
        const uint32_t gqr = (((scale << 8) | type) << 16) | (scale << 8) | type;
        CpuContext stackCtx{};
        stackCtx.gqr[I] = gqr;
        uint64_t loads[2][2];
        std::array<uint8_t, 512> stores[2][2];
        unsigned routes[2];
        for (int flat = 0; flat < 2; ++flat) {
            PsqTestMemory::checkedAccess = flat == 0;
            PsqTestMemory::directStack = flat == 0;
            PsqTestMemory::accesses = 0;
            reservedRoutes = 0;
            PsqTestMemory::bytes.fill(0xCD);
            BigEndian::Write64(PsqTestMemory::Pointer(addr), raw);
            loads[flat][0] = PpcBitCastToU64Inline(PPC_PsqLStackInline<W, I>(&stackCtx, addr));
            loads[flat][1] = PpcBitCastToU64Inline(PPC_PsqLStateInline<W, I, true>(gqr, addr));
            PsqTestMemory::bytes.fill(0xCD);
            PPC_PsqStStackInline<W, I>(&stackCtx, addr, value);
            stores[flat][0] = PsqTestMemory::bytes;
            PsqTestMemory::bytes.fill(0xCD);
            PPC_PsqStStateInline<W, I, true>(gqr, addr, value);
            stores[flat][1] = PsqTestMemory::bytes;
            routes[flat] = PsqTestMemory::accesses + 16u * reservedRoutes;
        }
        Require(loads[1][0] == loads[0][0] && loads[1][1] == loads[0][1], "flat stack load bits");
        Require(stores[1][0] == stores[0][0] && stores[1][1] == stores[0][1], "flat stack store bits");
        Require(routes[1] == routes[0], "flat stack route");
    }
    PsqTestMemory::checkedAccess = true;
    PsqTestMemory::directStack = false;
}

int main(int argc, char** argv) {
    try {
        if (argc > 1) {
            std::signal(SIGABRT, [](int) { std::_Exit(86); });
            const uint32_t type = static_cast<uint32_t>(std::stoul(argv[2]));
            const bool single = std::string(argv[3]) == "1";
            uint8_t* host = std::string(argv[4]) == "resolved" ? PsqTestMemory::bytes.data() : nullptr;
            if (std::string(argv[1]) == "load") {
                if (single) PPC_PsqLResolvedStateInline<1, 7>(type << 16, host, 0, 0);
                else PPC_PsqLResolvedStateInline<0, 7>(type << 16, host, 0, 0);
            } else {
                if (single) PPC_PsqStResolvedStateInline<1, 7>(type, host, 0, 0, 0);
                else PPC_PsqStResolvedStateInline<0, 7>(type, host, 0, 0, 0);
            }
            return 0;
        }
        const auto saved = MkwGetHostFpControl();
        CpuContext ctx{};
        for (uint32_t ni : {0u, 4u}) for (uint32_t rounding = 0; rounding < 4; ++rounding) {
            ctx.fpscr = ni;
            CpuContextScope scope(&ctx);
#if defined(__x86_64__)
            MkwSetHostFpControl((MkwGetHostFpControl() & ~(3u << 13)) | (rounding << 13));
#endif
            Check<0, 0>(); Check<1, 0>(); Check<0, 7>(); Check<1, 7>(); Check<0, 6>(); Check<1, 6>();
            Check<0, 2>(); Check<1, 2>(); Check<0, 3>(); Check<1, 3>();
        }
        MkwRestoreHostMxcsr(saved);
        // Not hashed, so the checksum above stays comparable with builds that lack these checks.
        CheckLaneRules();
        CheckWritableWindow();
        CheckFlatStack<0, 0>(); CheckFlatStack<1, 0>(); CheckFlatStack<0, 2>(); CheckFlatStack<1, 2>();
        CheckFlatStack<0, 7>(); CheckFlatStack<1, 7>();
        std::cout << "passed " << checks << " checks, checksum " << std::hex << checksum << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
