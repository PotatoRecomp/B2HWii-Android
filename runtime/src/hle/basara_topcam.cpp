// Top-down battle camera (Settings > Controls > Camera > Top-Down Camera, Experimental): the battle seen from above,
// as in Diablo, keeping the game camera's heading so the stick still moves the character the way the screen shows.
// SB3Utage's hle/utage_topcam.cpp, for this game's camera.
//
// The camera (a heap object per player: SDA 806626A0, and 806626A4 for player 2 in split screen, 80560130 bit 0x20)
// is updated once a frame by 8004FE9C (from 802BFB98..B0). Its logic (8004F174, battle mode +0xC3C 0 in 800510FC)
// moves the eye +0xAEC and the target +0xACC, 16 units above the followed character (+0x960, position +4; the
// target height +0x130) and 61 behind it (+0x124, 8004BF50). Then 8004FF18 builds the view matrix +0xA7C through
// the lookAt wrapper 802BF3AC (r3 the matrix, r4 the eye, r5 the up +0xBF0, r6 the target; it negates the up into
// its own frame for C_MTXLookAt 80365D70, the game's up being (0,-1,0)), 8004FF48 the projection +0xA2C through
// the perspective wrapper 802BF3F4 (f1 fovY +0xC30, f8 near 2.0, the far 16777215 at the caller's sp+8), and
// 8004FF58 their product +0x620. Drawing (802B8E3C, 802B92A8, 80358FA8: view x model) and the HUD's world-to-screen
// read those matrices of cameras[SDA 806626A8].
//
// Both calls go through ApplyRuntimeCallOptions (abi_bridge.h), as the camera distance cheat's does: no translator
// change. For the battle camera (mode 0, no script event +0x24, no special-move shot +0x9B4) the lookAt gets an eye
// above the character instead: the character's middle in the centre, the eye pulled back along the camera's heading
// and raised to the chosen pitch, written into 8004FE9C's own frame (sp+0x40..0x5F, its temporaries, consumed by
// the time of the call). The camera's fields stay the game's (its logic, collision, LAN and save states see the
// usual camera); the matrices are built from them again at every update. Cutscenes, the stage intro (mode 5) and
// special-move shots cut back to the game's camera at once; turning it on or off eases over 0.3 s. Not in a LAN
// session (Cheats::Available).
// Roofs, gates and high walls between the eye and the character would hide the character from up there, so the
// camera cuts them away as top-down games do: the perspective gets its near plane moved up to kCutHeight above the
// point looked at (short of the ground at the bottom of the picture, CutNear). Nothing nearer to the eye than that
// is drawn; the character, the ground and the people on it stay. GX fog, given the game's own near and far, thins
// out with it. The game wakes soldiers by its camera's view (display_settings.cpp, Real Widescreen), so the ones
// around the character wake instead of the ones ahead of the game's camera: one more reason it stays out of LAN play.
// Units are about 10 cm (the target height 16, the camera 61 away): the levels are SB3Utage's (1 m = 100 units
// there) at a tenth. The game's own culling of the map's cells (80343CE8 for the props, 80290ADC for the soldiers in
// them) follows the game's eye and heading, not the matrices: the 34 cells of 200 units it keeps reach one cell
// behind the eye and four ahead, three to each side, and a cell counts when within 47 degrees of a point 200 units
// behind the eye (this+0x14 0.68). The top-down view, centred on the character 61 units ahead of that eye, shows a
// few hundred units around it (fovY 40, the High level about 175 x 300 units on the ground), inside those cells.
// PC: BASARA_TOPCAM=0..3 (off and the levels below) or BASARA_TOPCAM=pitch,distance (degrees, battle units);
// BASARA_TOPCAM_CUT=height (battle units above the point looked at, 0 = no cutaway).
#include "topcam.h"

#include "cheats.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr uint32_t kCameras = 0x806626A0u;            // SDA: player 1's camera, player 2's at +4
constexpr uint32_t kModeFlags = 0x80560130u;          // bit 0x20: split screen (802BFB8C)
constexpr uint32_t kLookAtReturn = 0x8004FF1Cu;       // 8004FE9C's call of the lookAt wrapper 802BF3AC
constexpr uint32_t kPerspectiveReturn = 0x8004FF4Cu;  // and of the perspective wrapper 802BF3F4
// Camera fields.
constexpr uint32_t kEvent = 0x24u, kFollowed = 0x960u, kSpecial = 0x9B4u, kProjection = 0xA2Cu, kView = 0xA7Cu,
                   kTarget = 0xACCu, kEye = 0xAECu, kUp = 0xBF0u, kFov = 0xC30u, kMode = 0xC3Cu;
// Where the lookAt's eye and target go: 8004FE9C's frame, whose temporaries at sp+0x10..0x67 (the rolled up vector,
// the quaternion and its matrix) are used up before 8004FF18 and not read after it.
constexpr uint32_t kFrameEye = 0x40u, kFrameTarget = 0x50u;

