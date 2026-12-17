// Host test of the Proportional HUD arithmetic (aurora/lib/gx/fill2d.hpp): the squeeze B2H's 4:3 2D gets on wide
// pictures, the edge map's continuity, and how the kinds of draw seen in the owner's screenshots and videos come
// out: the HUD squeezed, bars and fades to the edges, a wipe's panel from the screen's edge, a movie pillarboxed,
// a panel past the game's side cut there, and the gallery's pages kept whole (their draws as an OPPO dumped them).
// Build and run: tools/b-fill2d-test/run.sh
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

// B2H's gallery pages, from an OPPO's BASARA_LOG_ORTHO dumps (2026-12-17, squeeze 0.56): one frame of each page's
// draws wider or taller than 0.3, in the order drawn, each with the map the rules gave it before the gallery's rule.
// 'b' a background (the plain fill and its halves, the patterned picture, the turned square behind the strips), 's'
// one of the four slanted strips every page lies on, 'f' the page's frame over the whole frame, 'a' a piece of the
// picture panel at the left (its box, art, stripes, sliding pieces), 'r' a row of the slanted list, 'p' the rest.
struct GalleryDraw {
  float x0, x1, y0, y1;
  bool textured;
  unsigned tev;
  char role;
};

// Profil Karakter (dump 3)
static const GalleryDraw kProfil[] = {
    {-1.000f, 1.000f, -1.000f, 0.000f, false, 1, 'b'},  // map x1.000-0.000
    {-1.000f, 1.000f, 0.000f, 1.000f, false, 1, 'b'},  // map x1.000-0.000
    {-1.045f, -0.446f, -1.566f, 1.111f, true, 2, 's'},  // map x1.354+0.354
    {0.468f, 1.054f, -1.269f, 1.320f, true, 2, 's'},  // map x1.386-0.386
    {-1.256f, 0.305f, -1.319f, 1.552f, true, 2, 'p'},  // map x0.897-0.103
    {-0.203f, 1.358f, -1.552f, 1.319f, true, 2, 'p'},  // map x0.926+0.074
    {-1.814f, 1.815f, -2.073f, 2.073f, true, 1, 'b'},  // map x1.000+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 1, 'b'},  // map x1.000-0.000
    {-0.941f, -0.394f, -1.429f, 1.152f, true, 2, 's'},  // map x1.165+0.238
    {0.442f, 0.989f, -1.161f, 1.420f, true, 2, 's'},  // map x1.375-0.360
    {-0.461f, 0.898f, -0.795f, 0.679f, false, 1, 'p'},  // mid x0.560+0.000
    {-0.684f, 1.043f, -0.116f, 0.152f, true, 2, 'p'},  // map x0.821+0.179
    {-0.562f, 0.859f, -1.259f, -1.080f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.547f, 0.875f, -1.098f, -0.920f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.531f, 0.891f, -0.937f, -0.759f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.516f, 0.906f, -0.777f, -0.598f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.500f, 0.922f, -0.616f, -0.437f, true, 2, 'r'},  // map x0.573+0.006
    {-0.484f, 0.938f, -0.455f, -0.277f, true, 2, 'r'},  // map x0.676+0.056
    {-0.469f, 0.953f, -0.295f, -0.116f, true, 2, 'r'},  // map x0.758+0.093
    {-0.469f, 0.953f, 0.116f, 0.295f, true, 2, 'r'},  // map x0.758+0.093
    {-0.453f, 0.969f, 0.277f, 0.455f, true, 2, 'r'},  // map x0.754+0.088
    {-0.437f, 0.984f, 0.433f, 0.612f, true, 2, 'r'},  // map x0.750+0.083
    {-0.422f, 1.000f, 0.598f, 0.777f, true, 2, 'r'},  // map x0.747+0.079
    {-0.406f, 1.016f, 0.759f, 0.938f, true, 2, 'r'},  // map x0.749+0.077
    {-0.391f, 1.031f, 0.920f, 1.098f, true, 2, 'r'},  // map x0.751+0.074
    {-0.375f, 1.047f, 1.080f, 1.259f, true, 2, 'r'},  // map x0.753+0.072
    {-0.570f, 0.852f, -1.241f, -1.062f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.555f, 0.867f, -1.080f, -0.902f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.539f, 0.883f, -0.920f, -0.741f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.523f, 0.898f, -0.759f, -0.580f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.508f, 0.914f, -0.598f, -0.420f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.492f, 0.930f, -0.437f, -0.259f, true, 2, 'r'},  // map x0.624+0.032
    {-0.477f, 0.945f, -0.277f, -0.098f, true, 2, 'r'},  // map x0.728+0.080
    {-0.477f, 0.945f, 0.134f, 0.312f, true, 2, 'r'},  // map x0.728+0.080
    {-0.461f, 0.961f, 0.295f, 0.473f, true, 2, 'r'},  // map x0.756+0.090
    {-0.445f, 0.977f, 0.455f, 0.634f, true, 2, 'r'},  // map x0.752+0.085
    {-0.430f, 0.992f, 0.616f, 0.795f, true, 2, 'r'},  // map x0.749+0.081
    {-0.414f, 1.008f, 0.777f, 0.955f, true, 2, 'r'},  // map x0.748+0.078
    {-0.398f, 1.023f, 0.938f, 1.116f, true, 2, 'r'},  // map x0.750+0.075
    {-0.383f, 1.039f, 1.098f, 1.277f, true, 2, 'r'},  // map x0.752+0.073
    {-0.465f, -0.074f, -1.214f, -1.089f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.449f, -0.059f, -1.054f, -0.929f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.434f, -0.043f, -0.893f, -0.768f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.418f, -0.027f, -0.732f, -0.607f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.402f, -0.012f, -0.571f, -0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.387f, 0.004f, -0.411f, -0.286f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.371f, 0.020f, -0.250f, -0.125f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.371f, 0.020f, 0.161f, 0.286f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.355f, 0.035f, 0.321f, 0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.340f, 0.051f, 0.482f, 0.607f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.324f, 0.066f, 0.643f, 0.768f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.309f, 0.082f, 0.804f, 0.929f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.293f, 0.098f, 0.964f, 1.089f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.277f, 0.113f, 1.125f, 1.250f, true, 2, 'p'},  // mid x0.560+0.000
    {-1.000f, -0.430f, -0.580f, 0.705f, false, 1, 'a'},  // mid x0.560+0.000
    {-0.961f, -0.437f, -0.598f, 0.723f, true, 2, 'a'},  // mid x0.560+0.000
    {-0.930f, -0.469f, -0.496f, -0.353f, true, 2, 'p'},  // mid x0.560+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 2, 'f'},  // map x1.000+0.000
    {-0.559f, 0.934f, -0.095f, 0.093f, true, 2, 'p'},  // map x0.665+0.058
    {-0.949f, -0.441f, -0.821f, -0.509f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.567f, 0.926f, -0.076f, 0.112f, true, 2, 'p'},  // map x0.604+0.025
    {-0.969f, -0.461f, -0.804f, -0.491f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.456f, -0.046f, -0.048f, 0.083f, true, 2, 'p'},  // mid x0.560+0.000
    {0.020f, 0.449f, 0.670f, 0.812f, true, 2, 'p'},  // mid x0.560+0.000
    {0.902f, 0.965f, -0.446f, 0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.961f, 0.039f, 0.777f, 0.955f, true, 2, 'p'},  // mid x0.560+0.000
    {0.293f, 0.645f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.641f, 0.281f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
};
// Info Jenderal or Film (dump 4)
static const GalleryDraw kJenderal[] = {
    {-1.039f, 1.039f, -1.045f, 1.045f, false, 1, 'b'},  // map x1.000+0.000
    {-1.000f, 1.000f, -1.000f, 0.000f, false, 1, 'b'},  // map x1.000-0.000
    {-1.000f, 1.000f, 0.000f, 1.000f, false, 1, 'b'},  // map x1.000-0.000
    {-1.045f, -0.446f, -1.566f, 1.111f, true, 2, 's'},  // map x1.354+0.354
    {0.468f, 1.054f, -1.269f, 1.320f, true, 2, 's'},  // map x1.386-0.386
    {-1.256f, 0.305f, -1.319f, 1.552f, true, 2, 'p'},  // map x0.897-0.103
    {-0.203f, 1.358f, -1.552f, 1.319f, true, 2, 'p'},  // map x0.926+0.074
    {-1.814f, 1.815f, -2.073f, 2.073f, true, 1, 'b'},  // map x1.000+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 1, 'b'},  // map x1.000-0.000
    {-0.941f, -0.394f, -1.429f, 1.152f, true, 2, 's'},  // map x1.165+0.238
    {0.442f, 0.989f, -1.161f, 1.420f, true, 2, 's'},  // map x1.375-0.360
    {-0.461f, 0.898f, -0.795f, 0.679f, false, 1, 'p'},  // mid x0.560+0.000
    {-0.410f, 1.043f, -0.116f, 0.152f, true, 2, 'p'},  // map x0.762+0.083
    {-0.263f, 0.964f, 0.223f, 0.402f, true, 2, 'r'},  // map x0.682+0.032
    {-0.247f, 0.979f, 0.384f, 0.562f, true, 2, 'r'},  // map x0.679+0.029
    {-0.232f, 0.995f, 0.545f, 0.723f, true, 2, 'r'},  // map x0.677+0.027
    {-0.216f, 1.010f, 0.705f, 0.884f, true, 2, 'r'},  // map x0.677+0.025
    {-0.201f, 1.026f, 0.866f, 1.045f, true, 2, 'r'},  // map x0.679+0.024
    {-0.185f, 1.042f, 1.027f, 1.205f, true, 2, 'r'},  // map x0.680+0.022
    {-0.180f, 1.047f, 1.080f, 1.259f, true, 2, 'r'},  // map x0.681+0.022
    {-0.341f, 0.885f, -1.152f, -0.973f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.326f, 0.901f, -0.991f, -0.812f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.320f, 0.906f, -0.830f, -0.652f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.310f, 0.917f, -0.670f, -0.491f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.294f, 0.932f, -0.509f, -0.330f, true, 2, 'r'},  // map x0.611+0.015
    {-0.279f, 0.948f, -0.348f, -0.170f, true, 2, 'r'},  // map x0.675+0.032
    {-0.271f, 0.956f, 0.241f, 0.420f, true, 2, 'r'},  // map x0.683+0.033
    {-0.255f, 0.971f, 0.402f, 0.580f, true, 2, 'r'},  // map x0.681+0.031
    {-0.240f, 0.987f, 0.562f, 0.741f, true, 2, 'r'},  // map x0.678+0.028
    {-0.224f, 1.003f, 0.723f, 0.902f, true, 2, 'r'},  // map x0.677+0.026
    {-0.208f, 1.018f, 0.884f, 1.062f, true, 2, 'r'},  // map x0.678+0.025
    {-0.193f, 1.034f, 1.045f, 1.223f, true, 2, 'r'},  // map x0.680+0.023
    {-0.187f, 1.039f, 1.098f, 1.277f, true, 2, 'r'},  // map x0.680+0.022
    {-0.349f, 0.878f, -1.134f, -0.955f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.333f, 0.893f, -0.973f, -0.795f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.328f, 0.898f, -0.812f, -0.634f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.318f, 0.909f, -0.652f, -0.473f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.302f, 0.924f, -0.491f, -0.312f, true, 2, 'r'},  // map x0.579+0.006
    {-0.286f, 0.940f, -0.330f, -0.152f, true, 2, 'r'},  // map x0.643+0.024
    {-1.000f, -0.273f, -0.580f, 0.705f, false, 1, 'a'},  // mid x0.560+0.000
    {-1.856f, -0.277f, -0.281f, 0.821f, true, 2, 'a'},  // cut x0.560+0.000
    {-1.871f, -0.293f, -0.893f, 0.210f, true, 2, 'a'},  // cut x0.560+0.000
    {-2.615f, -0.267f, 0.329f, 0.644f, true, 2, 'a'},  // map x1.160+0.160
    {-1.835f, -0.269f, -0.685f, -0.386f, true, 2, 'a'},  // map x1.047+0.131
    {-2.540f, -0.272f, 0.419f, 0.643f, true, 2, 'a'},  // map x1.164+0.164
    {-2.528f, -0.260f, -0.429f, -0.205f, true, 2, 'a'},  // map x1.155+0.155
    {-0.938f, -0.312f, -0.768f, 0.750f, true, 2, 'a'},  // map x0.580+0.006
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 2, 'f'},  // map x1.000+0.000
    {-0.327f, 0.940f, -0.161f, 0.023f, true, 2, 'p'},  // map x0.657+0.031
    {-0.300f, 0.947f, 0.046f, 0.227f, true, 2, 'r'},  // map x0.679+0.036
    {-0.902f, -0.340f, -0.804f, -0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.335f, 0.932f, -0.143f, 0.042f, true, 2, 'p'},  // map x0.619+0.020
    {-0.308f, 0.939f, 0.064f, 0.246f, true, 2, 'r'},  // map x0.644+0.026
    {-0.922f, -0.359f, -0.786f, -0.429f, true, 2, 'p'},  // mid x0.560+0.000
    {0.902f, 0.965f, -0.446f, 0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 2, 'f'},  // map x1.000+0.000
    {-0.922f, -0.422f, 0.777f, 0.955f, true, 2, 'p'},  // mid x0.560+0.000
    {0.020f, 0.449f, 0.670f, 0.812f, true, 2, 'p'},  // mid x0.560+0.000
    {0.293f, 0.645f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.641f, 0.281f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
};
// Info Pertempuran (dump 6)
static const GalleryDraw kPertempuran[] = {
    {-1.039f, 1.039f, -1.045f, 1.045f, false, 1, 'b'},  // map x1.000+0.000
    {-1.000f, -0.273f, -0.580f, 0.705f, false, 1, 'a'},  // mid x0.560+0.000
    {-1.000f, 1.000f, -1.000f, 0.009f, true, 2, 'b'},  // map x1.000-0.000
    {-1.000f, 1.000f, -0.013f, 1.000f, true, 2, 'b'},  // map x1.000-0.000
    {-1.256f, 0.305f, -1.319f, 1.552f, true, 2, 'p'},  // map x0.897-0.103
    {-0.203f, 1.358f, -1.552f, 1.319f, true, 2, 'p'},  // map x0.926+0.074
    {-1.045f, -0.446f, -1.566f, 1.111f, true, 2, 's'},  // map x1.354+0.354
    {0.468f, 1.054f, -1.269f, 1.320f, true, 2, 's'},  // map x1.386-0.386
    {-0.941f, -0.394f, -1.429f, 1.152f, true, 2, 's'},  // map x1.165+0.238
    {0.442f, 0.989f, -1.161f, 1.420f, true, 2, 's'},  // map x1.375-0.360
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 1, 'b'},  // map x1.000-0.000
    {-1.814f, 1.815f, -2.073f, 2.073f, true, 1, 'b'},  // map x1.000+0.000
    {-0.938f, -0.289f, 0.107f, 0.705f, true, 1, 'a'},  // mid x0.560+0.000
    {-0.297f, 1.063f, -0.795f, 0.679f, false, 1, 'p'},  // cut x0.560+0.000
    {-0.293f, 1.160f, -0.116f, 0.152f, true, 2, 'p'},  // map x0.780+0.064
    {-0.276f, 0.951f, -0.321f, -0.143f, true, 2, 'r'},  // map x0.684+0.034
    {-0.260f, 0.966f, 0.250f, 0.429f, true, 2, 'r'},  // map x0.681+0.032
    {-0.245f, 0.982f, 0.411f, 0.589f, true, 2, 'r'},  // map x0.679+0.029
    {-0.229f, 0.997f, 0.571f, 0.750f, true, 2, 'r'},  // map x0.677+0.027
    {-0.214f, 1.013f, 0.732f, 0.911f, true, 2, 'r'},  // map x0.678+0.025
    {-0.198f, 1.029f, 0.893f, 1.071f, true, 2, 'r'},  // map x0.679+0.024
    {-0.182f, 1.044f, 1.054f, 1.232f, true, 2, 'r'},  // map x0.681+0.022
    {-0.180f, 1.047f, 1.080f, 1.259f, true, 2, 'r'},  // map x0.681+0.022
    {-0.339f, 0.888f, -1.125f, -0.946f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.323f, 0.904f, -0.964f, -0.786f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.320f, 0.906f, -0.804f, -0.625f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.307f, 0.919f, -0.643f, -0.464f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.292f, 0.935f, -0.482f, -0.304f, true, 2, 'r'},  // map x0.622+0.018
    {-0.284f, 0.943f, -0.304f, -0.125f, true, 2, 'r'},  // map x0.654+0.027
    {-0.268f, 0.958f, 0.268f, 0.446f, true, 2, 'r'},  // map x0.683+0.033
    {-0.253f, 0.974f, 0.429f, 0.607f, true, 2, 'r'},  // map x0.680+0.030
    {-0.237f, 0.990f, 0.589f, 0.768f, true, 2, 'r'},  // map x0.678+0.028
    {-0.221f, 1.005f, 0.750f, 0.929f, true, 2, 'r'},  // map x0.677+0.026
    {-0.206f, 1.021f, 0.911f, 1.089f, true, 2, 'r'},  // map x0.678+0.024
    {-0.190f, 1.036f, 1.071f, 1.250f, true, 2, 'r'},  // map x0.680+0.023
    {-0.187f, 1.039f, 1.098f, 1.277f, true, 2, 'r'},  // map x0.680+0.022
    {-0.346f, 0.880f, -1.107f, -0.929f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.331f, 0.896f, -0.946f, -0.768f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.328f, 0.898f, -0.786f, -0.607f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.315f, 0.911f, -0.625f, -0.446f, true, 2, 'r'},  // mid x0.560+0.000
    {-0.299f, 0.927f, -0.464f, -0.286f, true, 2, 'r'},  // map x0.589+0.009
    {-0.953f, -0.285f, -0.857f, 0.058f, true, 1, 'a'},  // mid x0.560+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 2, 'f'},  // map x1.000+0.000
    {-0.340f, 0.937f, -0.128f, 0.058f, true, 2, 'p'},  // map x0.644+0.029
    {-0.287f, 0.950f, 0.081f, 0.261f, true, 2, 'r'},  // map x0.688+0.037
    {-0.348f, 0.929f, -0.109f, 0.077f, true, 2, 'p'},  // map x0.605+0.016
    {-0.295f, 0.942f, 0.099f, 0.279f, true, 2, 'r'},  // map x0.655+0.028
    {-1.129f, -0.145f, -0.954f, 0.025f, true, 2, 'a'},  // cut x0.560+0.000
    {-1.144f, -0.160f, -0.941f, 0.039f, true, 2, 'a'},  // cut x0.560+0.000
    {-1.000f, 1.000f, -1.000f, 1.000f, true, 2, 'f'},  // map x1.000+0.000
    {0.020f, 0.449f, 0.670f, 0.812f, true, 2, 'p'},  // mid x0.560+0.000
    {0.902f, 0.965f, -0.446f, 0.446f, true, 2, 'p'},  // mid x0.560+0.000
    {0.293f, 0.645f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.641f, 0.281f, -0.991f, -0.848f, true, 2, 'p'},  // mid x0.560+0.000
    {-0.961f, 0.039f, 0.777f, 0.955f, true, 2, 'p'},  // mid x0.560+0.000
};

