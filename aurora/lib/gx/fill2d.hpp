#pragma once

// Basara, Fill 2D (Proportional HUD): the horizontal map of one orthographic draw, as plain arithmetic so a host
// test (tools/b-fill2d-test) can check it without a GPU. command_processor.cpp reads the draw and the GX state and
// explains the rules and where they came from (fill2d_screen_layer); ported from Utage 1.0.8.1, where the same
// arithmetic sits inline. aurora10/lib/gx/fill2d.hpp is a copy and must stay identical.

#include <algorithm>
#include <cmath>

namespace aurora::gx::fill2d {

// How far a draw is from squeezed, 0..1, between two limits.
inline float ramp(float v, float lo, float hi) noexcept { return std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f); }

// The game's |x| up to `inner` stays squeezed by `s`; the band out to `edge` stretches to the screen's edge; a
// point between there and the game's side sits on the edge, and one past the side goes on unsqueezed (a sliding
// layer stays out of view). Only a wide draw's ends go through it. Continuous, so two draws that meet still meet.
inline float screen_x(float x, float s, float inner, float edge) noexcept {
  const float ax = std::fabs(x);
  float out;
  if (ax <= inner) {
    out = s * ax;
  } else if (ax <= edge) {
    out = s * inner + (ax - inner) * (1.0f - s * inner) / (edge - inner);
  } else if (ax <= 1.0f) {
    out = 1.0f;
  } else {
    out = ax;
  }
  return std::copysign(out, x);
}

struct LayerMap {
  bool on = false;      // mapped by its ends (scale and offset); off: squeezed like the HUD
  float scale = 1.0f;   // times the game's own horizontal clip x
  float offset = 0.0f;  // added after
  bool clip = false;    // squeezed, it reaches past the game's side: cut there
};

// One orthographic draw's extent in the game's clip space (x and y in -1..1 across the game's frame) to its map.
// `s` is the squeeze, `clipAt` the |x| past which a squeezed draw is cut. A movie is never mapped nor cut. A draw
// of an EFB copy is drawn as the game drew it, unsqueezed: the copy holds the frame's own picture, and B2H draws
// its copies into the frame's corner to copy that corner again (command_processor.cpp, fill2d_screen_layer).
inline LayerMap layer_map(float minX, float maxX, float minY, float maxY, float s, bool movie, bool efbCopy,
                          float inner, float edge, float clipAt) noexcept {
  const float width = maxX - minX;
  const float height = maxY - minY;
  LayerMap map;
  if (efbCopy && !movie) {
    map.on = std::fabs(1.0f - s) > 1e-5f;
    return map;  // scale 1, offset 0
  }
  if (!movie && width <= 4.5f) {
    // Wide: across most of the game's width (a bar, a fade, a row of the result screen), blended in between 1.0
    // and 1.7 so a draw that grows never jumps; and so do heights between 4% and 8% of the frame (a menu panel's
    // thin rules stay squeezed). A screen-high draw is wide whatever its width (a wipe's panel sliding in from
    // the side, a brush strip). A half band is too: a piece from the game's side (|x| 0.97 to 1.05) to its very
    // middle (within 0.002), as some screens draw a band in two halves; its middle end stays put.
    // B2H: but a screen-high half, from the game's very middle to its side, is a page the screen draws on rather
    // than a wipe, and keeps the squeeze. The character select's board is two (x -1..0 and 0..1, y -1..1):
    // mapped, it stretched 1.8x while the portraits drawn into its lattice kept the squeeze, two to a cell and
    // the last two columns empty (a Redmi's pgo8 and a Poco's pgo9d shots, 2026-12-16).
    const float outer = std::max(-minX, maxX);
    const float near = -minX > maxX ? std::fabs(maxX) : std::fabs(minX);
    const bool halfPage = height >= 1.9f && near < 0.004f && outer >= 0.97f && outer <= 1.05f;
    // B2H: and so is a tall panel from inside the game's frame out to one side or past it (the loot screen's board,
    // x -0.075..1.101 and its plain backing -0.094..1.000, 1.25 to 1.5 high): mapped by its two ends it stretched 15%
    // wider than on a 16:9 screen, its right end on the screen's edge (pgo12 shots). It keeps the squeeze and is cut
    // at the side. Bands stay mapped: under half the frame high (a message band, a menu's sliding rows), screen high
    // (a wipe), across to the other side, or a half from the very middle.
    const bool sidePanel = height >= 0.5f && height < 1.9f && outer >= 0.97f && near >= 0.05f && near < 0.9f;
    const float side = halfPage ? 0.0f
                                : ramp(outer, 0.97f, 0.99f) * (1.0f - ramp(outer, 1.05f, 1.1f)) *
                                      (1.0f - ramp(near, 0.002f, 0.004f)) * ramp(height, 0.04f, 0.08f);
    const float tall = halfPage ? 0.0f : ramp(height, 1.5f, 1.9f);
    const float wide = sidePanel ? 0.0f : std::max({ramp(width, 1.0f, 1.7f) * ramp(height, 0.04f, 0.08f), tall, side});
    if (wide > 0.0f) {
      // An end past the game's side is taken at the side: the game's x = +-1 lands on the screen's edge, so what
      // the game keeps past its side stays out of view. A draw wholly past one side keeps its own ends.
      const float l = std::max(minX, -1.0f);
      const float r = std::min(maxX, 1.0f);
      const bool inView = r - l > 1e-3f;
      const float x0 = inView ? l : minX;
      const float x1 = inView ? r : maxX;
      const float left = screen_x(x0, s, inner, edge);
      const float right = screen_x(x1, s, inner, edge);
      const float endsScale = x1 - x0 > 1e-4f ? (right - left) / (x1 - x0) : s;
      const float endsOffset = left - endsScale * x0;
      map.scale = s + (endsScale - s) * wide;
      map.offset = endsOffset * wide;
      map.on = std::fabs(map.scale - s) > 1e-5f || std::fabs(map.offset) > 1e-5f;
    }
  }
  map.clip = !map.on && !movie && (minX < -clipAt || maxX > clipAt);
  return map;
}

// B2H: the character select (Cerita and Duel) lays its screen out on 448x448 pages drawn from the frame's top, the
// last 56 lines below it (y -1.286..1): the lattice over the portraits, its edges, the panels sliding in. Mapped to
// the edges as a full-frame background is, the lattice stretched 1.8x off the squeezed portraits under it, two to a
// cell and its last columns empty (a Poco's pgo11 dump, 2026-12-16). Cerita Gaiden's slanted portrait panels are
// 448 lines high too, set lower or higher (y -1.348..0.938, -0.892..1.366 with the slant): screen-high and at the
// game's side, the outer two were taken for wipes and stretched 1.5x to the edges (pgo12). A textured layer 448 lines
// high keeps the squeeze with them and is cut at the game's side (command_processor.cpp); a plain fill of that size,
// a fade, still reaches the edges, and so does a full-width square picture centred on the frame (y -1.143..1.143),
// the backgrounds behind those screens.
inline bool page_448(float minX, float maxX, float minY, float maxY, bool textured) noexcept {
  if (!textured || std::fabs(maxY - minY - 2.2857f) > 0.035f) {
    return false;
  }
  return !(maxX - minX > 1.9f && std::fabs(minY + 1.1429f) < 0.02f && std::fabs(maxY - 1.1429f) < 0.02f);
}

} // namespace aurora::gx::fill2d
