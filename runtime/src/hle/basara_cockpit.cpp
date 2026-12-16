// Proportional HUD's world-anchored 2D (Config.toml fill_2d): enemies' gauges over their heads, generals' name plates
// and the effects drawn at projected points (an item's glow, sparks) land over their characters again.
//
// The HUD ("cockpit") projects a character's position once, through 80053BF0 (GXProject 80384F30 from the camera's
// matrices, x and y times 8/7: units of a 512x448 2D), culls the point against the camera's rect (cam +0xD9C..+0xDA8,
// 0..512 across) and stores it in an anchor node (cCockpitEnemy 8005C6B4: its slot's +0x164; cCockpitNagure 8006C50C:
// its entry's +0x164). Each part of the gauge or plate is placed relative to its node (8015EE70 setAnchor: part
// +0x1BC) in the camera-rect 2D view (part +0x1FA 1 or 2; the HUD proper 0). The camera is wide (Real Widescreen), so
// the point is right in the wide picture; but aurora's Fill 2D squeezes all 2D toward the middle by s = shape /
// picture (0.56 on 20:9) so the HUD keeps its 4:3 shape, and an enemy near the side had its gauge toward the middle,
// off it, as if it had none (a vivo's pgo8 video, a Poco's pgo9b recording, 2026-12-16). Each anchor x moves out to
// 256 + (x - 256) / s: the squeeze puts it back over the character, while the parts keep their squeezed offsets from it
// and their size, and the cull keeps the true point.
//
// Where: right before the node is added to the part's quad, 8015EE78 (4 callers) and 8015F210 (which has its own copy
// of that code; 8015F1B8 and 8 more callers), r3 the part. Both are real calls in the translated code. The parts' show
// 8015D858, three instructions, is inlined at its 108 call sites, so a hook there never ran (pgo12), and a static call
// hands over only the volatile registers (the translator keeps r14..r31 and lr in locals): the part in r3 is the thing
// to go by. Several parts share a node: the x written here is kept per node, and a node whose x still reads that value
// was moved already; the cull stores a fresh x every frame. Not in split screen (80560130 bit 0x20), where each
// player's own HUD may use the same views.
//
// Aurora is told, in the FIFO's order, which world-view draws are such anchored parts (GXSetFill2DWorld 2 and 3): the
// part draws 8015DF70 / 8015E434 (r3 the part) mark theirs, and the effects' view setter 800A0C58 (a cEFF sprite, from
// 80053CB0's 448x392 projection) clears the mark. Aurora keeps an anchored part squeezed and uncut (the runtime moved
// it) and centres any other small world-view draw at its unsqueezed point, at its squeezed size: an item's glow or a
// spark sits on its character, round.
#include "cockpit.h"

#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <dolphin/gx/GXAurora.h>

#include <array>
#include <atomic>
#include <chrono>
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
bool g_anchoredSent = false;
uint64_t g_moves = 0;
uint64_t g_anchoredDraws = 0;
std::chrono::steady_clock::time_point g_lastLog{};

// The node of a part in the camera-rect view, or 0 (a HUD part, no anchor, split screen).
uint32_t WorldNode(uint32_t part) {
    uint32_t view = 0;
    uint32_t node = 0;
    uint32_t flags = 0;
    // +0x1F8 holds +0x1FA in the low half of its big-endian word: 1 or 2 is the camera-rect view of player 1 or 2.
    if (!Memory::TryRead32(part + 0x1F8u, view) || ((view & 0xFFFFu) >> 8) - 1u > 1u ||
        !Memory::TryRead32(part + 0x1BCu, node) || !Memory::TryRead32(kModeFlags, flags) || (flags & 0x20u) != 0) {
        return 0;
    }
    return node;
}

void LogNow() {
    const auto now = std::chrono::steady_clock::now();
    if (now - g_lastLog < std::chrono::seconds(30)) {
        return;
    }
    g_lastLog = now;
    RT_LOGF(RT_TAG_VI, "proportional HUD: %llu anchors moved out, %llu anchored part draws (x%.3f)\n",
            static_cast<unsigned long long>(g_moves), static_cast<unsigned long long>(g_anchoredDraws),
            g_outward.load(std::memory_order_relaxed));
}

} // namespace

void BasaraCockpit_SetFill2D(float picture, float shape) {
    g_outward.store(shape > 0.0f && picture > shape + 0.01f ? picture / shape : 1.0f, std::memory_order_relaxed);
}

void BasaraCockpit_BeforeAnchorApply(CpuContext* ctx) {
    const float outward = g_outward.load(std::memory_order_relaxed);
    if (outward == 1.0f) {
        return;
    }
    const uint32_t node = WorldNode(ctx->gpr[3]);
    uint32_t bits = 0;
    if (node == 0 || !Memory::TryRead32(node + 0x154u, bits)) {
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
        ++g_moves;
        LogNow();
    }
}

void BasaraCockpit_BeforePartDraw(CpuContext* ctx) {
    const bool anchored = g_outward.load(std::memory_order_relaxed) != 1.0f && WorldNode(ctx->gpr[3]) != 0;
    g_anchoredDraws += anchored ? 1u : 0u;
    if (anchored != g_anchoredSent) {
        g_anchoredSent = anchored;
        GXSetFill2DWorld(anchored ? 2 : 3);
    }
}

void BasaraCockpit_BeforeEffectView(CpuContext*) {
    if (g_anchoredSent) {
        g_anchoredSent = false;
        GXSetFill2DWorld(3);
    }
}

// Save states (hle/savestate/savestate_b2h.cpp): after a load the anchor nodes are the loaded session's, so the
// table of x values last written per node starts over (a node holding the bits written before would be skipped).
void BasaraCockpit_SaveStateReset() {
    g_moved.fill(Moved{});
}
