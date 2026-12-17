// Basara's movie player (Sofdec) converts each decoded YUV 4:2:0 picture into a GX RGBA8 texture
// through 80407C38. The default path (80407CD4) looks every Y, U and V byte up in float tables and
// writes pixels two at a time with psq_st; translated, that was a fifth of the CPU during a movie
// and a G81 phone decoded about 22 of the 30 pictures a second. Same tables and arithmetic here, on
// host pointers (hle/basara_movie_kernel.h; NEON on AArch64, two tiles at once, the same bytes; still
// 12% of the game thread on the title screen as plain code, Poco X6 2026-12-17), and aurora hears of
// each new picture (NoteMoviePicture), so it uploads it without a digest. BASARA_MOVIE_NATIVE=0 keeps
// the plain form and the digest, BASARA_MOVIE_COMPARE=1 runs both forms and counts differences. The
// custom-table path (80408134) still runs translated.
#include "hle_stubs.h"
#include "abi_bridge.h"
#include "basara_movie_kernel.h"
#include "gx_guest_write.h"
#include "ppc_runtime.h"
#include "memory.h"
#include "runtime_log.h"

#include <dolphin/gx/GXAurora.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

// The runtime's unity batches build with -ffast-math, which may reassociate the table adds and lose the
// bit-exactness without a sound (MKW_PPC_SEMANTIC_RUNTIME_SOURCES builds this file without it).
#if defined(__FAST_MATH__)
#error "basara_movie.cpp needs -fno-fast-math -ffp-contract=off (MKW_PPC_SEMANTIC_RUNTIME_SOURCES)"
#endif

