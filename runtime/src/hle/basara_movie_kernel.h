#pragma once
// The native loops behind hle/basara_movie_native.cpp: pieces of the game's Sofdec (MPEG-1) video decoder, done on
// host pointers with the very integer arithmetic the translated code does, so every byte they store is the
// translated code's. Kept apart from the hook so tools/b-movie-test can build them against a stand-in guest memory
// and run them side by side with the translated functions' own bodies.
//
// The decoder, per macroblock (80411A90 non-intra, 804115E8 intra; both reached through a table at 804A6F88):
//   - a block's DCT coefficients: 804232D4 (non-intra) or 8041C674 (intra; 8041FCB4 the third of the table at
//     804A7178), through the context's pointers at +0xD3C..+0xD40. Huffman (MPEG-1 table B.14) with a 256-way jump
//     table on the next eight bits, run/level, dequantized ((2*level+1)*qscale*W >> 4, then (x-1)|1, the sign) and
//     multiplied by the IDCT's prescale (+0x400 >> 11) into a cleared s16[64]; returns the IDCT's shape;
//   - the inverse DCT in place: 804275DC (the context's +0xC84), see below;
//   - the motion compensation and the add of the residual to the picture (8041A0C8 and friends).
//
// IDCT (804275DC, r3 the block, r4 what the coefficient decoder returned):
//   - r4 == 0: only the DC: every coefficient becomes (c0 + 32) >> 6, rounded half away from zero (80427970);
//   - r4 > 0: one coefficient at position r4: the block becomes the precomputed impulse response at 8062F280 +
//     r4 * 128 (64 s16, built by 804275F0 at start, stored back to front) times it, + 0x400 >> 11 on its magnitude
//     (80427A24);
//   - r4 < 0: the AAN IDCT (80427B0C) for the pattern -r4, the natural position of the last coefficient in the
//     zigzag scan. Its entry at 804A71B0 + 16 * pattern gives the rows to transform (byte 1) and for each the last
//     column that may hold a coefficient (bytes 2..); a row pass then picks, per row, one of 16 even-part shortcuts
//     by which of c0 c2 c4 c6 are zero and skips the odd part when c1 c3 c5 c7 are, and leaves a row whose
//     coefficients are all zero unwritten; a column pass is chosen from 804A75B0 by which rows came out zero
//     (80428C28 the full one, 80428B7C without odd rows, others skipping rows). Every shortcut is the full
//     transform with the skipped coefficients taken as zero: the whole transform is 32-bit adds, subtracts,
//     multiplies by constants and left shifts, which wrap alike in any order, up to the one rounding shift at the
//     end of each pass ((x + 0x8000) >> 16 for rows, (x + 0x200000) >> 22 for columns) and the store of its low 16
//     bits. So the full transform here gives the same bytes whenever every coefficient the pattern does not let
//     the guest read is zero, which IdctAllowed() checks (it always is: the coefficient decoder clears the block
//     and stores along the zigzag up to the last); a block where it is not goes to the translated code.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace BasaraMovieKernel {

// MEM1 (24 MiB) and MEM2 (64 MiB) through the cached window. 64-bit arithmetic, so a range wrapping past
// 0xFFFFFFFF fails.
inline bool InPlainRam(uint32_t addr, uint64_t length) {
    const uint64_t start = addr, end = start + length;
    return (start >= 0x80000000ull && end <= 0x81800000ull) || (start >= 0x90000000ull && end <= 0x94000000ull);
}

inline int32_t LoadS16(const uint8_t* p) { return static_cast<int16_t>(static_cast<uint16_t>((p[0] << 8) | p[1])); }
inline void StoreU16(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}
inline uint32_t LoadU32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

// ---------------------------------------------------------------------------------------------------------------
// IDCT

inline constexpr uint32_t kIdctPatternTable = 0x804A71B0u;  // 64 x 16 bytes
inline constexpr uint32_t kIdctImpulseTable = 0x8062F280u;  // 64 x 64 s16
inline constexpr uint32_t kIdctK1 = 0x00016A0Au;            // sqrt(2), 16.16
inline constexpr uint32_t kIdctK2 = 0xFFFF3C11u;
inline constexpr uint32_t kIdctK3 = 0xFFFEEAE8u;
inline constexpr uint32_t kIdctK4 = 0x00029CF6u;

