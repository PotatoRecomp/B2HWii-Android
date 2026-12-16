#pragma once
// The native loops behind hle/basara_skinning.cpp: the game's two paired-single skinning kernels, done in host
// vectors with the very arithmetic the translated code does, so every byte they store is the translated code's.
// Kept apart from the hook so tools/b-skin-test can build them against a stand-in guest memory and run them side
// by side with the translated functions' own bodies.
//
// func_801657C4(src r3, matrices r4, dst r5, count r6): positions. A vertex is 16 bytes (float x, y, z and a u32
// matrix index at +0xC), a matrix 0x30 (12 floats); the result, 12 bytes, is
//   x' = m0*x + m3*y + m6*z + m9,  y' = m1*x + m4*y + m7*z + m10,  z' = m2*x + m5*y + m8*z + m11
// accumulated in this order by ps_madds0 / ps_madds1 (one fused multiply-add each, from m9..m11 up), the matrix
// reloaded (f0..f7) only when the index differs from the last one (r9, -1 at the start). All through GQR0 (float).
//
// func_8016574C(src r3, matrices r4, dst r5, count r6): normals, rotation only. A vertex is 8 bytes: two values
// at +0 and one at +4 through GQR6 (psq_lu f8,0(r3),0,6 / psq_l f9,4(r3),1,6) and a u16 matrix index at +6; the
// result, stored through GQR6 at +0 (pair) and +4 (one value), steps 6 bytes. The guest code starts with ps_mul,
// lane by lane, so its second lane is m1*y and not m1*x:
//   x' = m0*x + m3*y + m6*z,  y' = m1*y + m4*y + m7*z,  z' = m2*x + m5*y + m8*z
// (ps_mul f12,f0,f8 then ps_madds1 and ps_madds0). That is the game's own result and it is kept.
//
// Both loops here keep a matrix as four float vectors (columns m0 m1 m2 0, m3 m4 m5 0, ...), take a vertex in one
// load and one byte reversal, and do its three lanes at once: lane j of the accumulator is lane j of the guest's
// f12/f13 pair (x' y' | z' w), and each guest ps_madds is one fused multiply-add on it, as PpcFmaddPairInline is
// (vfma_f32 / _mm_fmadd_ps on the pair). In the same thread, under the same FPCR/MXCSR flush mode, those round
// alike lane for lane. Only NaN results can differ: on AArch64 the translated helpers rewrite NaN lanes to the x86
// answer (PpcResolveNanLanes3Inline), and on x86 which of two NaN operands wins depends on the FMA form the compiler
// picked at each site, so not even a second copy of the helpers' calls is sure to match. A vertex with a NaN in any
// result lane is therefore left to the translated code itself, with every vertex after it (see "Which vertices").
// A NaN in a matrix or an input always reaches a result lane (every value feeds some lane through a multiply-add,
// and a NaN accumulator stays NaN), so the check on the result catches every case where the helpers' NaN path
// could have run. Without NaNs:
//   - the float stores (psq_st, GQR0) flush a result below FLT_MIN to its signed zero and keep every other value's
//     bits, the pair store (PpcStorePairPsqFloatBitsPackedInline) and the single one (PpcConvertToSingleFTZInline
//     of the widened value) alike;
//   - the quantized loads are a 16- or 8-bit integer converted exactly and times 2^-scale (no multiply at scale 0,
//     the same value), the quantized stores times 2^scale, clamped to the type's range and truncated, as
//     PpcScaleAndClampPsqInline does (U8 scale 61's own store path gives the same bytes for every non-NaN value).
//
// Which vertices: the hook runs the first ones natively and hands the rest to the translated function by moving r3
// and r5 on and r6 down (hle/basara_skinning.cpp). A translated run that starts at vertex j reloads the matrix
// there (r9 = -1), which the original may not have done; the values are the same as long as nothing has written
// over that matrix since the original loaded it, and the only stores are dst's: so every matrix loaded here is
// checked against the whole dst range, and src must not overlap dst. The translated code always does the last
// vertex or two, so its registers come out exactly as the original's (r3, r5, r7, r8, r9, f0..f13, ctr, cr0): the
// final iteration's cmplw compares the last index with the one before (cr0 LT, GT or EQ; on EQ no reload, and r7
// keeps the index instead of the matrix address), while a translated run started on the last vertex compares it
// with -1 (always LT, always a reload). So the last vertex alone is left only when its index is below the one
// before, where both agree; otherwise the last two are, and the final iteration is the original's.
// The same handover serves every vertex the kernels will not do (a NaN result, a matrix outside RAM or under dst):
// the translated code takes over there, the vertices before having been stored exactly as it would store them.
// Index 0xFFFFFFFF (positions only; a u16 can never equal r9's -1) is the one index a fresh start does not reload
// for: the first vertex having it makes the hook do nothing, and a handover never starts at a vertex having it but
// at the last one before it that has another (whose bytes the translated code then stores again, the same ones).
//
// Every buffer must be plain RAM (MEM1 or MEM2 through the cached window) for the whole range; anything else
// leaves the call to the translated code. Guest memory is reached through the flat window as the translated
// code reaches it (the caller checks GuestFlat::RequiresCheckedAccess() first).

