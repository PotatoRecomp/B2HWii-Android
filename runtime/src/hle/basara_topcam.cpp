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
// change. For the battle camera (mode 0, no script event +0x24, no shot +0x9B4) and a hero's skill shots (below) the
// lookAt gets an eye above the character instead: the character's middle in the centre, the eye pulled back along
// the camera's heading and raised to the chosen pitch, written into 8004FE9C's own frame (sp+0x40..0x5F, and the up
// at sp+0x30 while the heading is held; its temporaries, consumed by the time of the call). The camera's fields stay the game's (its logic, collision, LAN and
// save states see the usual camera); the matrices are built from them again at every update. Cutscenes, the stage
// intro (mode 5) and the battle end cut back to the game's camera at once; turning it on or off eases over 0.3 s.
// Not in a LAN session (Cheats::Available).
// Shots (Classify). In a battle the camera leaves its view of play for:
// - an event (+0x24 1, its keyframes at +0x28, started by 8004CABC or, placed around a character, 8004C7AC). Two
//   places start one. cPl's 8022C6D8 plays the hero's own camera `id` (the character's table at +0x7E8: an offset
//   from the table at +8 + 4 id, the keyframes 4 past it; only for a human player's character, on cameras[SDA
//   806626A8]); the heroes' action code calls it (80187780..80219A4C, ids 0..15 and 110..193): their skills, special
//   moves and Basara attacks. And the battle end, 8033A2E0 (the battle manager 8033B5FC, once its +0x69A is set):
//   every character held, then the stage's own camera (its +0x88, straight to 8004CABC) or the winner's camera 10.
// - mode 3 (+0xC3C, 8004F7F4), set by one hero's skill (80199570, 80051E78 inlined: a close follow 40.5 away) and put
//   back to 0 (80051DE0 inlined, 80199144..8019BA28).
// - mode 5, the stage intro (80051EE0 inlined in 8013BE88; back to 0 in 8013E1FC).
// - the shot +0x9B4 (a byte; 80050534 plays it from 8004F44C): read and cleared, never set in the translated code.
// A skill's zoom in mode 0 (8019A3EC: 80051E34, 27.5 away instead of 61) stays the battle view of play.
// An event whose keyframes are an entry of the followed character's table (or a player character's) is the hero's
// shot; any other event is the game's, and so is the battle end's camera 10 (BASARA_CAMERA_GAME_SHOTS=id,..., default
// 10). The hero's shots and mode 3 keep the player's camera (Settings > Controls > Camera > Keep Camera in Skills,
// [cheats] camera_keep_skills, env BASARA_CAMERA_KEEP_SKILLS=0/1; on by default): the top-down view stays over the
// hero with the heading it had when the shot began (the shot swings the game's camera around him), turning back to
// the game's over 0.3 s after it, and the camera distance keeps widening (TopCam::DistanceWeight). After a cutscene
// the player's camera eases back in over 0.3 s. BASARA_LOG_CAMERA=1 logs every change of shot and the rule taken.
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
#include <bitset>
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
constexpr uint32_t kEvent = 0x24u, kKeyframes = 0x28u, kFollowed = 0x960u, kSpecial = 0x9B4u, kProjection = 0xA2Cu,
                   kView = 0xA7Cu, kTarget = 0xACCu, kEye = 0xAECu, kUp = 0xBF0u, kFov = 0xC30u, kMode = 0xC3Cu;
constexpr uint32_t kModePlay = 0u, kModeSkill = 3u, kModeIntro = 5u;
// A character's camera table (cPl +0x7E8, read by 8022C6D8) and the ids looked through in it (the heroes' code plays
// up to 193).
constexpr uint32_t kCharCameras = 0x7E8u;
constexpr int kCharCameraIds = 256;
// The players (8033A2E0, 8004F7F4): player i's slot is the s8 at +0x2CB + i (-1: none), slot s's character the
// pointer at +0x2D0 + 0x94 s + 0x88.
constexpr uint32_t kPlayers = 0x8055E880u;
// Where the lookAt's eye and target go (and its up, while the heading is held): 8004FE9C's frame, whose temporaries
// at sp+0x10..0x67 (the rolled up vector, the quaternion and its matrix) are used up before 8004FF18 and not read
// after it (only the perspective's far at sp+8, 8036585C and 8036626C on the camera's fields follow).
constexpr uint32_t kFrameUp = 0x30u, kFrameEye = 0x40u, kFrameTarget = 0x50u;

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