// Bit 8*row+col for each coefficient the pattern's row pass reads (rows below byte 1, columns up to that row's
// byte, all eight above 7), from the pattern's 16 bytes.
inline uint64_t IdctAllowedFromEntry(const uint8_t* entry) {
    const int rows = static_cast<int8_t>(entry[1]);
    uint64_t allowed = 0;
    for (int r = 0; r < rows && r < 8; ++r) {
        const uint32_t op = entry[2 + r];
        const int last = op > 7u ? 7 : static_cast<int>(op);
        allowed |= ((uint64_t{2} << last) - 1u) << (8 * r);
    }
    return allowed;
}

// One pass over eight values (a row, or a column of the row pass's results), exactly as 80427DE4 + 80428134
// (rows, Round 0x8000, Shift 16) and 80428C28 (columns, 0x200000, 22) compute it, mod 2^32.
template <uint32_t Round, int Shift>
inline void IdctLine(uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4, uint32_t c5, uint32_t c6,
                     uint32_t c7, int16_t* out, size_t stride) {
    const uint32_t t10 = (c0 + c4) << 16;
    const uint32_t t11 = (c4 - c0) << 16;
    const uint32_t t13 = (c2 + c6) << 16;
    const uint32_t t12 = (c6 - c2) * kIdctK1 + t13;
    const uint32_t e0 = t10 + t13, e3 = t10 - t13, e1 = 0u - (t11 + t12), e2 = t12 - t11;
    const uint32_t b0 = ((c3 + c5) + (c1 + c7)) << 16;
    const uint32_t z5 = ((c5 - c3) + (c7 - c1)) * kIdctK2;
    const uint32_t t1 = z5 + (c7 - c1) * kIdctK3 - b0;
    const uint32_t t2 = ((c1 + c7) - (c3 + c5)) * kIdctK1 - t1;
    const uint32_t t3 = z5 + (c5 - c3) * kIdctK4 - t2;
    const auto o = [](uint32_t v) { return static_cast<int16_t>(static_cast<int32_t>(v + Round) >> Shift); };
    out[0 * stride] = o(e0 + b0);
    out[1 * stride] = o(e1 + t1);
    out[2 * stride] = o(e2 + t2);
    out[3 * stride] = o(e3 + t3);
    out[4 * stride] = o(e3 - t3);
    out[5 * stride] = o(e2 - t2);
    out[6 * stride] = o(e1 - t1);
    out[7 * stride] = o(e0 - b0);
}

