// Proportional HUD's world-anchored 2D (Config.toml fill_2d): enemies' gauges over their heads, generals' name plates
// and the score popups land over their characters again.
//
// The HUD ("cockpit") projects a character's position once, through 80053BF0 (GXProject 80384F30 from the camera's
// matrices, x and y times 8/7: units of a 512x448 2D), culls the point against the camera's rect (cam +0xD9C..+0xDA8,
// 0..512 across) and stores it in an anchor node. Each part of the gauge or plate is drawn relative to that node
// (8015EE70 setAnchor: part +0x1BC; 8015EE78 and the copy inlined in 8015F210 add the node's +0x154/+0x158 to the
// part's quad). The camera is wide (Real Widescreen), so the point is right in the wide picture; but aurora's Fill 2D
// squeezes all 2D toward the middle by s = shape / picture (0.56 on 20:9) so the HUD keeps its 4:3 shape, and an enemy
// near the side had its gauge toward the middle, off it, as if it had none (a vivo's pgo8 video, a Poco's pgo9b
// recording, 2026-12-16). After the cull, each anchor x moves out to 256 + (x - 256) / s: the squeeze puts it back over
// the character, while the parts keep their squeezed offsets from it and their size, and the cull its true point.
// Aurora leaves those draws uncut at the 4:3 band (gx_transform.cpp marks their view, 80053DC4 mode 1).
//
// Each store is moved right before the next call its function makes, so once per projection:
//   cCockpitEnemy (8005C864): 8005C6B4 stores the slot's +0x164 and returns 1, then the call of 80130798 returns to
//     8005C93C, r31 = slot + 4.
//   cCockpitNagure (8006C50C): the entry's +0x164, then its parts' "show" (vtable +0xC: 8015D7B4 or 80161280, by bctrl)
//     return to 8006C698 one by one, r28 = 0 the first time.
//   cCockpitScorePopup::init (8007F5D0): this +0x174 (its slide, 8007FA88, adds to it later), then the call of
//     80057150 returns to 8007F7E4, r28 = this.
// The split screen's halves are the top and bottom at the full width, so the middle is x = 256 in both. Effects drawn
// at projected points (cEFF, from 80053CB0) are not moved, and neither are the screen effects on EFB copies, which
// aurora draws unsqueezed (80350394, 8035289C).
#include "cockpit.h"

#include "memory.h"
#include "ppc_runtime.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace {

constexpr uint32_t kEnemyAnchorReturn = 0x8005C93Cu;
constexpr uint32_t kNagureShowReturn = 0x8006C698u;
constexpr uint32_t kScorePopupReturn = 0x8007F7E4u;
constexpr float kMiddle = 256.0f;  // of the 512-unit 2D the cockpit projects into

// 1 / s: picture / shape under Fill 2D, else 1 (nothing moves).
std::atomic<float> g_outward{1.0f};

void MoveOut(uint32_t addr) {
    const float outward = g_outward.load(std::memory_order_relaxed);
    if (outward == 1.0f) {
        return;
    }
    uint32_t bits = 0;
    if (!Memory::TryRead32(addr, bits)) {
        return;
    }
    float x = 0.0f;
    std::memcpy(&x, &bits, sizeof(x));
    x = kMiddle + (x - kMiddle) * outward;
    std::memcpy(&bits, &x, sizeof(bits));
    Memory::TryWrite32(addr, bits);
}

} // namespace

void BasaraCockpit_SetFill2D(float picture, float shape) {
    g_outward.store(shape > 0.0f && picture > shape + 0.01f ? picture / shape : 1.0f, std::memory_order_relaxed);
}

void BasaraCockpit_BeforeEnemyAnchorUse(CpuContext* ctx) {
    if (ctx->lr == kEnemyAnchorReturn) {
        MoveOut(ctx->gpr[31] + 0x160u);
    }
}

void BasaraCockpit_BeforePartShow(CpuContext* ctx) {
    if (ctx->lr == kNagureShowReturn && ctx->gpr[28] == 0) {
        MoveOut(ctx->gpr[29] + 0x164u);
    }
}

void BasaraCockpit_BeforeScorePopupPart(CpuContext* ctx) {
    if (ctx->lr == kScorePopupReturn) {
        MoveOut(ctx->gpr[28] + 0x174u);
    }
}
