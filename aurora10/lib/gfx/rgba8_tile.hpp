#pragma once
// Basara: one whole GX RGBA8 tile to linear texels, for BuildRGBA8FromGCN (texture_convert.cpp). A 4x4 tile is 64
// bytes: an A R pair for each of its 16 texels row by row, then a G B pair for each. Byte for byte what the
// per-texel loop there stores, without its bounds test per byte: the movie player's 512x448 picture (each of its
// 30 a second converted anew) made that loop 5% of the game thread on the title screen (Poco X6, 2026-12-17).
// tools/b-movie-test checks it against the per-texel loop.

#include <cstdint>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace aurora::gfx {

// `out`: the tile's top-left texel (4 bytes R G B A each), `stride`: texels per row.
inline void convert_rgba8_tile(const uint8_t* in, uint8_t* out, uint32_t stride) {
  const uint32_t rowBytes = stride * 4u;
#if defined(__aarch64__)
  const uint8x16x2_t ar = vld2q_u8(in);       // A, R for the 16 texels
  const uint8x16x2_t gb = vld2q_u8(in + 32);  // G, B
  const uint16x8_t rgLo = vreinterpretq_u16_u8(vzip1q_u8(ar.val[1], gb.val[0]));
  const uint16x8_t rgHi = vreinterpretq_u16_u8(vzip2q_u8(ar.val[1], gb.val[0]));
  const uint16x8_t baLo = vreinterpretq_u16_u8(vzip1q_u8(gb.val[1], ar.val[0]));
  const uint16x8_t baHi = vreinterpretq_u16_u8(vzip2q_u8(gb.val[1], ar.val[0]));
  vst1q_u8(out, vreinterpretq_u8_u16(vzip1q_u16(rgLo, baLo)));
  vst1q_u8(out + rowBytes, vreinterpretq_u8_u16(vzip2q_u16(rgLo, baLo)));
  vst1q_u8(out + 2 * rowBytes, vreinterpretq_u8_u16(vzip1q_u16(rgHi, baHi)));
  vst1q_u8(out + 3 * rowBytes, vreinterpretq_u8_u16(vzip2q_u16(rgHi, baHi)));
#else
  for (uint32_t y = 0; y < 4; ++y) {
    uint8_t* row = out + y * rowBytes;
    const uint8_t* arRow = in + 8 * y;
    const uint8_t* gbRow = in + 32 + 8 * y;
    for (uint32_t x = 0; x < 4; ++x) {
      row[4 * x] = arRow[2 * x + 1];
      row[4 * x + 1] = gbRow[2 * x];
      row[4 * x + 2] = gbRow[2 * x + 1];
      row[4 * x + 3] = arRow[2 * x];
    }
  }
#endif
}

} // namespace aurora::gfx