// Bit 8*row+col set for each nonzero coefficient of the big-endian block.
inline uint64_t IdctNonzero(const uint8_t* block) {
#if defined(__aarch64__)
    static const uint8_t kBit[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x8_t bit = vld1_u8(kBit);
    uint64_t mask = 0;
    for (int r = 0; r < 8; ++r) {
        const uint16x8_t v = vreinterpretq_u16_u8(vld1q_u8(block + 16 * r));  // byte order is no matter here
        const uint8x8_t nz = vmovn_u16(vtstq_u16(v, v));                      // 0xFF per nonzero coefficient
        mask |= uint64_t{vaddv_u8(vand_u8(nz, bit))} << (8 * r);
    }
    return mask;
#else
    uint64_t mask = 0;
    for (int i = 0; i < 64; ++i) {
        if ((block[2 * i] | block[2 * i + 1]) != 0) mask |= uint64_t{1} << i;
    }
    return mask;
#endif
}

// r4 == 0 (80427970): every coefficient (c0 + 32) >> 6 on its magnitude, the sign put back.
inline void IdctDcOnly(uint8_t* block) {
    const int32_t c0 = LoadS16(block);
    const uint32_t v = c0 < 0 ? 0u - ((0u - static_cast<uint32_t>(c0) + 0x20u) >> 6)
                              : (static_cast<uint32_t>(c0) + 0x20u) >> 6;
    uint8_t bytes[2];
    StoreU16(bytes, v);
    for (int i = 0; i < 64; ++i) std::memcpy(block + 2 * i, bytes, 2);
}

// r4 = position > 0 (80427A24): block[63 - k] = impulse[k] * c, + 0x400 >> 11 on the magnitude of the 32-bit
// product (mullw., then srwi), the sign put back. impulse: the 64 big-endian s16 at 8062F280 + position * 128.
inline void IdctSingle(uint8_t* block, uint32_t position, const uint8_t* impulse) {
    const uint32_t c = static_cast<uint32_t>(LoadS16(block + 2 * position));
    for (int k = 0; k < 64; ++k) {
        const uint32_t product = static_cast<uint32_t>(LoadS16(impulse + 2 * k)) * c;
        const uint32_t v = static_cast<int32_t>(product) < 0 ? 0u - ((0x400u - product) >> 11)
                                                              : (product + 0x400u) >> 11;
        StoreU16(block + 2 * (63 - k), v);
    }
}

// The full transform of a big-endian block in place, scalar.
inline void IdctFullScalar(uint8_t* block) {
    int16_t rows[64];
    for (int r = 0; r < 8; ++r) {
        const uint8_t* p = block + 16 * r;
        IdctLine<0x8000u, 16>(LoadS16(p), LoadS16(p + 2), LoadS16(p + 4), LoadS16(p + 6), LoadS16(p + 8),
                              LoadS16(p + 10), LoadS16(p + 12), LoadS16(p + 14), rows + 8 * r, 1);
    }
    int16_t out[64];
    for (int c = 0; c < 8; ++c) {
        const int16_t* q = rows + c;
        IdctLine<0x200000u, 22>(static_cast<uint32_t>(int32_t{q[0]}), static_cast<uint32_t>(int32_t{q[8]}),
                                static_cast<uint32_t>(int32_t{q[16]}), static_cast<uint32_t>(int32_t{q[24]}),
                                static_cast<uint32_t>(int32_t{q[32]}), static_cast<uint32_t>(int32_t{q[40]}),
                                static_cast<uint32_t>(int32_t{q[48]}), static_cast<uint32_t>(int32_t{q[56]}),
                                out + c, 8);
    }
    for (int i = 0; i < 64; ++i) StoreU16(block + 2 * i, static_cast<uint16_t>(out[i]));
}

#if defined(__aarch64__)
inline constexpr bool kIdctVector = true;

// The same pass on eight lanes at once: lane j of v[k] is coefficient k of line j. 32-bit lanes (two halves), so
// the adds, multiplies and shifts wrap as the guest's do; the result's low 16 bits per lane (sth).
template <int32_t Round, int Shift>
inline void IdctLines8(const int16x8_t v[8], int16x8_t out[8]) {
    int32x4_t lo[8], hi[8];
    for (int k = 0; k < 8; ++k) {
        lo[k] = vmovl_s16(vget_low_s16(v[k]));
        hi[k] = vmovl_high_s16(v[k]);
    }
    int16x4_t res[2][8];
    for (int h = 0; h < 2; ++h) {
        const int32x4_t* c = h == 0 ? lo : hi;
        const int32x4_t t10 = vshlq_n_s32(vaddq_s32(c[0], c[4]), 16);
        const int32x4_t t11 = vshlq_n_s32(vsubq_s32(c[4], c[0]), 16);
        const int32x4_t t13 = vshlq_n_s32(vaddq_s32(c[2], c[6]), 16);
        const int32x4_t t12 = vaddq_s32(vmulq_n_s32(vsubq_s32(c[6], c[2]), static_cast<int32_t>(kIdctK1)), t13);
        const int32x4_t e0 = vaddq_s32(t10, t13), e3 = vsubq_s32(t10, t13);
        const int32x4_t e1 = vnegq_s32(vaddq_s32(t11, t12)), e2 = vsubq_s32(t12, t11);
        const int32x4_t s35 = vaddq_s32(c[3], c[5]), s17 = vaddq_s32(c[1], c[7]);
        const int32x4_t d53 = vsubq_s32(c[5], c[3]), d71 = vsubq_s32(c[7], c[1]);
        const int32x4_t b0 = vshlq_n_s32(vaddq_s32(s35, s17), 16);
        const int32x4_t z5 = vmulq_n_s32(vaddq_s32(d53, d71), static_cast<int32_t>(kIdctK2));
        const int32x4_t t1 = vsubq_s32(vaddq_s32(z5, vmulq_n_s32(d71, static_cast<int32_t>(kIdctK3))), b0);
        const int32x4_t t2 = vsubq_s32(vmulq_n_s32(vsubq_s32(s17, s35), static_cast<int32_t>(kIdctK1)), t1);
        const int32x4_t t3 = vsubq_s32(vaddq_s32(z5, vmulq_n_s32(d53, static_cast<int32_t>(kIdctK4))), t2);
        const int32x4_t round = vdupq_n_s32(Round);
        const auto o = [&](int32x4_t x) { return vmovn_s32(vshrq_n_s32(vaddq_s32(x, round), Shift)); };
        res[h][0] = o(vaddq_s32(e0, b0));
        res[h][1] = o(vaddq_s32(e1, t1));
        res[h][2] = o(vaddq_s32(e2, t2));
        res[h][3] = o(vaddq_s32(e3, t3));
        res[h][4] = o(vsubq_s32(e3, t3));
        res[h][5] = o(vsubq_s32(e2, t2));
        res[h][6] = o(vsubq_s32(e1, t1));
        res[h][7] = o(vsubq_s32(e0, b0));
    }
    for (int k = 0; k < 8; ++k) out[k] = vcombine_s16(res[0][k], res[1][k]);
}

inline void Transpose8x8(int16x8_t a[8]) {
    const int16x8_t b0 = vtrn1q_s16(a[0], a[1]), b1 = vtrn2q_s16(a[0], a[1]);
    const int16x8_t b2 = vtrn1q_s16(a[2], a[3]), b3 = vtrn2q_s16(a[2], a[3]);
    const int16x8_t b4 = vtrn1q_s16(a[4], a[5]), b5 = vtrn2q_s16(a[4], a[5]);
    const int16x8_t b6 = vtrn1q_s16(a[6], a[7]), b7 = vtrn2q_s16(a[6], a[7]);
    const auto s32 = [](int16x8_t x) { return vreinterpretq_s32_s16(x); };
    const int32x4_t c0 = vtrn1q_s32(s32(b0), s32(b2)), c2 = vtrn2q_s32(s32(b0), s32(b2));
    const int32x4_t c1 = vtrn1q_s32(s32(b1), s32(b3)), c3 = vtrn2q_s32(s32(b1), s32(b3));
    const int32x4_t c4 = vtrn1q_s32(s32(b4), s32(b6)), c6 = vtrn2q_s32(s32(b4), s32(b6));
    const int32x4_t c5 = vtrn1q_s32(s32(b5), s32(b7)), c7 = vtrn2q_s32(s32(b5), s32(b7));
    const auto s64 = [](int32x4_t x) { return vreinterpretq_s64_s32(x); };
    const auto s16 = [](int64x2_t x) { return vreinterpretq_s16_s64(x); };
    a[0] = s16(vtrn1q_s64(s64(c0), s64(c4)));
    a[4] = s16(vtrn2q_s64(s64(c0), s64(c4)));
    a[1] = s16(vtrn1q_s64(s64(c1), s64(c5)));
    a[5] = s16(vtrn2q_s64(s64(c1), s64(c5)));
    a[2] = s16(vtrn1q_s64(s64(c2), s64(c6)));
    a[6] = s16(vtrn2q_s64(s64(c2), s64(c6)));
    a[3] = s16(vtrn1q_s64(s64(c3), s64(c7)));
    a[7] = s16(vtrn2q_s64(s64(c3), s64(c7)));
}

// The full transform in place: rows through a transpose (lane j = row j), back, then the columns on the rows as
// they are (lane j = column j).
inline void IdctFullVector(uint8_t* block) {
    int16x8_t m[8];
    for (int r = 0; r < 8; ++r) m[r] = vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(block + 16 * r)));
    Transpose8x8(m);
    int16x8_t rows[8];
    IdctLines8<0x8000, 16>(m, rows);
    Transpose8x8(rows);
    int16x8_t out[8];
    IdctLines8<0x200000, 22>(rows, out);
    for (int r = 0; r < 8; ++r) vst1q_u8(block + 16 * r, vrev16q_u8(vreinterpretq_u8_s16(out[r])));
}
#else
inline constexpr bool kIdctVector = false;
#endif

