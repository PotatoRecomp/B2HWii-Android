// Host test of the Proportional HUD arithmetic (aurora/lib/gx/fill2d.hpp): the squeeze B2H's 4:3 2D gets on wide
// pictures, the edge map's continuity, and how the kinds of draw seen in the owner's screenshots and videos come
// out: the HUD squeezed, bars and fades to the edges, a wipe's panel from the screen's edge, a movie pillarboxed,
// a panel past the game's side cut there. Build and run: tools/b-fill2d-test/run.sh
#include "fill2d.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace aurora::gx::fill2d;

static int g_failures = 0;

static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failures;
}

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

constexpr float kInner = 0.92f;
constexpr float kEdge = 0.95f;
constexpr float kClip = 1.0f;  // B2H: cut at the game's own side

// Where the game's x lands on the screen under a draw's map (squeezed when not mapped).
static float screen_of(const LayerMap& m, float s, float x) { return m.on ? m.scale * x + m.offset : s * x; }

int main() {
  // The squeeze: the 4:3 shape on a 20:9 phone, 16:9, and a 4:3 picture (no squeeze).
  const float shape = 4.0f / 3.0f;
  const float s209 = shape / (20.0f / 9.0f);
  const float s169 = shape / (16.0f / 9.0f);
  check(near(s209, 0.6f), "4:3 on 20:9 is squeezed to 0.6 of the width");
  check(near(s169, 0.75f), "4:3 on 16:9 is squeezed to 0.75 of the width");
  // The stretch the owner measured on a 20:9 phone (gauge disc 175x102 = 1.72) against 4:3 stretched (1.67) and an
  // anamorphic 16:9 2D (1.25): 4:3 is the nearer.
  check(std::fabs(175.0f / 102.0f - 1.0f / s209) < std::fabs(175.0f / 102.0f - (20.0f / 9.0f) / (16.0f / 9.0f)),
        "the measured stretch fits a 4:3 2D better than an anamorphic 16:9 one");

  // screen_x: continuous and monotonic from 0 to 1.3, ends on the edge at the band, passes through past the side.
  const float s = s209;
  {
    float prev = screen_x(0.0f, s, kInner, kEdge);
    float maxStep = 0.0f;
    bool monotonic = true;
    for (int i = 1; i <= 13000; ++i) {
      const float x = i * 0.0001f;
      const float y = screen_x(x, s, kInner, kEdge);
      // past the side it jumps from the edge (1.0) to x itself (1.0+): the same value at x = 1
      maxStep = std::max(maxStep, std::fabs(y - prev));
      monotonic = monotonic && y >= prev - 1e-6f;
      prev = y;
    }
    check(maxStep < 0.002f, "screen_x has no jump from 0 to 1.3 (two draws that meet still meet)");
    check(monotonic, "screen_x never turns back");
    check(near(screen_x(kInner, s, kInner, kEdge), s * kInner), "screen_x keeps the squeeze up to the inner edge");
    check(near(screen_x(kEdge, s, kInner, kEdge), 1.0f) && near(screen_x(0.98f, s, kInner, kEdge), 1.0f),
          "screen_x puts the band's end and the rest up to the side on the screen's edge");
    check(near(screen_x(-0.5f, s, kInner, kEdge), -0.5f * s), "screen_x is odd (the left side mirrors the right)");
    check(near(screen_x(1.2f, s, kInner, kEdge), 1.2f), "past the game's side a point stays off screen");
  }

  // HUD: the gauge and portrait at the bottom left (x -0.948..-0.596 on the 20:9 screenshot), the minimap at the
  // top right (0.70..0.94), a glyph: squeezed, never cut (B2H's HUD reaches 0.95, past Utage's 0.95 cut).
  {
    const LayerMap gauge = layer_map(-0.948f, -0.596f, -0.95f, -0.65f, s, false, false, kInner, kEdge, kClip);
    const LayerMap minimap = layer_map(0.70f, 0.94f, 0.2f, 0.95f, s, false, false, kInner, kEdge, kClip);
    const LayerMap glyph = layer_map(0.10f, 0.13f, 0.0f, 0.05f, s, false, false, kInner, kEdge, kClip);
    check(!gauge.on && !gauge.clip, "the gauge stays squeezed and whole");
    check(!minimap.on && !minimap.clip, "the minimap stays squeezed and whole");
    check(!glyph.on && !glyph.clip, "a glyph stays squeezed");
    const LayerMap gaugeUtage = layer_map(-0.952f, -0.596f, -0.95f, -0.65f, s, false, false, kInner, kEdge, 0.95f);
    check(gaugeUtage.clip, "(with Utage's 0.95 cut, a gauge quad reaching -0.952 would have been cut)");
  }

  // Bars: a cutscene's letterbox bar and a fade across the frame reach the screen's edges exactly.
  {
    const LayerMap bar = layer_map(-1.0f, 1.0f, 0.71f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(bar.on && near(screen_of(bar, s, -1.0f), -1.0f) && near(screen_of(bar, s, 1.0f), 1.0f),
          "a cutscene's black bar spans the screen");
    const LayerMap fade = layer_map(-1.0f, 1.0f, -1.0f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(fade.on && near(fade.scale, 1.0f) && near(fade.offset, 0.0f), "a full-screen fade is drawn as stretched");
    // The message band of a battle, a little short of the sides: still reaches the edges.
    const LayerMap band = layer_map(-0.97f, 0.97f, -0.1f, 0.1f, s, false, false, kInner, kEdge, kClip);
    check(band.on && near(screen_of(band, s, 0.97f), 1.0f), "a message band ending at 0.97 reaches the edge");
  }

  // A dialogue box inside the HUD's area (x -0.73..0.62, width 1.35, between narrow and wide): its ends are inside
  // the inner edge, so even blended it lands exactly where the squeeze puts it, next to its squeezed portrait.
  {
    const LayerMap box = layer_map(-0.73f, 0.62f, -0.6f, -0.35f, s, false, false, kInner, kEdge, kClip);
    check(near(screen_of(box, s, -0.73f), -0.73f * s) && near(screen_of(box, s, 0.62f), 0.62f * s),
          "a dialogue box inside 0.92 keeps the squeeze's ends");
  }

  // A wipe's panel, screen high, from the game's left side to x = -0.1 (the transition frame with the left 45%
  // black): it covers the screen from its edge to where the squeeze puts its inner end.
  {
    const LayerMap wipe = layer_map(-1.0f, -0.1f, -1.0f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(wipe.on && near(screen_of(wipe, s, -1.0f), -1.0f) && near(screen_of(wipe, s, -0.1f), -0.1f * s),
          "a wipe's panel runs from the screen's edge to its squeezed inner end");
  }

  // A half band (a piece from the game's side to its very middle): the middle stays put, the side reaches the edge.
  {
    const LayerMap half = layer_map(0.0f, 1.0f, 0.5f, 0.7f, s, false, false, kInner, kEdge, kClip);
    check(half.on && near(screen_of(half, s, 0.0f), 0.0f) && near(screen_of(half, s, 1.0f), 1.0f),
          "a half band meets its other half in the middle and reaches the edge");
  }

  // The character select's board, two screen-high halves meeting in the middle: kept squeezed with the portraits
  // drawn into its lattice, and not cut either (the log reads the middle end as -0.000).
  {
    const LayerMap right = layer_map(-0.0f, 1.0f, -1.0f, 1.0f, s, false, false, kInner, kEdge, kClip);
    const LayerMap left = layer_map(-1.0f, 0.0f, -1.0f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(!right.on && !right.clip && !left.on && !left.clip, "a screen-high half from the middle keeps the squeeze");
    // A wipe's panel reaching past the middle is still a wipe.
    const LayerMap wipe = layer_map(-1.0f, 0.1f, -1.0f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(wipe.on, "a screen-high panel past the middle is still mapped");
  }

  // The character select's 448x448 pages (y -1.286..1) and Cerita Gaiden's 448-line slanted panels: a textured one
  // keeps the squeeze (command_processor.cpp drops its map and cuts it at the side); a plain fill of that size, a
  // frame-high draw and a full-width square background centred on the frame are no pages.
  {
    check(page_448(-1.0f, 1.0f, -1.2857f, 1.0f, true) && page_448(1.0f, 1.781f, -1.286f, 1.0f, true),
          "a textured 448x448 page is a page");
    check(page_448(0.555f, 1.055f, -1.348f, 0.938f, true) && page_448(-1.051f, -0.514f, -0.892f, 1.366f, true),
          "Cerita Gaiden's slanted 448-line panels are pages");
    check(!page_448(-1.0f, 1.0f, -1.2857f, 1.0f, false), "a plain 448x448 fill is no page");
    check(!page_448(-1.0f, 1.0f, -1.0f, 1.0f, true) && !page_448(-0.973f, -0.77f, -1.0f, 1.0f, true),
          "a frame-high draw is no page");
    check(!page_448(-1.0f, 1.0f, -1.143f, 1.143f, true), "a full-width square background centred on the frame is no page");
  }

  // The loot screen's board, a tall panel from inside out past the right side: squeezed and cut there, its plain
  // backing that ends at the side squeezed too; a thin band the same width and a band across both sides stay mapped.
  {
    const LayerMap board = layer_map(-0.075f, 1.101f, -0.538f, 0.968f, s, false, false, kInner, kEdge, kClip);
    const LayerMap backing = layer_map(-0.094f, 1.0f, -0.536f, 0.714f, s, false, false, kInner, kEdge, kClip);
    check(!board.on && board.clip && !backing.on, "the loot screen's tall side panel keeps the squeeze");
    const LayerMap band = layer_map(-0.075f, 1.101f, 0.6f, 0.9f, s, false, false, kInner, kEdge, kClip);
    const LayerMap across = layer_map(-1.0f, 1.0f, -0.5f, 0.5f, s, false, false, kInner, kEdge, kClip);
    check(band.on && across.on, "a thin band past the side and a panel across both sides stay mapped");
  }

  // A movie, full frame: never mapped, never cut, so it keeps the 4:3 shape between black sides.
  {
    const LayerMap movie = layer_map(-1.0f, 1.0f, -1.0f, 1.0f, s, true, false, kInner, kEdge, kClip);
    check(!movie.on && !movie.clip, "a full-frame movie stays squeezed (pillarboxed)");
    const float left = screen_of(movie, s, -1.0f) * 0.5f + 0.5f;
    check(near(left * 2400.0f, 480.0f, 0.5f), "on a 2400x1080 screen the movie starts 480 px in (1440 px wide)");
  }

  // The character select's panel parked partly past the right side (x 0.85..1.30): squeezed and cut at the
  // game's side, so its off-screen part does not show in the wide picture's side.
  {
    const LayerMap panel = layer_map(0.85f, 1.30f, -0.6f, 0.6f, s, false, false, kInner, kEdge, kClip);
    check(!panel.on && panel.clip, "a panel past the game's side is squeezed and cut there");
    // A long piece reaching past the side is taken at the side: its hidden part stays out of view.
    const LayerMap rod = layer_map(-0.5f, 1.4f, -0.05f, 0.05f, s, false, false, kInner, kEdge, kClip);
    check(rod.on && near(screen_of(rod, s, 1.0f), 1.0f) && screen_of(rod, s, 1.4f) > 1.0f,
          "a wide piece past the side lands the game's side on the screen's edge");
  }

  // Continuity in width: a bar that grows from narrow to wide (an HP bar filling, a panel sliding open) never
  // jumps between two maps from one frame to the next.
  {
    float prevL = 0.0f, prevR = 0.0f, maxStep = 0.0f;
    for (int i = 0; i <= 2000; ++i) {
      const float half = 0.3f + i * 0.00035f;  // width 0.6 .. 2.0, centred
      const LayerMap m = layer_map(-half, half, -0.2f, 0.2f, s, false, false, kInner, kEdge, kClip);
      const float l = screen_of(m, s, -half), r = screen_of(m, s, half);
      if (i > 0) maxStep = std::max({maxStep, std::fabs(l - prevL), std::fabs(r - prevR)});
      prevL = l;
      prevR = r;
    }
    check(maxStep < 0.01f, "a draw growing from 0.6 to 2.0 wide moves its ends smoothly");
  }

  // Continuity in height: a full-width rule growing taller (4% to 8% of the frame) blends from squeezed to mapped.
  {
    float prev = 0.0f, maxStep = 0.0f;
    for (int i = 0; i <= 1000; ++i) {
      const float h = 0.02f + i * 0.0001f;
      const LayerMap m = layer_map(-1.0f, 1.0f, 0.0f, h, s, false, false, kInner, kEdge, kClip);
      const float r = screen_of(m, s, 1.0f);
      if (i > 0) maxStep = std::max(maxStep, std::fabs(r - prev));
      prev = r;
    }
    check(maxStep < 0.02f, "a full-width rule growing taller moves its ends smoothly");
  }

  // B2H's blur through the frame's corner: the 224x196 copy drawn into the top-left quarter (x -1..0, y 0..1 of
  // the 448x392 view, which counts y down) and the 112x98 piece (x -1..-0.5). Drawn as the game drew it, each
  // lands where the next copy (from 0, 0) takes it; squeezed, the 112x98 piece left that corner.
  {
    const LayerMap quarter = layer_map(-1.0f, 0.0f, 0.0f, 1.0f, s, false, true, kInner, kEdge, kClip);
    const LayerMap eighth = layer_map(-1.0f, -0.5f, 0.5f, 1.0f, s, false, true, kInner, kEdge, kClip);
    check(near(screen_of(quarter, s, -1.0f), -1.0f) && near(screen_of(quarter, s, 0.0f), 0.0f),
          "an EFB copy drawn into the frame's quarter stays in that quarter");
    check(near(screen_of(eighth, s, -1.0f), -1.0f) && near(screen_of(eighth, s, -0.5f), -0.5f) && !eighth.clip,
          "an EFB copy drawn into the frame's corner stays in that corner");
    const LayerMap squeezed = layer_map(-1.0f, -0.5f, 0.5f, 1.0f, s, false, false, kInner, kEdge, kClip);
    check(!squeezed.on, "(the same piece without its copy texture would be squeezed out of the corner)");
    const LayerMap copyFull = layer_map(-1.0f, 1.0f, -1.0f, 1.0f, s, false, true, kInner, kEdge, kClip);
    check(copyFull.on && near(copyFull.scale, 1.0f) && near(copyFull.offset, 0.0f),
          "a full-frame EFB copy is drawn as stretched, as Utage's edge map draws it");
  }

  // The 16:9 picture: the same rules with the 0.75 squeeze.
  {
    const LayerMap bar = layer_map(-1.0f, 1.0f, 0.71f, 1.0f, s169, false, false, kInner, kEdge, kClip);
    const LayerMap gauge = layer_map(-0.948f, -0.596f, -0.95f, -0.65f, s169, false, false, kInner, kEdge, kClip);
    check(bar.on && near(screen_of(bar, s169, 1.0f), 1.0f) && !gauge.on, "16:9: bars reach the edges, the HUD is squeezed");
  }

  std::printf("%d failure(s)\n", g_failures);
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