// Keep the player's camera through a hero's skill shots: set from Config.toml and the launcher; env
// BASARA_CAMERA_KEEP_SKILLS (0 or 1) overrides both.
std::atomic<bool> g_keepSkills{RuntimeConfigFile::CheatCameraKeepSkills()};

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

bool Normalize(Vec& v) {
    const float length = std::sqrt(Dot(v, v));
    if (!(length > 1e-4f)) return false;
    v = Scale(v, 1.0f / length);
    return true;
}

// The way the camera looks along the ground and its "up" (both unit, forward square to up).
struct Heading {
    Vec forward{}, up{};
};

// From a to b at t, b when the two cannot be mixed (opposite headings).
Heading Mix(const Heading& a, const Heading& b, float t) {
    Heading h{Lerp(a.forward, b.forward, t), Lerp(a.up, b.up, t)};
    if (!Normalize(h.up)) return b;
    h.forward = Sub(h.forward, Scale(h.up, Dot(h.forward, h.up)));
    return Normalize(h.forward) ? h : b;
}

// What the camera shows (Classify).
enum class Shot : uint8_t {
    kPlay,       // the battle view of play: mode 0, no event, no shot
    kSkill,      // an event from the hero's own camera table: a skill, special move or Basara attack
    kSkillMode,  // mode 3, one hero's skill camera
    kGameShot,   // an event from a character's table the game keeps (BASARA_CAMERA_GAME_SHOTS: the battle end's 10)
    kScript,     // any other event: the battle end's stage camera, a scripted camera
    kIntro,      // mode 5, the stage intro
    kSpecial,    // the shot +0x9B4 (never seen set)
    kOtherMode,  // modes 1, 2, 4 (never seen in a battle)
};

const char* ShotName(Shot shot) {
    switch (shot) {
    case Shot::kPlay: return "battle view";
    case Shot::kSkill: return "skill shot";
    case Shot::kSkillMode: return "skill camera mode 3";
    case Shot::kGameShot: return "game's character camera";
    case Shot::kScript: return "scripted event";
    case Shot::kIntro: return "stage intro";
    case Shot::kSpecial: return "shot +0x9B4";
    case Shot::kOtherMode: return "camera mode";
    }
    return "?";
}

struct ShotInfo {
    Shot shot = Shot::kOtherMode;
    uint32_t mode = ~0u, event = ~0u, special = ~0u;
    uint32_t keyframes = 0;  // the event's (+0x28)
    int id = -1;             // the character camera it plays, -1 for none
    uint32_t character = 0;  // whose table it is in
};

// Per camera (player 1, player 2 in split screen); the guest thread only.
struct CamState {
    uint32_t cam = 0;
    float blend = 0.0f;    // 0 = the game's camera, 1 = top-down
    float keep = 0.0f;     // the camera distance: 0 = the game's view, 1 = the player's (eased in after a cutscene)
    Level level{};         // the view it eases in and out of
    float cutNear = 0.0f;  // the lookAt's cutaway for the perspective that follows, 0 for none
    // The heading the top-down view shows: held through a skill shot, then turned back to the game's.
    Heading held{};
    bool haveHeld = false;
    bool inSkill = false;
    Heading turnFrom{};
    float turn = 1.0f;  // 0..1 back to the game's heading
    // The event last looked up in the character tables (Classify), kept while it runs.
    uint32_t eventKeyframes = 0;
    int eventId = -1;
    uint32_t eventCharacter = 0;
    // BASARA_LOG_CAMERA: the shot last logged.
    ShotInfo logged{};
    bool haveLogged = false;
    std::chrono::steady_clock::time_point last{};
};
CamState g_state[2];
// The battle camera's own update was last seen then, in the view of play or not (save states' scene label).
std::chrono::steady_clock::time_point g_sceneSeen{};
bool g_sceneBattleView = false;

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