inline void IdctFull(uint8_t* block) {
#if defined(__aarch64__)
    IdctFullVector(block);
#else
    IdctFullScalar(block);
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// YUV 4:2:0 to a GX RGBA8 texture (hle/basara_movie.cpp, 80407C38's default path 80407CD4)
//
// Every Y, U and V byte is looked up in a float table (5 x 256 at 806287C0: Y, G(U), B(U), R(V), G(V)), and
//   R = Q(Y[y] + RV[v]),  G = Q(Y[y] + (GV[v] + GU[u])),  B = Q(Y[y] + BU[u]),  A = the alpha constant,
// Q being psq_st through a u8 GQR: clamp to 0..255, then truncate. A 4x4 tile is 64 bytes: A R pairs for its 16
// pixels row by row, then G B pairs. The vector form does the same single-precision adds lane for lane (an IEEE
// add rounds alike in a vector lane and a scalar register, and under the same FPCR flush mode), the clamp with
// FMAX/FMIN and the truncation with FCVTZU, as the scalar form compiles to; a NaN (no table holds one) comes out
// 0 in both.

struct YuvTables {
    float y[256], gu[256], bu[256], rv[256], gv[256];
    uint8_t alpha = 0;
};

inline uint8_t YuvQuantize(float value) {
    return static_cast<uint8_t>(std::clamp(value, 0.0f, 255.0f));
}

// One row of tiles: the four luma rows, the two chroma rows they share (rows 0-1 the first, 2-3 the second), n
// tiles out.
inline void YuvTileRowScalar(const YuvTables& t, const uint8_t* const yRows[4], const uint8_t* const uRows[2],
                             const uint8_t* const vRows[2], uint8_t* tiles, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i, tiles += 64) {
        uint8_t* ar = tiles;
        uint8_t* gb = tiles + 32;
        for (int r = 0; r < 4; ++r) {
            const uint8_t* yb = yRows[r] + i * 4u;
            const uint8_t* ub = uRows[r >> 1] + i * 2u;
            const uint8_t* vb = vRows[r >> 1] + i * 2u;
            for (int k = 0; k < 4; ++k) {
                const float luma = t.y[yb[k]];
                const uint8_t cu = ub[k >> 1];
                const uint8_t cv = vb[k >> 1];
                const int o = r * 8 + k * 2;
                ar[o] = t.alpha;
                ar[o + 1] = YuvQuantize(luma + t.rv[cv]);
                gb[o] = YuvQuantize(luma + (t.gv[cv] + t.gu[cu]));
                gb[o + 1] = YuvQuantize(luma + t.bu[cu]);
            }
        }
    }
}

