// Proportional HUD's world-anchored 2D (Config.toml fill_2d): enemies' gauges over their heads and generals' name
// plates land over their characters again.
//
// The HUD ("cockpit") projects a character's position once, through 80053BF0 (GXProject 80384F30 from the camera's
// matrices, x and y times 8/7: units of a 512x448 2D), culls the point against the camera's rect (cam +0xD9C..+0xDA8,
// 0..512 across) and stores it in an anchor node (cCockpitEnemy 8005C6B4: its slot's +0x164; cCockpitNagure 8006C50C:
// its entry's +0x164). Each part of the gauge or plate is drawn relative to its node (8015EE70 setAnchor: part +0x1BC;
// 8015EE78 and the copy inlined in 8015F210 add the node's +0x154/+0x158 to the part's quad), in the camera-rect 2D
// view (part +0x1FA 1 or 2; the HUD proper 0). The camera is wide (Real Widescreen), so the point is right in the wide
// picture; but aurora's Fill 2D squeezes all 2D toward the middle by s = shape / picture (0.56 on 20:9) so the HUD
// keeps its 4:3 shape, and an enemy near the side had its gauge toward the middle, off it, as if it had none (a vivo's
// pgo8 video, a Poco's pgo9b recording, 2026-12-16). Each anchor x moves out to 256 + (x - 256) / s: the squeeze puts
// it back over the character, while the parts keep their squeezed offsets from it and their size, and the cull keeps
// the true point. Aurora leaves those draws uncut at the 4:3 band (gx_transform.cpp marks their view, 80053DC4 mode 1).
//
// When: every frame the cockpit shows the parts of what passed the cull, after storing the anchor: the static show
// 8015D858 (+0x1F1 = +0x1F2, 108 callers, cCockpitEnemy's at 8005CA14) and the parts' "show" vtable +0xC (8015D7B4,
// 80161280, cCockpitNagure by bctrl), r3 the part. A static call hands over only the volatile registers (the
// translator keeps r14..r31 and lr in locals), so the part in r3 is the one thing to go by. Several parts share an
// anchor: the x written here is kept per node, and a node whose x still reads that value was moved already; the cull
// stores a fresh x every frame. Not in split screen (80560130 bit 0x20), where each player's own HUD may use the same
// views; the gauges there stay where they were.
#include "cockpit.h"

#include "memory.h"
#include "ppc_runtime.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace {

constexpr uint32_t kModeFlags = 0x80560130u;  // bit 0x20: split screen (802BFB8C)
constexpr float kMiddle = 256.0f;            // of the 512-unit 2D the cockpit projects into

// 1 / s: picture / shape under Fill 2D, else 1 (nothing moves).
std::atomic<float> g_outward{1.0f};

// The x last written per anchor node, by node address: a direct-mapped table, the cockpit's 30 enemy slots and the
// markers' 26 entries in 256 lines. Guest code only, one guest thread at a time.
struct Moved {
    uint32_t node = 0;
    uint32_t bits = 0;
};
std::array<Moved, 256> g_moved{};

} // namespace

void BasaraCockpit_SetFill2D(float picture, float shape) {
    g_outward.store(shape > 0.0f && picture > shape + 0.01f ? picture / shape : 1.0f, std::memory_order_relaxed);
}

void BasaraCockpit_BeforePartShow(CpuContext* ctx) {
    const float outward = g_outward.load(std::memory_order_relaxed);
    if (outward == 1.0f) {
        return;
    }
    const uint32_t part = ctx->gpr[3];
    uint32_t view = 0;
    uint32_t node = 0;
    uint32_t flags = 0;
    // +0x1F8 holds +0x1FA in its low half (big-endian word): 1 or 2 is the camera-rect view of player 1 or 2.
    if (!Memory::TryRead32(part + 0x1F8u, view) || ((view & 0xFFFFu) >> 8) - 1u > 1u ||
        !Memory::TryRead32(part + 0x1BCu, node) || node == 0 || !Memory::TryRead32(kModeFlags, flags) ||
        (flags & 0x20u) != 0) {
        return;
    }
    uint32_t bits = 0;
    if (!Memory::TryRead32(node + 0x154u, bits)) {
        return;
    }
    Moved& moved = g_moved[(node >> 4) & 0xFFu];
    if (moved.node == node && moved.bits == bits) {
        return;
    }
    float x = 0.0f;
    std::memcpy(&x, &bits, sizeof(x));
    x = kMiddle + (x - kMiddle) * outward;
    std::memcpy(&bits, &x, sizeof(bits));
    if (Memory::TryWrite32(node + 0x154u, bits)) {
        moved = {node, bits};
    }
}