// The battle camera of play: battle mode with no event and no shot +0x9B4 (Shot::kPlay).
bool BattleView(uint32_t cam) {
    uint32_t mode = ~0u, event = ~0u, special = ~0u;
    return Memory::TryRead32(cam + kMode, mode) && mode == 0u && Memory::TryRead32(cam + kEvent, event) &&
           event == 0u && Memory::TryRead32(cam + (kSpecial & ~3u), special) &&
           ((special >> ((3u - (kSpecial & 3u)) * 8u)) & 0xFFu) == 0u;
}

// The game camera's heading, from its fields; false when they make none. "Up" is the way the game's own camera has it
// (its up +0xBF0 negated, as the lookAt wrapper does).
bool GameHeading(uint32_t cam, Heading& heading) {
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
    heading = {Scale(forward, 1.0f / length), up};
    return true;
}

// The eye and target from above along `heading`. The point looked at is the followed character's middle, while it is
// near the game's target (anywhere in a skill shot, `anyReach`: the shot's camera can be far from the hero); else the
// game's target.
bool TopDownView(uint32_t cam, const Level& level, const Heading& heading, bool anyReach, Vec& eye, Vec& target) {
    Vec gameTarget{};
    if (!ReadVec(cam + kTarget, gameTarget)) return false;
    Vec centre = gameTarget;
    uint32_t followed = 0;
    Vec position{};
    if (Memory::TryRead32(cam + kFollowed, followed) && followed >= 0x80000000u && followed < 0x98000000u &&
        ReadVec(followed + 4u, position)) {
        const Vec off = Sub(position, gameTarget);
        if (anyReach || Dot(off, off) < kFollowedReach * kFollowedReach) {
            centre = Add(position, Scale(heading.up, kPlayerHeight));
        }
    }
    constexpr float kDeg = 0.01745329252f;
    const float back = level.distance * std::cos(level.pitch * kDeg);
    const float rise = level.distance * std::sin(level.pitch * kDeg);
    target = centre;
    eye = Add(Sub(centre, Scale(heading.forward, back)), Scale(heading.up, rise));
    return Finite(eye) && Finite(target);
}

float Eased(float blend) { return blend * blend * (3.0f - 2.0f * blend); }

bool GuestPointer(uint32_t p) {
    return (p >= 0x80000000u && p < 0x81800000u) || (p >= 0x90000000u && p < 0x94000000u);
}

bool KeepSkills() {
    static const int s_env = [] {
        const char* env = std::getenv("BASARA_CAMERA_KEEP_SKILLS");
        if (env == nullptr || *env == '\0') return -1;
        const int on = std::atoi(env) != 0 ? 1 : 0;
        RT_LOGF(RT_TAG_VI, "camera: BASARA_CAMERA_KEEP_SKILLS=%d (skill shots %s)\n", on,
                on ? "keep the player's camera" : "show the game's camera");
        return on;
    }();
    return s_env >= 0 ? s_env == 1 : g_keepSkills.load(std::memory_order_relaxed);
}

// The character camera ids that show the game's camera even with skills kept: 10, the battle end's winner shot;
// BASARA_CAMERA_GAME_SHOTS=id,id,... replaces the list (an empty value or "none" for no id).
bool GameShot(int id) {
    static const std::bitset<kCharCameraIds> s_ids = [] {
        std::bitset<kCharCameraIds> ids;
        const char* env = std::getenv("BASARA_CAMERA_GAME_SHOTS");
        if (env == nullptr) {
            ids.set(10);
            return ids;
        }
        for (const char* p = env; *p != '\0';) {
            char* end = nullptr;
            const long value = std::strtol(p, &end, 10);
            if (end == p) {
                ++p;
                continue;
            }
            if (value >= 0 && value < kCharCameraIds) ids.set(static_cast<size_t>(value));
            p = end;
        }
        RT_LOGF(RT_TAG_VI, "camera: BASARA_CAMERA_GAME_SHOTS sets %zu character camera(s) to the game's camera\n",
                ids.count());
        return ids;
    }();
    return id >= 0 && id < kCharCameraIds && s_ids.test(static_cast<size_t>(id));
}