#if defined(__aarch64__)
inline constexpr bool kYuvVector = true;

inline uint32x4_t YuvQuantize4(float32x4_t v) {
    return vcvtq_u32_f32(vminq_f32(vmaxq_f32(v, vdupq_n_f32(0.0f)), vdupq_n_f32(255.0f)));
}
inline uint8x8_t YuvNarrow8(uint32x4_t lo, uint32x4_t hi) {
    return vmovn_u16(vcombine_u16(vmovn_u32(lo), vmovn_u32(hi)));
}
inline float32x4_t YuvGather4(const float* table, const uint8_t* idx) {
    float32x4_t v = vdupq_n_f32(0.0f);
    v = vld1q_lane_f32(table + idx[0], v, 0);
    v = vld1q_lane_f32(table + idx[1], v, 1);
    v = vld1q_lane_f32(table + idx[2], v, 2);
    v = vld1q_lane_f32(table + idx[3], v, 3);
    return v;
}

// Two tiles (eight pixels a row) at once; a last odd tile through the scalar form.
inline void YuvTileRowVector(const YuvTables& t, const uint8_t* const yRows[4], const uint8_t* const uRows[2],
                             const uint8_t* const vRows[2], uint8_t* tiles, uint32_t n) {
    const uint8x8_t alpha = vdup_n_u8(t.alpha);
    const uint32_t pairs = n / 2;
    for (uint32_t p = 0; p < pairs; ++p) {
        uint8_t* tile0 = tiles + 128u * p;
        uint8_t* tile1 = tile0 + 64;
        for (int half = 0; half < 2; ++half) {
            const uint8_t* ub = uRows[half] + 4u * p;
            const uint8_t* vb = vRows[half] + 4u * p;
            // Four chroma samples cover the eight pixels: each twice, side by side.
            const float32x4_t rv = YuvGather4(t.rv, vb);
            const float32x4_t g = vaddq_f32(YuvGather4(t.gv, vb), YuvGather4(t.gu, ub));
            const float32x4_t bu = YuvGather4(t.bu, ub);
            const float32x4_t rvLo = vzip1q_f32(rv, rv), rvHi = vzip2q_f32(rv, rv);
            const float32x4_t gLo = vzip1q_f32(g, g), gHi = vzip2q_f32(g, g);
            const float32x4_t buLo = vzip1q_f32(bu, bu), buHi = vzip2q_f32(bu, bu);
            for (int rr = 0; rr < 2; ++rr) {
                const int r = 2 * half + rr;
                const uint8_t* yb = yRows[r] + 8u * p;
                const float32x4_t lLo = YuvGather4(t.y, yb), lHi = YuvGather4(t.y, yb + 4);
                const uint8x8_t red = YuvNarrow8(YuvQuantize4(vaddq_f32(lLo, rvLo)), YuvQuantize4(vaddq_f32(lHi, rvHi)));
                const uint8x8_t green = YuvNarrow8(YuvQuantize4(vaddq_f32(lLo, gLo)), YuvQuantize4(vaddq_f32(lHi, gHi)));
                const uint8x8_t blue = YuvNarrow8(YuvQuantize4(vaddq_f32(lLo, buLo)), YuvQuantize4(vaddq_f32(lHi, buHi)));
                const uint8x8x2_t ar = vzip_u8(alpha, red);    // A R for pixels 0-3, then 4-7
                const uint8x8x2_t gb = vzip_u8(green, blue);
                vst1_u8(tile0 + 8 * r, ar.val[0]);
                vst1_u8(tile1 + 8 * r, ar.val[1]);
                vst1_u8(tile0 + 32 + 8 * r, gb.val[0]);
                vst1_u8(tile1 + 32 + 8 * r, gb.val[1]);
            }
        }
    }
    if ((n & 1u) != 0) {
        const uint32_t done = 2u * pairs;
        const uint8_t* const y4[4] = {yRows[0] + 4u * done, yRows[1] + 4u * done, yRows[2] + 4u * done,
                                      yRows[3] + 4u * done};
        const uint8_t* const u2[2] = {uRows[0] + 2u * done, uRows[1] + 2u * done};
        const uint8_t* const v2[2] = {vRows[0] + 2u * done, vRows[1] + 2u * done};
        YuvTileRowScalar(t, y4, u2, v2, tiles + 64u * done, 1);
    }
}
#else
inline constexpr bool kYuvVector = false;
#endif

inline void YuvTileRow(const YuvTables& t, const uint8_t* const yRows[4], const uint8_t* const uRows[2],
                       const uint8_t* const vRows[2], uint8_t* tiles, uint32_t n, bool vector) {
#if defined(__aarch64__)
    if (vector) {
        YuvTileRowVector(t, yRows, uRows, vRows, tiles, n);
        return;
    }
#endif
    (void)vector;
    YuvTileRowScalar(t, yRows, uRows, vRows, tiles, n);
}

}  // namespace BasaraMovieKernel