constexpr float kBlendSeconds = 0.3f;
constexpr float kPlayerHeight = 10.0f;  // the point looked at: the character's middle, not the feet
constexpr float kCutHeight = 40.0f;     // the cutaway: nothing drawn this far above that point, toward the eye
// The followed character's position is used when it is this close to the game's own target (16 above it, and a
// little ahead while running); else the camera follows something else, and the target stays the centre.
constexpr float kFollowedReach = 400.0f;

struct Level {
    float pitch;     // degrees above the horizon
    float distance;  // from the eye to the point looked at, battle units
};
// Off, Low, Medium, High.
constexpr Level kLevels[4] = {{0.0f, 0.0f}, {45.0f, 140.0f}, {60.0f, 180.0f}, {75.0f, 230.0f}};

// The view the player chose (a level, or Custom's sliders), 0 = off. Set from the UI thread; a frame that reads one
// new and one old value only blends a step.
std::atomic<int> g_pitch{RuntimeConfigFile::CheatTopCameraAngle()};
std::atomic<int> g_distance{RuntimeConfigFile::CheatTopCameraDistance() * 10};
Level g_envLevel{};
bool g_fromEnv = false;

// Per camera (player 1, player 2 in split screen); the guest thread only.
struct CamState {
    uint32_t cam = 0;
    float blend = 0.0f;    // 0 = the game's camera, 1 = top-down
    Level level{};         // the view it eases in and out of
    float cutNear = 0.0f;  // the lookAt's cutaway for the perspective that follows, 0 for none
    std::chrono::steady_clock::time_point last{};
};
CamState g_state[2];
// The battle camera's own update was last seen then, in the view of play or not (save states' scene label).
std::chrono::steady_clock::time_point g_sceneSeen{};
bool g_sceneBattleView = false;

struct Vec {
    float x, y, z;
};