// What fill2d_screen_layer (command_processor.cpp) gives a draw that is neither a movie nor an EFB copy: the rules,
// a 448-line page's squeeze, and on a gallery page the gallery's.
static LayerMap screen_layer(const GalleryDraw& d, float s, bool gallery) {
  LayerMap m = layer_map(d.x0, d.x1, d.y0, d.y1, s, false, false, kInner, kEdge, kClip);
  if (page_448(d.x0, d.x1, d.y0, d.y1, d.textured)) {
    m = {};
    m.clip = d.x0 < -kClip || d.x1 > kClip;
  }
  return gallery ? gallery_layer(m, d.x0, d.x1, d.y0, d.y1, d.textured, d.tev, kClip) : m;
}

// A gallery page as fill2d_screen_layer draws it: in its first frame from its first strip on, in the next frames whole.
template <size_t N>
static void check_gallery_page(const char* page, const GalleryDraw (&draws)[N], float s) {
  char what[256];
  const auto say = [&](const char* text) {
    std::snprintf(what, sizeof what, "%s (squeeze %.2f): %s", page, s, text);
    return what;
  };
  bool strips = true, rowsOn = false, rowsOff = false, frameOn = false;
  bool squeezed = true, cut = true, backgrounds = true, firstFrame = true;
  bool active = false;
  for (const GalleryDraw& d : draws) {
    const bool strip = gallery_strip(d.x0, d.x1, d.y0, d.y1, d.textured);
    strips = strips && strip == (d.role == 's');
    const LayerMap before = screen_layer(d, s, false);
    rowsOn = rowsOn || (d.role == 'r' && before.on);
    rowsOff = rowsOff || (d.role == 'r' && !before.on);
    frameOn = frameOn || (d.role == 'f' && before.on);
    active = active || strip;
    const LayerMap first = screen_layer(d, s, active);
    const LayerMap m = screen_layer(d, s, true);
    if (d.role == 'b') {
      backgrounds = backgrounds && m.on && before.on && near(m.scale, before.scale) &&
                    near(m.offset, before.offset) && near(screen_of(m, s, -1.0f), -1.0f) &&
                    near(screen_of(m, s, 1.0f), 1.0f);
    } else {
      squeezed = squeezed && !m.on;
      cut = cut && m.clip == (d.x0 < -kClip || d.x1 > kClip);
      firstFrame = firstFrame && (!active || !first.on);
    }
  }
  check(strips, say("exactly its four slanted strips are taken for the gallery's"));
  check(rowsOn && rowsOff && frameOn,
        say("(the rules alone mapped some rows, kept others squeezed and mapped its frame)"));
  check(squeezed, say("every layer but the backgrounds keeps the squeeze, its frame and all its rows too"));
  check(cut, say("a layer reaching past the game's side is cut there"));
  check(backgrounds, say("its backgrounds still reach the screen's edges"));
  check(firstFrame, say("in its first frame the layers from its first strip on keep the squeeze"));
}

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

  // The gallery's pages (Profil Karakter, Info Jenderal or Film, Info Pertempuran), on the OPPO's picture and on 16:9.
  {
    const float sOppo = 1.2444f / 2.221f;
    for (const float sq : {sOppo, s169}) {
      check_gallery_page("Profil Karakter", kProfil, sq);
      check_gallery_page("Info Jenderal", kJenderal, sq);
      check_gallery_page("Info Pertempuran", kPertempuran, sq);
    }
    // Info Jenderal's picture panel: the window its frame leaves for it (x -0.933..-0.300, where the stretched frame
    // left it on a Poco's recording) and the box, art, stripes and sliding pieces under it land together.
    const GalleryDraw* frame = nullptr;
    for (const GalleryDraw& d : kJenderal) {
      if (frame == nullptr && d.role == 'f') {
        frame = &d;
      }
    }
    bool together = frame != nullptr, apart = false;
    for (const GalleryDraw& d : kJenderal) {
      if (d.role != 'a' || frame == nullptr) {
        continue;
      }
      for (const float x : {-0.933f, -0.300f}) {
        together = together && near(screen_of(screen_layer(d, sOppo, true), sOppo, x),
                                    screen_of(screen_layer(*frame, sOppo, true), sOppo, x));
        apart = apart || std::fabs(screen_of(screen_layer(d, sOppo, false), sOppo, x) -
                                   screen_of(screen_layer(*frame, sOppo, false), sOppo, x)) > 0.05f;
      }
    }
    check(apart, "(the rules alone put Info Jenderal's panel window off its art: the frame stretched, the art not)");
    check(together, "Info Jenderal's panel window lands on its box, art, stripes and sliding pieces");
    // What a page's background is: a plain fill, a picture of one stage, the halves, the turned square; not the
    // page's frame (two stages over the whole frame), a band across the page or the list's highlight bar.
    check(!gallery_background(-1.0f, 1.0f, -1.0f, 1.0f, true, 2) &&
              gallery_background(-1.0f, 1.0f, -1.0f, 1.0f, true, 1) &&
              gallery_background(-1.0f, 1.0f, -1.0f, 1.0f, false, 1),
          "on a gallery page its frame is no background; a one-stage picture or a plain fill there is");
    check(gallery_background(-1.0f, 1.0f, -1.0f, 0.009f, true, 3) &&
              gallery_background(-1.814f, 1.815f, -2.073f, 2.073f, true, 2),
          "the textured halves and the turned square behind the strips are backgrounds whatever their stages");
    check(!gallery_background(-1.0f, 1.0f, -0.884f, -0.518f, true, 2) &&
              !gallery_background(-0.684f, 1.043f, -0.116f, 0.152f, true, 2),
          "a band across the page and the list's highlight bar are no backgrounds");
    // No draw of the other screens tested here, nor of the OPPO's other dumps, is taken for a gallery strip: the HUD,
    // bars, fades, bands, wipes, the character select's halves and pages, Cerita Gaiden's panels, the loot board, a
    // panel and a rod past the side, the screen of scrolling columns (y -11.232..-2), a battle's banner pieces.
    const float others[][4] = {
        {-0.948f, -0.596f, -0.95f, -0.65f},  {0.70f, 0.94f, 0.2f, 0.95f},         {-1.0f, 1.0f, 0.71f, 1.0f},
        {-1.0f, 1.0f, -1.0f, 1.0f},          {-0.97f, 0.97f, -0.1f, 0.1f},        {-0.73f, 0.62f, -0.6f, -0.35f},
        {-1.0f, -0.1f, -1.0f, 1.0f},         {0.0f, 1.0f, 0.5f, 0.7f},            {0.0f, 1.0f, -1.0f, 1.0f},
        {-1.0f, 0.0f, -1.0f, 1.0f},          {-1.0f, 1.0f, -1.2857f, 1.0f},       {1.0f, 1.781f, -1.286f, 1.0f},
        {0.555f, 1.055f, -1.348f, 0.938f},   {-1.051f, -0.514f, -0.892f, 1.366f}, {-1.0f, 1.0f, -1.143f, 1.143f},
        {-0.075f, 1.101f, -0.538f, 0.968f},  {-0.094f, 1.0f, -0.536f, 0.714f},    {0.85f, 1.30f, -0.6f, 0.6f},
        {-0.5f, 1.4f, -0.05f, 0.05f},        {-1.0f, 1.0f, -11.232f, -2.0f},      {-0.814f, -0.248f, -0.125f, 0.330f},
        {-1.204f, 0.611f, -0.763f, -0.228f}, {-0.433f, 1.480f, -0.060f, 0.140f}};
    bool none = true;
    for (const auto& o : others) {
      none = none && !gallery_strip(o[0], o[1], o[2], o[3], true);
    }
    check(none, "no draw of another screen tested here is taken for a gallery strip");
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