namespace {

namespace MK = BasaraMovieKernel;

constexpr uint32_t kTables = 0x806287C0u;     // 5 x 256 floats: Y, G(U), B(U), R(V), G(V)
constexpr uint32_t kSavedGqr4 = kTables + 0x1400u;
constexpr uint32_t kAlpha = 0x804A4E48u;
constexpr uint32_t kCustomTablePath = 0x80408134u;

float LoadFloat(const uint8_t* p) {
    uint32_t bits = (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

int32_t Div4(int32_t value) {
    return value / 4;  // srawi 2 + addze: rounds toward zero
}

// 0: plain, 1: vectors, 2: vectors checked against the plain form (BASARA_MOVIE_COMPARE=1). Read at the first
// picture, with whether aurora hears of each new picture (NoteMoviePicture).
int g_yuvMode = -1;
bool g_notePictures = false;
uint64_t g_yuvRows = 0, g_yuvMismatches = 0;

MKW_PPC_COLD void DecideMovieOptions() {
    const char* native = std::getenv("BASARA_MOVIE_NATIVE");
    const char* compare = std::getenv("BASARA_MOVIE_COMPARE");
    const bool off = (native != nullptr && std::strcmp(native, "0") == 0) ||
                     std::getenv("BASARA_NO_COUCH_FASTPATHS") != nullptr;
    int mode = MK::kYuvVector && !off ? 1 : 0;
    if (MK::kYuvVector && compare != nullptr && std::strcmp(compare, "1") == 0) mode = 2;
    g_yuvMode = mode;
    g_notePictures = !off;
    RT_LOGF(RT_TAG_OS, "movie: YUV to RGBA8 %s; pictures %s\n",
            mode == 0 ? "in plain code" : mode == 1 ? "in vectors" : "in vectors, checked against plain code",
            g_notePictures ? "uploaded without a digest (BASARA_MOVIE_NATIVE=0: digested as any texture)"
                           : "digested as any texture");
}

// Tells aurora the picture at dst's buffer is new (AuroraNoteMoviePicture): its upload skips the digest over the
// whole picture, which found nothing to reuse. The write is notified to the guest write tracking first, so the
// cached copy of the last picture stops matching even if the game flushes nothing.
void NoteMoviePicture(uint32_t dst) {
    if (!g_notePictures) return;
    const uint32_t out = Memory::Read32(dst + 4u);
    const int32_t height = static_cast<int32_t>(Memory::Read32(dst + 0xCu));
    const int32_t outWidth = static_cast<int32_t>(Memory::Read32(dst + 0x10u));
    if (height < 4 || outWidth < 4 || height > 1024 || outWidth > 1024) return;
    const uint32_t size = static_cast<uint32_t>(Div4(height)) * (static_cast<uint32_t>(Div4(outWidth)) * 64u);
    const void* host = nullptr;
    try {
        host = Memory::GetPointer(out, size);
    } catch (...) {
        return;
    }
    if (host == nullptr) return;
    GxGuestWrite::NotifyWrite(out, size);
    AuroraNoteMoviePicture(host, size);
}

void ConvertDefault(uint32_t src, uint32_t dst) {
    const uint32_t yPlane = Memory::Read32(src + 4u);
    const uint32_t uPlane = Memory::Read32(src + 0x14u);
    const uint32_t vPlane = Memory::Read32(src + 0x24u);
    const int32_t width = static_cast<int32_t>(Memory::Read32(src + 0x10u));
    const int32_t chromaPitch = static_cast<int32_t>(Memory::Read32(src + 0x20u));
    uint32_t out = Memory::Read32(dst + 4u);
    const int32_t height = static_cast<int32_t>(Memory::Read32(dst + 0xCu));
    const int32_t outWidth = static_cast<int32_t>(Memory::Read32(dst + 0x10u));

    if (g_yuvMode < 0) DecideMovieOptions();
    MK::YuvTables tables;
    const uint8_t* raw = Memory::GetPointer(kTables, 5 * 256 * 4);
    float* const columns[5] = {tables.y, tables.gu, tables.bu, tables.rv, tables.gv};
    for (int t = 0; t < 5; ++t) {
        for (int i = 0; i < 256; ++i) {
            columns[t][i] = LoadFloat(raw + (t * 256 + i) * 4);
        }
    }
    tables.alpha = MK::YuvQuantize(LoadFloat(Memory::GetPointer(kAlpha, 4)));

    const int32_t tiles = Div4(width);
    const int32_t tileRows = Div4(height);
    const uint32_t yStride = static_cast<uint32_t>(width) & ~3u;
    const uint32_t yStride2 = (static_cast<uint32_t>(width) << 1) & ~7u;
    const uint32_t yRowAdvance = ((static_cast<uint32_t>(width) << 2) & ~15u) - yStride;
    const uint32_t chromaNext = static_cast<uint32_t>(chromaPitch) & ~1u;
    const uint32_t chromaAdvance = (static_cast<uint32_t>(chromaPitch) << 1) & ~3u;
    const uint32_t outSkip = static_cast<uint32_t>(Div4(outWidth - width)) << 6;

    uint32_t y = yPlane;
    uint32_t u = uPlane;
    uint32_t v = vPlane;
    for (int32_t row = 0; row < tileRows; ++row) {
        if (tiles > 0) {
            const uint32_t n = static_cast<uint32_t>(tiles);
            const uint8_t* yRows[4] = {
                Memory::GetPointer(y, n * 4u),
                Memory::GetPointer(y + yStride, n * 4u),
                Memory::GetPointer(y + yStride2, n * 4u),
                Memory::GetPointer(y + yStride2 + yStride, n * 4u),
            };
            // Rows 0-1 share the first chroma row, rows 2-3 the next one.
            const uint8_t* uRows[2] = {Memory::GetPointer(u, n * 2u), Memory::GetPointer(u + chromaNext, n * 2u)};
            const uint8_t* vRows[2] = {Memory::GetPointer(v, n * 2u), Memory::GetPointer(v + chromaNext, n * 2u)};
            uint8_t* tile = Memory::GetPointer(out, n * 64u);
            MK::YuvTileRow(tables, yRows, uRows, vRows, tile, n, g_yuvMode != 0);
            if (g_yuvMode == 2) {
                static std::vector<uint8_t> s_check;
                s_check.resize(size_t{n} * 64u);
                MK::YuvTileRowScalar(tables, yRows, uRows, vRows, s_check.data(), n);
                ++g_yuvRows;
                if (std::memcmp(s_check.data(), tile, s_check.size()) != 0 && g_yuvMismatches++ < 4) {
                    RT_LOGF(RT_TAG_OS, "movie compare: YUV tile row at 0x%08X differs from the plain form "
                                       "(%llu of %llu rows so far)\n",
                            out, static_cast<unsigned long long>(g_yuvMismatches),
                            static_cast<unsigned long long>(g_yuvRows));
                }
            }
            y += n * 4u;
            out += n * 64u;
        }
        y += yRowAdvance;
        u += chromaAdvance;
        v += chromaAdvance;
        out += outSkip;
    }
}

// When the last picture was converted (steady_clock nanoseconds): save states wait while a movie plays.
std::atomic<int64_t> g_lastPictureNs{0};

} // namespace

// Save states (hle/savestate_b2h.cpp): a movie is playing when a picture was converted within the last half
// second (the player converts each of its 30 a second here; a paused or finished one stops).
bool BasaraMovie_Playing() {
    const int64_t last = g_lastPictureNs.load(std::memory_order_relaxed);
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    return last != 0 && now - last < 500000000;
}

extern "C" void BasaraMovieToRgba8_HLE_80407c38(CpuContext* ctx) {
    g_lastPictureNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch()).count(),
                          std::memory_order_relaxed);
    const uint32_t src = ctx->gpr[3];
    const uint32_t dst = ctx->gpr[4];
    const uint32_t customTables = Memory::Read32(ctx->gpr[5]);
    // Proportional HUD keeps a movie in its 4:3 shape (pillarboxed) where a full-frame picture would
    // otherwise be taken for a layer and stretched to the screen's edges: aurora knows the movie's
    // texture by its size. Only the ones that fill the screen (the disc's 512x448; its 128x96 ones
    // are small and stay in the middle with the rest of the 2D). The picture's own width as well when
    // the buffer is wider: which of the two the game gives its texture was never seen in a log.
    const uint32_t outWidth = Memory::Read32(dst + 0x10u);
    const uint32_t outHeight = Memory::Read32(dst + 0xCu);
    const uint32_t width = Memory::Read32(src + 0x10u);
    if (outWidth >= 256u && outWidth <= 1024u && outHeight <= 1024u) {
        AuroraNoteMovieFrame(outWidth, outHeight);
        if (width != outWidth && width >= 256u && width <= outWidth) {
            AuroraNoteMovieFrame(width, outHeight);
        }
    }
    if (customTables == 0u) {
        // The guest leaves its GQR4 here while it borrows the register; keep that visible.
        Memory::Write32(kSavedGqr4, ctx->gqr[4]);
        ConvertDefault(src, dst);
        NoteMoviePicture(dst);
        return;
    }

    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        RT_LOGF(RT_TAG_OS, "movie: custom YUV tables 0x%08X, converting through the guest path\n", customTables);
    }
    // Same frame as the original: the source fields at sp+0x20, the destination fields at sp+8.
    const uint32_t savedSp = ctx->gpr[1];
    const uint32_t sp = savedSp - 0x50u;
    Memory::Write32(sp, savedSp);
    static constexpr uint32_t kSrcFields[6] = {4u, 0x14u, 0x24u, 0x10u, 0x20u, 0x30u};
    for (uint32_t i = 0; i < 6; ++i) {
        Memory::Write32(sp + 0x20u + i * 4u, Memory::Read32(src + kSrcFields[i]));
    }
    for (uint32_t i = 0; i < 4; ++i) {
        Memory::Write32(sp + 8u + i * 4u, Memory::Read32(dst + 4u + i * 4u));
    }
    ctx->gpr[1] = sp;
    ctx->gpr[3] = sp + 0x20u;
    ctx->gpr[4] = sp + 8u;
    ctx->gpr[5] = customTables;
    InvokeIndirectCpu(kCustomTablePath, ctx);
    ctx->gpr[1] = savedSp;
    if (g_yuvMode < 0) DecideMovieOptions();
    NoteMoviePicture(dst);
}
PPC_NATIVE_OVERRIDE_VOID(80407C38, BasaraMovieToRgba8_HLE_80407c38, (CpuContext* ctx), (ctx));