Vec Add(const Vec& a, const Vec& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec Sub(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec Scale(const Vec& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Lerp(const Vec& a, const Vec& b, float t) { return Add(a, Scale(Sub(b, a), t)); }
bool Finite(const Vec& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool ReadF32(uint32_t addr, float& value) {
    uint32_t bits = 0;
    if (!Memory::TryRead32(addr, bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool ReadVec(uint32_t addr, Vec& v) {
    return ReadF32(addr, v.x) && ReadF32(addr + 4u, v.y) && ReadF32(addr + 8u, v.z) && Finite(v);
}

void WriteVec(uint32_t addr, const Vec& v) {
    const float f[4] = {v.x, v.y, v.z, 1.0f};
    for (int i = 0; i < 4; ++i) {
        uint32_t bits;
        std::memcpy(&bits, &f[i], sizeof(bits));
        Memory::TryWrite32(addr + 4u * static_cast<uint32_t>(i), bits);
    }
}

void ReadEnv() {
    static bool s_read = false;
    if (s_read) return;
    s_read = true;
    const char* env = std::getenv("BASARA_TOPCAM");
    if (env == nullptr || *env == '\0') return;
    float pitch = 0.0f, distance = 0.0f;
    if (std::strchr(env, ',') != nullptr && std::sscanf(env, "%f,%f", &pitch, &distance) == 2 && pitch > 0.0f &&
        pitch < 89.0f && distance > 10.0f) {
        g_envLevel = {pitch, distance};
        g_fromEnv = true;
    } else if (std::strchr(env, ',') == nullptr) {
        const int level = std::atoi(env);
        if (level >= 0 && level <= 3) {
            g_envLevel = kLevels[level];
            g_fromEnv = true;
        }
    }
    if (g_fromEnv) {
        RT_LOGF(RT_TAG_VI, "camera: BASARA_TOPCAM sets the top-down view (pitch %.0f, distance %.0f)\n",
                g_envLevel.pitch, g_envLevel.distance);
    }
}

Level CurrentLevel() {
    ReadEnv();
    if (g_fromEnv) return g_envLevel;
    const int pitch = g_pitch.load(std::memory_order_relaxed);
    const int distance = g_distance.load(std::memory_order_relaxed);
    if (pitch <= 0 || distance <= 0) return kLevels[0];
    return {static_cast<float>(std::clamp(pitch, 10, 88)), static_cast<float>(std::clamp(distance, 20, 1000))};
}

float CutHeight() {
    static const float s_height = [] {
        const char* env = std::getenv("BASARA_TOPCAM_CUT");
        return env != nullptr && *env != '\0' ? std::max(0.0f, std::strtof(env, nullptr)) : kCutHeight;
    }();
    return s_height;
}

// The near plane of the cutaway at this blend (t, eased): it moves out with the eye, a step behind it. It stays
// short of the ground at the bottom of the picture: on a low, far view (Custom 30 degrees, 30 m) the plane 40 above
// the point looked at would cut into the field in front of the character. The bottom edge of the view meets the
// character's level at a depth of eye height / sin(pitch + half fovY) x cos(half fovY), the vertical half angle
// from +0xC30 and 802BF3F4's m11 scale 0.9333 (split screen's 1.8667 narrows it, which only leaves more room);
// the plane stays within 90 % of that. The levels never reach it (High: 189 against 196).
float CutNear(const Level& level, float fovY, float t) {
    const float height = CutHeight();
    if (height <= 0.0f) return 0.0f;
    constexpr float kDeg = 0.01745329252f;
    const float sinPitch = std::sin(level.pitch * kDeg);
    if (!(sinPitch > 0.1f)) return 0.0f;
    float cut = std::max(0.0f, level.distance - height / sinPitch);
    const float halfFov = std::atan(std::tan(0.5f * std::clamp(fovY, 10.0f, 120.0f) * kDeg) / 0.93333334f);
    const float below = level.pitch * kDeg + halfFov;
    if (below < 1.55f) {
        const float eyeHeight = level.distance * sinPitch + kPlayerHeight;
        cut = std::min(cut, 0.9f * eyeHeight / std::sin(below) * std::cos(halfFov));
    }
    return cut * t * t;
}

// The camera's slot: player 1's, or player 2's in split screen; -1 for any other camera.
int SlotOf(uint32_t cam) {
    uint32_t first = 0, second = 0, flags = 0;
    if (Memory::TryRead32(kCameras, first) && first == cam) return 0;
    if (Memory::TryRead32(kModeFlags, flags) && (flags & 0x20u) != 0 && Memory::TryRead32(kCameras + 4u, second) &&
        second == cam) {
        return 1;
    }
    return -1;
}

// The battle camera of play: battle mode with no script event and no special-move shot.
bool BattleView(uint32_t cam) {
    uint32_t mode = ~0u, event = ~0u, special = ~0u;
    return Memory::TryRead32(cam + kMode, mode) && mode == 0u && Memory::TryRead32(cam + kEvent, event) &&
           event == 0u && Memory::TryRead32(cam + (kSpecial & ~3u), special) &&
           ((special >> ((3u - (kSpecial & 3u)) * 8u)) & 0xFFu) == 0u;
}

// The eye and target from above, from the game camera's fields; false when they make no heading. "Up" is the way
// the game's own camera has it (its up +0xBF0 negated, as the lookAt wrapper does).
bool TopDownView(uint32_t cam, const Level& level, Vec& eye, Vec& target) {
    Vec gameEye{}, gameTarget{}, gameUp{};
    if (!ReadVec(cam + kEye, gameEye) || !ReadVec(cam + kTarget, gameTarget) || !ReadVec(cam + kUp, gameUp)) {
        return false;
    }
    const float upLength = std::sqrt(Dot(gameUp, gameUp));
    if (!(upLength > 1e-3f)) return false;
    const Vec up = Scale(gameUp, -1.0f / upLength);
    Vec forward = Sub(gameTarget, gameEye);
    forward = Sub(forward, Scale(up, Dot(forward, up)));
    const float length = std::sqrt(Dot(forward, forward));
    if (!(length > 0.5f)) return false;
    forward = Scale(forward, 1.0f / length);
    Vec centre = gameTarget;
    uint32_t followed = 0;
    Vec position{};
    if (Memory::TryRead32(cam + kFollowed, followed) && followed >= 0x80000000u && followed < 0x98000000u &&
        ReadVec(followed + 4u, position)) {
        const Vec off = Sub(position, gameTarget);
        if (Dot(off, off) < kFollowedReach * kFollowedReach) centre = Add(position, Scale(up, kPlayerHeight));
    }
    constexpr float kDeg = 0.01745329252f;
    const float back = level.distance * std::cos(level.pitch * kDeg);
    const float rise = level.distance * std::sin(level.pitch * kDeg);
    target = centre;
    eye = Add(Sub(centre, Scale(forward, back)), Scale(up, rise));
    return Finite(eye) && Finite(target);
}

float Eased(float blend) { return blend * blend * (3.0f - 2.0f * blend); }

}  // namespace

namespace TopCam {

void SetView(int pitch, int distance) {
    if (pitch == g_pitch.load(std::memory_order_relaxed) && distance == g_distance.load(std::memory_order_relaxed)) {
        return;
    }
    g_pitch.store(pitch, std::memory_order_relaxed);
    g_distance.store(distance, std::memory_order_relaxed);
    RT_LOGF(RT_TAG_VI, "camera: top-down %s (pitch %d, distance %d)\n", pitch > 0 && distance > 0 ? "set" : "off",
            pitch, distance);
}

float Blend(uint32_t cam) {
    for (const CamState& s : g_state) {
        if (s.cam == cam && cam != 0) return Eased(s.blend);
    }
    return 0.0f;
}

}  // namespace TopCam

void BasaraTopCam_BeforeLookAt(CpuContext* ctx) {
    if (ctx->lr != kLookAtReturn) return;
    const uint32_t cam = ctx->gpr[31];
    if (ctx->gpr[3] != cam + kView || ctx->gpr[4] != cam + kEye || ctx->gpr[5] != cam + kUp ||
        ctx->gpr[6] != cam + kTarget) {
        return;
    }
    const int slot = SlotOf(cam);
    if (slot < 0) return;
    CamState& s = g_state[slot];
    const auto now = std::chrono::steady_clock::now();
    g_sceneSeen = now;
    g_sceneBattleView = BattleView(cam);
    if (s.cam != cam) {
        s = CamState{};
        s.cam = cam;
        s.last = now;
    }
    const float dt = std::clamp(std::chrono::duration<float>(now - s.last).count(), 0.0f, 0.1f);
    s.last = now;
    s.cutNear = 0.0f;

    const Level chosen = CurrentLevel();
    if (!BattleView(cam)) {
        s.blend = 0.0f;  // a cutscene, the stage intro or a special move: the game's framing at once
        return;
    }
    const bool want = chosen.distance > 0.0f && Cheats::Available();
    if (want) {
        // The camera distance setting (and the zoom button) pull the top-down eye back the same way.
        s.level = {chosen.pitch, chosen.distance * Cheats::CameraDistance()};
    }
    s.blend = want ? std::min(1.0f, s.blend + dt / kBlendSeconds) : std::max(0.0f, s.blend - dt / kBlendSeconds);
    Vec eye{}, target{}, gameEye{}, gameTarget{};
    if (s.blend <= 0.0f || !TopDownView(cam, s.level, eye, target) || !ReadVec(cam + kEye, gameEye) ||
        !ReadVec(cam + kTarget, gameTarget)) {
        return;
    }
    const float t = Eased(s.blend);
    const uint32_t sp = ctx->gpr[1];
    WriteVec(sp + kFrameEye, Lerp(gameEye, eye, t));
    WriteVec(sp + kFrameTarget, Lerp(gameTarget, target, t));
    ctx->gpr[4] = sp + kFrameEye;
    ctx->gpr[6] = sp + kFrameTarget;
    float fov = 40.0f;
    ReadF32(cam + kFov, fov);
    s.cutNear = CutNear(s.level, fov, t);
    static bool s_logged = false;
    if (!s_logged && s.blend >= 1.0f) {
        s_logged = true;
        const Vec d = Sub(gameTarget, gameEye);
        RT_LOGF(RT_TAG_VI, "camera: top-down on (pitch %.0f, distance %.0f, cutaway near %.0f; the game's camera "
                "%.0f from its target, fov %.1f, eye %.0f %.0f %.0f)\n", s.level.pitch, s.level.distance, s.cutNear,
                std::sqrt(Dot(d, d)), fov, gameEye.x, gameEye.y, gameEye.z);
    }
}

// The cutaway: the near plane (f8, 2.0) moved out to the lookAt's, while it stays short of the far plane.
void BasaraTopCam_BeforePerspective(CpuContext* ctx) {
    if (ctx->lr != kPerspectiveReturn) return;
    const uint32_t cam = ctx->gpr[31];
    if (ctx->gpr[3] != cam + kProjection) return;
    for (const CamState& s : g_state) {
        if (s.cam != cam || cam == 0 || s.cutNear <= 0.0f) continue;
        float farZ = 0.0f;
        if (ReadF32(ctx->gpr[1] + 8u, farZ) && s.cutNear > ctx->fpr[8].d && s.cutNear < farZ) {
            ctx->fpr[8].d = static_cast<double>(s.cutNear);
        }
        return;
    }
}

// Save states (hle/savestate/savestate_b2h.cpp): the scene for the slot list, from the battle camera's own
// update, 8004FE9C, which runs once a frame in a battle and calls the lookAt wrapper from 8004FF18 (seen above
// with lr 8004FF1C, whether or not the top-down camera is on). 0: none in the last quarter second (a menu, the
// map, a loading screen); 1: the battle view of play; 2: a battle event (a script event, the stage intro or a
// special move's shot).
int BasaraTopCam_SceneHint() {
    if (g_sceneSeen == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() - g_sceneSeen > std::chrono::milliseconds(250)) {
        return 0;
    }
    return g_sceneBattleView ? 1 : 2;
}

// ...and after a load every camera starts over: the cameras are heap objects of the loaded session, and the
// top-down view eases back in from the game's own (kBlendSeconds).
void BasaraTopCam_SaveStateReset() {
    for (CamState& s : g_state) s = CamState{};
    g_sceneSeen = {};
}