// The id of the camera in `character`'s table (cPl +0x7E8, as 8022C6D8 reads it) whose keyframes are at
// `keyframes`, -1 for none.
int CharacterCameraId(uint32_t character, uint32_t keyframes) {
    uint32_t table = 0;
    if (!GuestPointer(character) || !GuestPointer(keyframes) || !Memory::TryRead32(character + kCharCameras, table) ||
        !GuestPointer(table)) {
        return -1;
    }
    for (int id = 0; id < kCharCameraIds; ++id) {
        uint32_t offset = 0;
        if (!Memory::TryRead32(table + 8u + 4u * static_cast<uint32_t>(id), offset)) return -1;
        if (offset != 0u && offset < 0x01000000u && table + offset + 4u == keyframes) return id;
    }
    return -1;
}

// The event's character camera: in the followed character's table, else a player character's.
int FindCharacterCamera(uint32_t cam, uint32_t keyframes, uint32_t& character) {
    uint32_t candidates[3] = {0, 0, 0};
    Memory::TryRead32(cam + kFollowed, candidates[0]);
    for (uint32_t player = 0; player < 2; ++player) {
        uint32_t word = 0;
        const uint32_t at = kPlayers + 0x2CBu + player;
        if (!Memory::TryRead32(at & ~3u, word)) continue;
        const int slot = static_cast<int8_t>(word >> ((3u - (at & 3u)) * 8u));
        if (slot >= 0 && slot < 2) {
            Memory::TryRead32(kPlayers + 0x2D0u + 0x94u * static_cast<uint32_t>(slot) + 0x88u, candidates[1 + player]);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (candidates[i] == 0 || (i > 0 && candidates[i] == candidates[0])) continue;
        const int id = CharacterCameraId(candidates[i], keyframes);
        if (id >= 0) {
            character = candidates[i];
            return id;
        }
    }
    character = 0;
    return -1;
}

// What camera `cam` shows; `cache` keeps the running event's table lookup (null: look it up again).
ShotInfo Classify(uint32_t cam, CamState* cache) {
    ShotInfo info;
    uint32_t specialWord = 0;
    if (!Memory::TryRead32(cam + kMode, info.mode) || !Memory::TryRead32(cam + kEvent, info.event) ||
        !Memory::TryRead32(cam + (kSpecial & ~3u), specialWord)) {
        info.shot = Shot::kOtherMode;
        return info;
    }
    info.special = (specialWord >> ((3u - (kSpecial & 3u)) * 8u)) & 0xFFu;
    if (info.event == 0u && cache != nullptr) cache->eventKeyframes = 0;
    if (info.mode == kModeIntro) {
        info.shot = Shot::kIntro;
    } else if (info.special != 0u) {
        info.shot = Shot::kSpecial;
    } else if (info.event != 0u) {
        Memory::TryRead32(cam + kKeyframes, info.keyframes);
        if (cache != nullptr && cache->eventKeyframes == info.keyframes && info.keyframes != 0u) {
            info.id = cache->eventId;
            info.character = cache->eventCharacter;
        } else {
            info.id = FindCharacterCamera(cam, info.keyframes, info.character);
            if (cache != nullptr) {
                cache->eventKeyframes = info.keyframes;
                cache->eventId = info.id;
                cache->eventCharacter = info.character;
            }
        }
        info.shot = info.id < 0 ? Shot::kScript : GameShot(info.id) ? Shot::kGameShot : Shot::kSkill;
    } else if (info.mode == kModePlay) {
        info.shot = Shot::kPlay;
    } else if (info.mode == kModeSkill) {
        info.shot = Shot::kSkillMode;
    } else {
        info.shot = Shot::kOtherMode;
    }
    return info;
}

// The player's camera (camera distance, top-down) shows in the battle view of play and in a hero's skill shots.
bool KeptShot(Shot shot) {
    return shot == Shot::kPlay || ((shot == Shot::kSkill || shot == Shot::kSkillMode) && KeepSkills());
}

bool LogCamera() {
    static const bool s_on = [] {
        const char* env = std::getenv("BASARA_LOG_CAMERA");
        return env != nullptr && *env != '\0' && *env != '0';
    }();
    return s_on;
}

// A guest object's class name (its vtable's RTTI, as cheats.cpp reads cPl's), "-" when it has none.
void ClassName(uint32_t object, char (&name)[16]) {
    std::strcpy(name, "-");
    uint32_t vtable = 0, rtti = 0, text = 0;
    if (!GuestPointer(object) || !Memory::TryRead32(object, vtable) || !GuestPointer(vtable) ||
        !Memory::TryRead32(vtable, rtti) || !GuestPointer(rtti) || !Memory::TryRead32(rtti, text) ||
        !GuestPointer(text)) {
        return;
    }
    for (uint32_t i = 0; i + 1 < sizeof(name); ++i) {
        uint32_t word = 0;
        const uint32_t at = text + i;
        const char c = Memory::TryRead32(at & ~3u, word) ? static_cast<char>(word >> ((3u - (at & 3u)) * 8u)) : '\0';
        if (c < 0x20 || c > 0x7E) {
            name[i] = '\0';
            break;
        }
        name[i] = c;
        name[i + 1] = '\0';
    }
    if (name[0] == '\0') std::strcpy(name, "-");
}

// BASARA_LOG_CAMERA=1: a line for each change of the camera's shot, with the rule it takes.
void LogShot(int slot, CamState& s, const ShotInfo& info, bool kept) {
    const ShotInfo& was = s.logged;
    if (s.haveLogged && was.shot == info.shot && was.mode == info.mode && was.event == info.event &&
        was.special == info.special && was.id == info.id && was.character == info.character) {
        return;
    }
    const bool fromGame = s.haveLogged && !KeptShot(was.shot);
    s.logged = info;
    s.haveLogged = true;
    char followedName[16], ownerName[16], detail[96] = "";
    uint32_t followed = 0;
    Memory::TryRead32(s.cam + kFollowed, followed);
    ClassName(followed, followedName);
    if (info.shot == Shot::kSkill || info.shot == Shot::kGameShot) {
        ClassName(info.character, ownerName);
        std::snprintf(detail, sizeof(detail), " (camera %d of %s %08X, keyframes %08X)", info.id, ownerName,
                      info.character, info.keyframes);
    } else if (info.shot == Shot::kScript) {
        std::snprintf(detail, sizeof(detail), " (keyframes %08X, in no character's table)", info.keyframes);
    } else if (info.shot == Shot::kOtherMode) {
        std::snprintf(detail, sizeof(detail), " %u", info.mode);
    }
    const char* rule = kept ? (info.shot == Shot::kPlay ? (fromGame ? "player's camera, easing back in"
                                                                    : "player's camera")
                                                        : "kept: the player's camera stays")
                            : (info.shot == Shot::kSkill || info.shot == Shot::kSkillMode)
                                  ? "let go: the game's camera (keep skills off)"
                                  : "let go: the game's camera at once";
    const Level level = CurrentLevel();
    RT_LOGF(RT_TAG_VI, "camera %d: mode %u, event %u, shot %u -> %s%s; %s (followed %s %08X; distance %.2fx, "
            "top-down %s, keep skills %s)\n", slot, info.mode, info.event, info.special, ShotName(info.shot), detail,
            rule, followedName, followed, Cheats::CameraDistance(), level.distance > 0.0f ? "on" : "off",
            KeepSkills() ? "on" : "off");
}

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

void SetKeepSkills(bool on) {
    if (g_keepSkills.exchange(on, std::memory_order_relaxed) != on) {
        RT_LOGF(RT_TAG_VI, "camera: skill shots %s\n", on ? "keep the player's camera" : "show the game's camera");
    }
}

float DistanceWeight(uint32_t cam) {
    for (const CamState& s : g_state) {
        if (s.cam == cam && cam != 0) return Eased(s.keep);
    }
    // A camera the lookAt hook does not follow: its shot's rule, at once.
    return KeptShot(Classify(cam, nullptr).shot) ? 1.0f : 0.0f;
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

    const ShotInfo info = Classify(cam, &s);
    const bool kept = KeptShot(info.shot);
    if (LogCamera()) LogShot(slot, s, info, kept);
    if (!kept) {
        // A cutscene, the stage intro or the battle end (or a skill shot with keep skills off): the game's framing
        // at once, and the player's view eases back in after it.
        s.blend = 0.0f;
        s.keep = 0.0f;
        s.haveHeld = false;
        s.inSkill = false;
        s.turn = 1.0f;
        return;
    }
    // The camera distance: eased back in after a cutscene; as before (at once) with keep skills off.
    s.keep = KeepSkills() ? std::min(1.0f, s.keep + dt / kBlendSeconds) : 1.0f;

    const Level chosen = CurrentLevel();
    const bool want = chosen.distance > 0.0f && Cheats::Available();
    if (want) {
        // The camera distance setting (and the zoom button) pull the top-down eye back the same way.
        s.level = {chosen.pitch, chosen.distance * Cheats::CameraDistance()};
    }
    s.blend = want ? std::min(1.0f, s.blend + dt / kBlendSeconds) : std::max(0.0f, s.blend - dt / kBlendSeconds);

    // The heading: the game camera's in the battle view of play; held through a skill shot, whose camera swings
    // around the hero, and turned back to the game's over kBlendSeconds after it.
    const bool skill = info.shot != Shot::kPlay;
    Heading live{}, heading{};
    const bool haveLive = GameHeading(cam, live);
    if (skill) {
        if (!s.haveHeld) {
            if (!haveLive) return;
            s.held = live;
            s.haveHeld = true;
        }
        heading = s.held;
        s.inSkill = true;
    } else {
        if (!haveLive) return;
        if (s.inSkill) {
            s.inSkill = false;
            s.turnFrom = s.held;
            s.turn = 0.0f;
        }
        heading = live;
        if (s.turn < 1.0f) {
            s.turn = std::min(1.0f, s.turn + dt / kBlendSeconds);
            heading = Mix(s.turnFrom, live, Eased(s.turn));
        }
        s.held = heading;
        s.haveHeld = true;
    }
    const bool ownHeading = skill || s.turn < 1.0f;

    Vec eye{}, target{}, gameEye{}, gameTarget{};
    if (s.blend <= 0.0f || !TopDownView(cam, s.level, heading, skill, eye, target) || !ReadVec(cam + kEye, gameEye) ||
        !ReadVec(cam + kTarget, gameTarget)) {
        return;
    }
    const float t = Eased(s.blend);
    const uint32_t sp = ctx->gpr[1];
    WriteVec(sp + kFrameEye, Lerp(gameEye, eye, t));
    WriteVec(sp + kFrameTarget, Lerp(gameTarget, target, t));
    ctx->gpr[4] = sp + kFrameEye;
    ctx->gpr[6] = sp + kFrameTarget;
    if (ownHeading) {
        // The held heading's up too (in the game's sense, negated), so a shot that rolls its camera does not roll
        // the view from above.
        WriteVec(sp + kFrameUp, Scale(heading.up, -1.0f));
        ctx->gpr[5] = sp + kFrameUp;
    }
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
// map, a loading screen); 1: the battle view of play; 2: a battle event (an event, a hero's skill shot among them,
// the stage intro, mode 3).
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