#include "isa/ppc_isa_quantized.h"

#include <cstdint>
#include <cstring>

namespace BasaraSkinning {

#if defined(__aarch64__) || (defined(__x86_64__) && defined(__FMA__) && defined(__SSE4_1__) && defined(__SSSE3__))
inline constexpr bool kHaveKernels = true;
#else
// x86-64 without FMA (the compat build, MKW_SOFT_FMA): the translated code's software FMA is the reference
// there, so the hook leaves every call to it.
inline constexpr bool kHaveKernels = false;
#endif

inline constexpr uint32_t kNoIndex = 0xFFFFFFFFu;  // r9's start value
inline constexpr uint32_t kMatrixStride = 0x30u;
inline constexpr uint32_t kMatrixBytes = 0x30u;    // what LoadMatrix reads (normals use the first 0x24)

// MEM1 (24 MiB) and MEM2 (64 MiB) through the cached window: where the game's heaps keep vertex buffers and
// matrix palettes. 64-bit arithmetic, so a range wrapping past 0xFFFFFFFF fails.
inline bool InPlainRam(uint32_t addr, uint64_t length) {
    const uint64_t start = addr, end = start + length;
    return (start >= 0x80000000ull && end <= 0x81800000ull) || (start >= 0x90000000ull && end <= 0x94000000ull);
}

inline bool Overlaps(uint32_t a, uint64_t aLength, uint32_t b, uint64_t bLength) {
    return uint64_t(a) < uint64_t(b) + bLength && uint64_t(b) < uint64_t(a) + aLength;
}

// What a call did: vertices done from the start (stored to dst; the translated function does the rest, and may
// store a few of them again, the same bytes), and whether a NaN result cut it short.
struct Outcome {
    uint32_t done = 0;
    bool nanStop = false;
};

#if defined(__aarch64__) || (defined(__x86_64__) && defined(__FMA__) && defined(__SSE4_1__) && defined(__SSSE3__))

// Four float lanes, guest lane order: lane 0 = x (ps0 of f12), 1 = y (ps1 of f12), 2 = z (ps0 of f13); lane 3
// (the guest's f13.ps1, never stored) is kept at zero, so a NaN check can take all four lanes.
#if defined(__aarch64__)
using V4 = float32x4_t;
inline V4 LoadBe(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
inline V4 Splat(float v) { return vdupq_n_f32(v); }
inline V4 WithLane3Zero(V4 v) { return vsetq_lane_f32(0.0f, v, 3); }
inline V4 Ext1(V4 a, V4 b) { return vextq_f32(a, b, 1); }
inline V4 Ext2(V4 a, V4 b) { return vextq_f32(a, b, 2); }
inline V4 Ext3(V4 a, V4 b) { return vextq_f32(a, b, 3); }
// acc + m * v[lane], one rounding: FMLA by element, as the pair helpers' FMLA.
template <int Lane> inline V4 FmaLane(V4 acc, V4 m, V4 v) { return vfmaq_laneq_f32(acc, m, v, Lane); }
inline V4 Mul(V4 a, V4 b) { return vmulq_f32(a, b); }
inline V4 XYXY(V4 v) { return vcombine_f32(vget_low_f32(v), vget_low_f32(v)); }
// True when a lane of a or b is a NaN (lane 3 only when an input is infinite or NaN, which then reaches lanes 0..2).
inline bool AnyNan(V4 a, V4 b) { return vminvq_u32(vandq_u32(vceqq_f32(a, a), vceqq_f32(b, b))) == 0u; }
// The float store rule without NaNs: below FLT_MIN to the signed zero, everything else as it is; then big-endian.
inline uint8x16_t StoreBitsBe(V4 v) {
    const uint32x4_t magnitude = vdupq_n_u32(0x7FFFFFFFu);
    uint32x4_t bits = vreinterpretq_u32_f32(v);
    const uint32x4_t tiny = vcltq_u32(vandq_u32(bits, magnitude), vdupq_n_u32(0x00800000u));
    bits = vbicq_u32(bits, vandq_u32(tiny, magnitude));
    return vrev32q_u8(vreinterpretq_u8_u32(bits));
}
inline void Store12(uint8_t* d, uint8x16_t be) {
    vst1_u8(d, vget_low_u8(be));
    const uint32_t z = vgetq_lane_u32(vreinterpretq_u32_u8(be), 2);
    std::memcpy(d + 8, &z, 4);
}
// Integers to float lanes times a factor, and back: clamp, truncate (FCVTZS, as static_cast after std::clamp).
inline V4 FromInts(int32_t x, int32_t y, int32_t z) {
    const int32x4_t i = {x, y, z, 0};
    return vcvtq_f32_s32(i);
}
inline V4 Load16x3(const uint8_t* p, bool isSigned) {
    const uint16x4_t raw = vreinterpret_u16_u8(vrev16_u8(vld1_u8(p)));  // x y z index, host order
    const int32x4_t wide = isSigned ? vmovl_s16(vreinterpret_s16_u16(raw)) : vreinterpretq_s32_u32(vmovl_u16(raw));
    return vcvtq_f32_s32(wide);
}
inline int32x4_t ClampTruncate(V4 v, float lo, float hi) {
    return vcvtq_s32_f32(vminq_f32(vmaxq_f32(v, vdupq_n_f32(lo)), vdupq_n_f32(hi)));
}
inline void Store16x3(uint8_t* d, int32x4_t q) {
    const uint8x8_t be = vrev16_u8(vreinterpret_u8_u16(vmovn_u32(vreinterpretq_u32_s32(q))));
    const uint32_t xy = vget_lane_u32(vreinterpret_u32_u8(be), 0);
    const uint16_t z = vget_lane_u16(vreinterpret_u16_u8(be), 2);
    std::memcpy(d, &xy, 4);
    std::memcpy(d + 4, &z, 2);
}
inline void Lanes3(int32x4_t q, int32_t& x, int32_t& y, int32_t& z) {
    x = vgetq_lane_s32(q, 0);
    y = vgetq_lane_s32(q, 1);
    z = vgetq_lane_s32(q, 2);
}
#else
using V4 = __m128;
inline V4 LoadBe(const uint8_t* p) {
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), order));
}
inline V4 Splat(float v) { return _mm_set1_ps(v); }
inline V4 WithLane3Zero(V4 v) { return _mm_blend_ps(v, _mm_setzero_ps(), 0x8); }
inline V4 Ext1(V4 a, V4 b) { return _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(b), _mm_castps_si128(a), 4)); }
inline V4 Ext2(V4 a, V4 b) { return _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(b), _mm_castps_si128(a), 8)); }
inline V4 Ext3(V4 a, V4 b) { return _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(b), _mm_castps_si128(a), 12)); }
template <int Lane> inline V4 FmaLane(V4 acc, V4 m, V4 v) {
    return _mm_fmadd_ps(m, _mm_shuffle_ps(v, v, _MM_SHUFFLE(Lane, Lane, Lane, Lane)), acc);
}
inline V4 Mul(V4 a, V4 b) { return _mm_mul_ps(a, b); }
inline V4 XYXY(V4 v) { return _mm_movelh_ps(v, v); }
inline bool AnyNan(V4 a, V4 b) { return _mm_movemask_ps(_mm_or_ps(_mm_cmpunord_ps(a, a), _mm_cmpunord_ps(b, b))) != 0; }
inline __m128i StoreBitsBe(V4 v) {
    const __m128i magnitude = _mm_set1_epi32(0x7FFFFFFF);
    __m128i bits = _mm_castps_si128(v);
    const __m128i tiny = _mm_cmpgt_epi32(_mm_set1_epi32(0x00800000), _mm_and_si128(bits, magnitude));
    bits = _mm_andnot_si128(_mm_and_si128(tiny, magnitude), bits);
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    return _mm_shuffle_epi8(bits, order);
}
inline void Store12(uint8_t* d, __m128i be) {
    _mm_storel_epi64(reinterpret_cast<__m128i*>(d), be);
    const uint32_t z = static_cast<uint32_t>(_mm_extract_epi32(be, 2));
    std::memcpy(d + 8, &z, 4);
}
inline V4 FromInts(int32_t x, int32_t y, int32_t z) { return _mm_cvtepi32_ps(_mm_setr_epi32(x, y, z, 0)); }
inline V4 Load16x3(const uint8_t* p, bool isSigned) {
    const __m128i order = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i raw = _mm_shuffle_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)), order);
    return _mm_cvtepi32_ps(isSigned ? _mm_cvtepi16_epi32(raw) : _mm_cvtepu16_epi32(raw));
}
inline __m128i ClampTruncate(V4 v, float lo, float hi) {
    return _mm_cvttps_epi32(_mm_min_ps(_mm_max_ps(v, _mm_set1_ps(lo)), _mm_set1_ps(hi)));
}
inline void Store16x3(uint8_t* d, __m128i q) {
    const __m128i order = _mm_setr_epi8(1, 0, 5, 4, 9, 8, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i be = _mm_shuffle_epi8(q, order);
    const uint64_t bytes = static_cast<uint64_t>(_mm_cvtsi128_si64(be));
    std::memcpy(d, &bytes, 6);
}
inline void Lanes3(__m128i q, int32_t& x, int32_t& y, int32_t& z) {
    x = _mm_cvtsi128_si32(q);
    y = _mm_extract_epi32(q, 1);
    z = _mm_extract_epi32(q, 2);
}
#endif

// The matrix as columns with a 0 in lane 3: (m0 m1 m2 0) (m3 m4 m5 0) (m6 m7 m8 0) (m9 m10 m11 0). Raw bits: the
// translated loads quiet a signalling NaN in the paired lanes, but a NaN anywhere leaves the vertex to them.
struct Matrix {
    V4 c0, c1, c2, c3;
};
inline Matrix LoadMatrix(const uint8_t* p) {
    const V4 a = LoadBe(p), b = LoadBe(p + 16), c = LoadBe(p + 32);  // m0..m3, m4..m7, m8..m11
    return {WithLane3Zero(a), WithLane3Zero(Ext3(a, b)), WithLane3Zero(Ext2(b, c)), WithLane3Zero(Ext1(c, c))};
}

struct PositionKernel {
    static constexpr uint32_t kSrcStride = 16u, kDstStride = 12u;
    static uint32_t Index(const uint8_t* s) { return BigEndian::Read32(s + 12); }
    // x' y' z' from m9 m10 m11 up, the guest's order (ps_madds0 x, ps_madds1 y, ps_madds0 z).
    V4 Compute(const Matrix& m, const uint8_t* s) const {
        const V4 v = LoadBe(s);  // x y z (the index's bits)
        V4 acc = FmaLane<0>(m.c3, m.c0, v);
        acc = FmaLane<1>(acc, m.c1, v);
        return FmaLane<2>(acc, m.c2, v);
    }
    void Store(uint8_t* d, V4 acc) const { Store12(d, StoreBitsBe(acc)); }
};

// GQR6 decoded once a call: the integer type (4 u8, 5 u16, 6 s8, 7 s16, the same both ways) and the two factors.
struct NormalFormat {
    uint32_t type = 0;
    float loadFactor = 1.0f;   // 2^-scale (PpcDequantizePsqInline)
    float storeFactor = 1.0f;  // 2^scale (PpcScaleAndClampPsqInline)
    float lo = 0.0f, hi = 0.0f;
};

// A GQR6 the kernel takes: integer load and store of one type (the game's is 0x0E070E07, s16 scale 14 both ways,
// set by OSInit). The float type, the reserved ones and a load type other than the store type stay translated.
inline bool DecodeNormalFormat(uint32_t gqr6, NormalFormat& f) {
    const uint32_t loadType = (gqr6 >> 16) & 7u, storeType = gqr6 & 7u;
    if (loadType < 4u || loadType != storeType) return false;
    const uint32_t loadScale = (gqr6 >> 24) & 0x3Fu, storeScale = (gqr6 >> 8) & 0x3Fu;
    f.type = loadType;
    f.loadFactor = loadScale == 0u ? 1.0f
                   : loadScale < 32u ? PpcPsqPow2Inline(-static_cast<int>(loadScale))
                                     : PpcPsqPow2Inline(static_cast<int>(64u - loadScale));
    f.storeFactor = storeScale == 0u ? 1.0f
                    : storeScale < 32u ? PpcPsqPow2Inline(static_cast<int>(storeScale))
                                       : PpcPsqPow2Inline(-(64 - static_cast<int>(storeScale)));
    switch (loadType) {
    case 4u: f.lo = 0.0f; f.hi = 255.0f; break;
    case 5u: f.lo = 0.0f; f.hi = 65535.0f; break;
    case 6u: f.lo = -128.0f; f.hi = 127.0f; break;
    default: f.lo = -32768.0f; f.hi = 32767.0f; break;
    }
    return true;
}

// Type 4..7; the 16-bit ones load x y z in one 8-byte load, the 8-bit ones (x at +0, y at +1, z at +4, as the
// pair and single psq accesses place them) byte by byte.
template <uint32_t Type>
struct NormalKernel {
    static constexpr uint32_t kSrcStride = 8u, kDstStride = 6u;
    static constexpr bool kWide = Type == 5u || Type == 7u;
    static constexpr bool kSigned = Type == 6u || Type == 7u;
    static uint32_t Index(const uint8_t* s) { return BigEndian::Read16(s + 6); }
    NormalFormat f{};
    V4 Compute(const Matrix& m, const uint8_t* s) const {
        V4 v;
        if constexpr (kWide) {
            v = Load16x3(s, kSigned);
        } else if constexpr (kSigned) {
            v = FromInts(static_cast<int8_t>(s[0]), static_cast<int8_t>(s[1]), static_cast<int8_t>(s[4]));
        } else {
            v = FromInts(s[0], s[1], s[4]);
        }
        v = Mul(v, Splat(f.loadFactor));  // x y z, dequantized
        // ps_mul lane by lane on (x y | x y), then + c1*y, + c2*z.
        V4 acc = Mul(m.c0, XYXY(v));
        acc = FmaLane<1>(acc, m.c1, v);
        return FmaLane<2>(acc, m.c2, v);
    }
    void Store(uint8_t* d, V4 acc) const {
        const auto q = ClampTruncate(Mul(acc, Splat(f.storeFactor)), f.lo, f.hi);
        if constexpr (kWide) {
            Store16x3(d, q);
        } else {
            int32_t x, y, z;
            Lanes3(q, x, y, z);
            d[0] = static_cast<uint8_t>(x);
            d[1] = static_cast<uint8_t>(y);
            d[4] = static_cast<uint8_t>(z);
        }
    }
};

// The shared loop. The kernel (its GQR6 factors) and the matrix are locals, so they stay in registers: the
// stores through d could alias anything reached through a pointer.
template <class Kernel>
inline Outcome Run(const Kernel k, uint32_t src, uint32_t mats, uint32_t dst, uint32_t count) {
    constexpr uint32_t ss = Kernel::kSrcStride, ds = Kernel::kDstStride;
    Outcome out;
    if (count < 2u) return out;
    const uint64_t srcLength = uint64_t(count) * ss, dstLength = uint64_t(count) * ds;
    if (!InPlainRam(src, srcLength) || !InPlainRam(dst, dstLength) || Overlaps(src, srcLength, dst, dstLength))
        return out;
    uint8_t* const flat = MKW_FLAT_GUEST_BASE;
    const uint8_t* s = flat + src;
    uint8_t* d = flat + dst;
    // The handover point: the last vertex when its index is below the one before, else the last two (see the
    // header comment).
    const uint32_t last = Kernel::Index(s + uint64_t(count - 1u) * ss);
    const uint32_t prev = Kernel::Index(s + uint64_t(count - 2u) * ss);
    uint32_t end;
    if (last < prev) end = count - 1u;
    else if (prev != kNoIndex) end = count - 2u;
    else return out;
    if (end == 0u || Kernel::Index(s) == kNoIndex) return out;
    // Where the translated code takes over from vertex i: i itself, or the last vertex before it whose index is not
    // 0xFFFFFFFF (vertex 0's never is).
    const uint8_t* const first = s;
    const auto resume = [&](uint32_t i) {
        while (i > 0u && Kernel::Index(first + uint64_t(i) * ss) == kNoIndex) --i;
        return i;
    };
    uint32_t current = kNoIndex;  // the index whose matrix m holds (r9)
    Matrix m{};
    for (uint32_t i = 0; i < end;) {
        const uint32_t index = Kernel::Index(s);
        if (index != current) [[unlikely]] {
            const uint32_t mat = mats + index * kMatrixStride;  // 32-bit, as mulli/add
            if (!InPlainRam(mat, kMatrixBytes) || Overlaps(mat, kMatrixBytes, dst, dstLength)) {
                out.done = resume(i);  // the translated code reloads the matrix there, as the original does here
                return out;
            }
            m = LoadMatrix(flat + mat);
            current = index;
        }
        // Two at a time while the next vertex shares the matrix: two independent chains of three multiply-adds,
        // which an in-order core (the Helio P35's Cortex-A53) can interleave. src and dst do not overlap, so reading
        // the second vertex before storing the first changes nothing. A NaN in either: one at a time below.
        if (i + 1u < end && Kernel::Index(s + ss) == current) {
            const V4 a = k.Compute(m, s), b = k.Compute(m, s + ss);
            if (!AnyNan(a, b)) [[likely]] {
                k.Store(d, a);
                k.Store(d + ds, b);
                i += 2u, s += 2u * ss, d += 2u * ds;
                continue;
            }
        }
        const V4 a = k.Compute(m, s);
        if (AnyNan(a, a)) [[unlikely]] {  // a NaN result: not stored, the translated code does it
            out.done = resume(i);
            out.nanStop = true;
            return out;
        }
        k.Store(d, a);
        ++i, s += ss, d += ds;
    }
    out.done = end;
    return out;
}

#endif  // kernels

// 801657C4 with GQR0 = 0 (the caller checks).
inline Outcome Positions(uint32_t src, uint32_t mats, uint32_t dst, uint32_t count) {
#if defined(__aarch64__) || (defined(__x86_64__) && defined(__FMA__) && defined(__SSE4_1__) && defined(__SSSE3__))
    PositionKernel k;
    return Run(k, src, mats, dst, count);
#else
    (void)src, (void)mats, (void)dst, (void)count;
    return {};
#endif
}

// 8016574C with GQR0's load half 0 (the caller checks) and GQR6 as given.
inline Outcome Normals(uint32_t src, uint32_t mats, uint32_t dst, uint32_t count, uint32_t gqr6) {
#if defined(__aarch64__) || (defined(__x86_64__) && defined(__FMA__) && defined(__SSE4_1__) && defined(__SSSE3__))
    NormalFormat f;
    if (count < 2u || !DecodeNormalFormat(gqr6, f)) return {};
    switch (f.type) {
    case 4u: { NormalKernel<4u> k; k.f = f; return Run(k, src, mats, dst, count); }
    case 5u: { NormalKernel<5u> k; k.f = f; return Run(k, src, mats, dst, count); }
    case 6u: { NormalKernel<6u> k; k.f = f; return Run(k, src, mats, dst, count); }
    default: { NormalKernel<7u> k; k.f = f; return Run(k, src, mats, dst, count); }
    }
#else
    (void)src, (void)mats, (void)dst, (void)count, (void)gqr6;
    return {};
#endif
}

}  // namespace BasaraSkinning
