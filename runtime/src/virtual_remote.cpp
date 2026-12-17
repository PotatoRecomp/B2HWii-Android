#include "virtual_remote.h"

#include "input_bindings.h"
#include "keybinds.h"
#include "memory.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <dolphin/pad.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace VirtualRemote {
namespace {

// WPAD_BUTTON_* bits as the game reads them from KPADStatus.hold.
constexpr uint32_t kWpadLeft = 0x0001, kWpadRight = 0x0002, kWpadDown = 0x0004, kWpadUp = 0x0008,
                   kWpadPlus = 0x0010, kWpadTwo = 0x0100, kWpadOne = 0x0200, kWpadA = 0x0800,
                   kWpadMinus = 0x1000, kWpadHome = 0x8000;

// The remote's D-pad by screen direction. Held sideways with the D-pad under the left thumb, the
// pad's "up" arrow points left, "right" points up, "down" points right and "left" points down.
constexpr uint32_t kScreenLeft = kWpadUp, kScreenRight = kWpadDown, kScreenUp = kWpadRight,
                   kScreenDown = kWpadLeft;

// WPAD_CL_BUTTON_* bits (KPADStatus.ex_status.cl.hold), as in wii_remote_input.cpp.
constexpr uint32_t kClUp = 0x0001, kClLeft = 0x0002, kClZR = 0x0004, kClX = 0x0008, kClA = 0x0010, kClY = 0x0020,
                   kClB = 0x0040, kClZL = 0x0080, kClR = 0x0200, kClPlus = 0x0400, kClHome = 0x0800,
                   kClMinus = 0x1000, kClL = 0x2000, kClDown = 0x4000, kClRight = 0x8000;

// Gamepad Plays Player 2 (Android Settings > Controls, as SB3 Utage's Two Players): touch plays player 1
// alone and the gamepads players 2 to 4 in port order, so one pad and the phone make two players. Off: port N
// plays player N+1 and player 1 also has touch and the keyboard.
std::atomic<bool> g_touchPlusPad{[] {
    const char* env = std::getenv("BASARA_TOUCH_PLUS_PAD");
    return env != nullptr && env[0] == '1';
}()};

// The PAD port whose gamepad plays `chan`, or -1 for touch only.
int PadPortForChannel(uint32_t chan) {
    if (!g_touchPlusPad.load(std::memory_order_relaxed)) return static_cast<int>(chan);
    return chan == 0 ? -1 : static_cast<int>(chan) - 1;
}

// The game's own button word, built from the Classic buttons each frame (BASARA_LOG_CLASSIC).
constexpr uint32_t kGameButtonHold = 0x80564770;

// The hero swap of a one-player Tournament with a tag team. The player update (0x8021E794) swaps when the
// game's R1 and R2 actions are both held and one of them is new this frame, while the play-style byte is 2
// and the hero is free to act (0x8022B2EC). The actions come from the key config 0x80575A98 (0x802C1444
// checks it): [player 0..1][Classic Controller, then Nunchuk][19 rows][4 button masks], R1 the row 14 and R2
// the row 13 of the Classic block, by default R and ZR; the game's own button config can put them on any of
// y x a b L ZL R ZR. The play-style byte is 2 for the Tournament with one player (0x80356288), 1 with two
// players together and 0 after the game's reset (0x801514EC).
constexpr uint32_t kKeyConfig = 0x80575A98;
constexpr uint32_t kKeyConfigPlayers = 2;
constexpr uint32_t kKeyConfigPlayerStride = 0x260;
constexpr uint32_t kKeyConfigRowStride = 0x10;
constexpr uint32_t kKeyConfigRowR1 = 14;
constexpr uint32_t kKeyConfigRowR2 = 13;
constexpr uint32_t kPlayStyle = 0x8055AD48;
constexpr uint8_t kPlayStyleTag = 2;
// A Swap press reaches the game as at least this long a press of both buttons, as a hand makes it: a tap
// shorter than a frame still counts, and the battle sees it however its frames fall.
constexpr uint64_t kSwapPressNs = 120'000'000;

// What the game's motion code looks for (dGameKeyCore_c::setShakeY and the tilt code after
// setConfigKey): a shake is acc.y changing by at least 0.28 g between consecutive frames on four
// frames (gaps of up to two allowed), then a five-frame cool-down; the tilt angle is -acc.z, through
// KPAD's acc_vertical, at 16384 angle units per g. A shake request swings y by +-1.2 g around rest
// for at least kShakeFrames reads, enough for one detection, and holding it keeps shaking.
constexpr float kShakeSwingG = 1.2f;
constexpr int kShakeFrames = 10;
constexpr float kMaxTiltRadians = 0.7853982f;  // 45 degrees
constexpr float kTiltFollow = 0.3f;            // share of the way to the requested tilt per frame
constexpr int kTriggerThreshold = 128;         // of 255
// aurora's PADRead polls SDL; the game probes and reads all four channels each frame.
constexpr uint64_t kPadRefreshNs = 4'000'000;

struct Intent {
    uint32_t cl = 0;                  // WPAD_CL_BUTTON_* bits
    float lStick[2] = {};             // -1..1, +y up
    float rStick[2] = {};
    uint8_t triggerL = 0;             // 0..255
    uint8_t triggerR = 0;
    bool shake = false;               // the phone being shaken: accelerometer only
    float tilt = 0.0f;                // -1 counter-clockwise (left) .. 1 clockwise (right)
    bool swap = false;                // the Swap control: the game's R1 and R2 together (TagSwapButtons)
};

struct Motion {
    int shakeFramesLeft = 0;
    uint32_t shakePhase = 0;
    float tilt = 0.0f;
};

// Written by the Android UI thread (SetTouchState), read on the guest thread. The *SinceRead
// latches keep a press shorter than one 60 Hz input read (a quick tap) visible for one read.
std::atomic<uint32_t> g_touchButtons{0};
std::atomic<uint32_t> g_touchButtonsSinceRead{0};
std::atomic<bool> g_touchShake{false};
std::atomic<bool> g_touchShakeSinceRead{false};
std::atomic<float> g_touchTilt{0.0f};
std::array<std::atomic<float>, 4> g_touchSticks{};  // left x, y, right x, y

// SetGamepadMap: one source per Classic button, in kMapButtons order. -1 = none, 0.. = an
// SDL_GamepadButton, kAxisSource + n = SDL_GamepadAxis n (a trigger). Off = PadIntent's own layout.
struct MapButton {
    const char* name;
    uint32_t cl;
};
constexpr MapButton kMapButtons[] = {
    {"a", kClA}, {"b", kClB}, {"x", kClX}, {"y", kClY}, {"l", kClL}, {"r", kClR}, {"zl", kClZL},
    {"zr", kClZR}, {"plus", kClPlus}, {"minus", kClMinus}, {"home", kClHome}, {"up", kClUp},
    {"down", kClDown}, {"left", kClLeft}, {"right", kClRight},
};
constexpr size_t kMapCount = sizeof(kMapButtons) / sizeof(kMapButtons[0]);
constexpr int kAxisSource = 100;
// kJoySource + n = raw joystick button n: generic USB pads send BUTTON_1..16, which SDL's Android
// joystick numbers 20..35 and its automatic gamepad mapping leaves out (GitHub issue #7).
constexpr int kJoySource = 200;
std::array<std::atomic<int>, kMapCount> g_map{};
std::atomic<bool> g_mapOn{false};
// SetGamepadMap's "swap": one source, or two held together ("rightshoulder+righttrigger"); -1 = none.
// Without a swap entry (the default layout too) it is R1 + R2, the gamepad's right shoulder and trigger.
constexpr int kDefaultSwap[2] = {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kAxisSource + SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
std::array<std::atomic<int>, 2> g_swapSources{kDefaultSwap[0], kDefaultSwap[1]};

// The play-style byte read on the game's input path, for TagSwapMode on the app's thread.
std::atomic<bool> g_tagMode{false};

// A Swap press per channel: held now, and until when it reaches the game (kSwapPressNs). Under g_mutex.
struct SwapPress {
    bool held = false;
    uint64_t untilNs = 0;
};

std::mutex g_mutex;
std::array<PADStatus, PAD_MAX_CONTROLLERS> g_pads{};
uint64_t g_padsReadNs = 0;
bool g_keyboardOnAPort = false;
std::array<Motion, PAD_MAX_CONTROLLERS> g_motion{};
std::array<bool, PAD_MAX_CONTROLLERS> g_announced{};
std::array<SwapPress, PAD_MAX_CONTROLLERS> g_swapPress{};

// One of the eight buttons the game's button config offers for an action on the Classic Controller.
bool IsKeyConfigButton(uint32_t mask) {
    return mask == kClY || mask == kClX || mask == kClA || mask == kClB || mask == kClL || mask == kClZL ||
           mask == kClR || mask == kClZR;
}

// The Classic buttons the game's R1 and R2 actions are on for player `chan` (its key config), so a Swap
// press follows the player's own button config; R and ZR when the table is not set up yet.
uint32_t TagSwapButtons(uint32_t chan) {
    if (chan < kKeyConfigPlayers) {
        const uint32_t classic = kKeyConfig + chan * kKeyConfigPlayerStride;
        uint32_t r1 = 0;
        uint32_t r2 = 0;
        if (Memory::TryRead32(classic + kKeyConfigRowR1 * kKeyConfigRowStride, r1) &&
            Memory::TryRead32(classic + kKeyConfigRowR2 * kKeyConfigRowStride, r2) && IsKeyConfigButton(r1) &&
            IsKeyConfigButton(r2) && r1 != r2) {
            return r1 | r2;
        }
    }
    return kClR | kClZR;
}

// How far a SetGamepadMap source is pressed on `gamepad`, 0..255 (a button is 0 or 255).
uint8_t SourceLevel(SDL_Gamepad* gamepad, int source) {
    if (source >= kJoySource) {
        SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
        return joystick != nullptr && SDL_GetJoystickButton(joystick, source - kJoySource) ? 255 : 0;
    }
    if (source >= kAxisSource) {
        const int value = SDL_GetGamepadAxis(gamepad, static_cast<SDL_GamepadAxis>(source - kAxisSource));
        return static_cast<uint8_t>(std::clamp(value * 255 / 32767, 0, 255));
    }
    return SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(source)) ? 255 : 0;
}

// True while every source of the swap binding is held (and it has one).
bool SwapHeld(SDL_Gamepad* gamepad) {
    bool any = false;
    for (const std::atomic<int>& entry : g_swapSources) {
        const int source = entry.load(std::memory_order_relaxed);
        if (source < 0) {
            continue;
        }
        if (SourceLevel(gamepad, source) < kTriggerThreshold) {
            return false;
        }
        any = true;
    }
    return any;
}

// A SetGamepadMap value as a source: "joyN", an SDL gamepad button name, or a trigger's axis name; -1 if none.
int ParseSource(const std::string& value) {
    if (value.size() > 3 && value.size() <= 6 && value.compare(0, 3, "joy") == 0 &&
        value.find_first_not_of("0123456789", 3) == std::string::npos) {
        return kJoySource + std::stoi(value.substr(3));
    }
    const SDL_GamepadButton button = SDL_GetGamepadButtonFromString(value.c_str());
    if (button != SDL_GAMEPAD_BUTTON_INVALID) {
        return static_cast<int>(button);
    }
    const SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(value.c_str());
    if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
        return kAxisSource + static_cast<int>(axis);
    }
    return -1;
}

// Test hook for checking the gamepad mapping without hardware: BASARA_VIRTUAL_GAMEPAD=1 attaches an
// SDL virtual gamepad driven by generated/b/vgamepad.txt ("B=hex [A=lx,ly,rx,ry,lt,rt]", SDL's button
// order and axes from -1 to 1).
void PumpVirtualGamepad() {
    static const bool enabled = std::getenv("BASARA_VIRTUAL_GAMEPAD") != nullptr;
    if (!enabled) {
        return;
    }
    static SDL_Joystick* joystick = nullptr;
    static bool attached = false;
    if (!attached) {
        attached = true;
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Virtual Test Gamepad";
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        joystick = id != 0 ? SDL_OpenJoystick(id) : nullptr;
        RT_LOGF(RT_TAG_RUNTIME, "virtual gamepad: id=%u opened=%d %s\n", static_cast<unsigned>(id),
                joystick != nullptr ? 1 : 0, joystick != nullptr ? "" : SDL_GetError());
    }
    static uint64_t lastCheck = 0;
    const uint64_t now = SDL_GetTicksNS();
    if (joystick == nullptr || now - lastCheck < 15000000) {
        return;
    }
    lastCheck = now;
    FILE* fp = fopen("generated/b/vgamepad.txt", "r");
    if (fp == nullptr) {
        return;
    }
    char buf[96]{};
    const bool read = fgets(buf, sizeof(buf), fp) != nullptr;
    fclose(fp);
    uint32_t buttons = 0;
    float axes[6] = {0.0f, 0.0f, 0.0f, 0.0f, -1.0f, -1.0f};
    if (read) {
        sscanf(buf, "B=%x", &buttons);
        if (const char* a = strstr(buf, "A=")) {
            sscanf(a + 2, "%f,%f,%f,%f,%f,%f", &axes[0], &axes[1], &axes[2], &axes[3], &axes[4], &axes[5]);
        }
    }
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
        SDL_SetJoystickVirtualButton(joystick, i, (buttons >> i) & 1u);
    }
    for (int i = 0; i < 6; ++i) {
        SDL_SetJoystickVirtualAxis(joystick, i, static_cast<Sint16>(axes[i] * 32767.0f));
    }
}

void RefreshPadsLocked() {
    const uint64_t now = SDL_GetTicksNS();
    if (g_padsReadNs != 0 && now - g_padsReadNs < kPadRefreshNs) {
        return;
    }
    g_padsReadNs = now;
    PumpVirtualGamepad();
    PADRead(g_pads.data());
    InputBindings::Apply(g_pads.data());
    g_keyboardOnAPort = false;
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        uint32_t count = 0;
        if (PADGetKeyButtonBindings(port, &count) != nullptr) {
            g_keyboardOnAPort = true;
        }
    }
}

// One stick from four keys, keeping a diagonal on the unit circle.
void KeyStick(float* stick, bool up, bool down, bool left, bool right) {
    const float x = (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f);
    const float y = (up ? 1.0f : 0.0f) - (down ? 1.0f : 0.0f);
    const float scale = x != 0.0f && y != 0.0f ? 0.7071068f : 1.0f;
    stick[0] = x * scale;
    stick[1] = y * scale;
}

// The built-in layout for port 1, used while no port has aurora's keyboard switched on.
Intent KeyboardIntent() {
    Intent intent;
    if (SDL_GetKeyboardFocus() == nullptr) {
        return intent;
    }
    // The keys come from the F10 bar (Config.toml [keyboard]); none count while one is being
    // picked by a capture, or until the key picked is let go.
    if (Keybinds::Suppressed()) {
        return intent;
    }
    using namespace Keybinds;
    const auto bit = [&intent](int action, uint32_t cl) {
        if (Held(action)) intent.cl |= cl;
    };
    bit(kUp, kClUp);
    bit(kDown, kClDown);
    bit(kLeft, kClLeft);
    bit(kRight, kClRight);
    bit(Keybinds::kA, kClA);
    bit(Keybinds::kB, kClB);
    bit(Keybinds::kX, kClX);
    bit(Keybinds::kY, kClY);
    bit(Keybinds::kZL, kClZL);
    bit(Keybinds::kZR, kClZR);
    bit(kPlus, kClPlus);
    bit(kMinus, kClMinus);
    bit(kHome, kClHome);
    if (Held(Keybinds::kL)) {
        intent.cl |= kClL;
        intent.triggerL = 255;
    }
    if (Held(Keybinds::kR)) {
        intent.cl |= kClR;
        intent.triggerR = 255;
    }
    KeyStick(intent.lStick, Held(kLStickUp), Held(kLStickDown), Held(kLStickLeft), Held(kLStickRight));
    KeyStick(intent.rStick, Held(kRStickUp), Held(kRStickDown), Held(kRStickLeft), Held(kRStickRight));
    return intent;
}

// The on-screen Classic Controller and phone motion set through SetTouchState and SetTouchSticks.
Intent TouchIntent() {
    Intent intent;
    const uint32_t touch = g_touchButtons.load(std::memory_order_relaxed) |
                           g_touchButtonsSinceRead.exchange(0, std::memory_order_relaxed);
    const auto bit = [&](uint32_t button, uint32_t cl) {
        if (touch & button) intent.cl |= cl;
    };
    bit(kTouchLeft, kClLeft);
    bit(kTouchRight, kClRight);
    bit(kTouchUp, kClUp);
    bit(kTouchDown, kClDown);
    bit(kTouchA, kClA);
    bit(kTouchB, kClB);
    bit(kTouchX, kClX);
    bit(kTouchY, kClY);
    bit(kTouchZL, kClZL);
    bit(kTouchZR, kClZR);
    bit(kTouchPlus, kClPlus);
    bit(kTouchMinus, kClMinus);
    bit(kTouchHome, kClHome);
    intent.swap = (touch & kTouchSwap) != 0;
    if (touch & kTouchL) {
        intent.cl |= kClL;
        intent.triggerL = 255;
    }
    if (touch & kTouchR) {
        intent.cl |= kClR;
        intent.triggerR = 255;
    }
    intent.lStick[0] = g_touchSticks[0].load(std::memory_order_relaxed);
    intent.lStick[1] = g_touchSticks[1].load(std::memory_order_relaxed);
    intent.rStick[0] = g_touchSticks[2].load(std::memory_order_relaxed);
    intent.rStick[1] = g_touchSticks[3].load(std::memory_order_relaxed);
    intent.shake = g_touchShake.load(std::memory_order_relaxed) ||
                   g_touchShakeSinceRead.exchange(false, std::memory_order_relaxed);
    intent.tilt = std::clamp(g_touchTilt.load(std::memory_order_relaxed), -1.0f, 1.0f);
    return intent;
}

// File-based virtual pad automation (works without window focus). A line of words, or
// "CL=hex [LS=x,y]" for raw Classic bits and a left stick.
Intent AutomationIntent() {
    static uint64_t lastCheck = 0;
    static Intent file;
    const uint64_t now = SDL_GetTicksNS();
    if (now - lastCheck > 15000000) {
        lastCheck = now;
        file = {};
        FILE* fp = fopen("generated/b/vpad.txt", "r");
        if (fp != nullptr) {
            char buf[64]{};
            if (fgets(buf, sizeof(buf), fp) != nullptr) {
                for (char* p = buf; *p; ++p) *p = static_cast<char>(toupper(*p));
                if (strncmp(buf, "CL=", 3) == 0) {
                    file.cl = static_cast<uint32_t>(std::strtoul(buf + 3, nullptr, 16));
                    if (const char* ls = strstr(buf, "LS=")) {
                        sscanf(ls + 3, "%f,%f", &file.lStick[0], &file.lStick[1]);
                    }
                    if (const char* rs = strstr(buf, "RS=")) {
                        sscanf(rs + 3, "%f,%f", &file.rStick[0], &file.rStick[1]);
                    }
                } else {
                    if (strstr(buf, "X") || strstr(buf, "2") || strstr(buf, "A")) file.cl |= kClA;
                    if (strstr(buf, "START") || strstr(buf, "PLUS") || strstr(buf, "ENTER")) file.cl |= kClPlus;
                    if (strstr(buf, "UP")) file.cl |= kClUp;
                    if (strstr(buf, "DOWN")) file.cl |= kClDown;
                    if (strstr(buf, "LEFT")) file.cl |= kClLeft;
                    if (strstr(buf, "RIGHT")) file.cl |= kClRight;
                    if (strstr(buf, "1") || strstr(buf, "B") || strstr(buf, "RUN")) file.cl |= kClB;
                }
            }
            fclose(fp);
        }
    }
    return file;
}

// The player's own gamepad buttons (SetGamepadMap) in place of the layout below; the sticks stay.
// L and R carry how far their source is pulled, as the Classic triggers do.
void ApplyGamepadMap(SDL_Gamepad* gamepad, Intent& intent) {
    intent.cl = 0;
    intent.triggerL = 0;
    intent.triggerR = 0;
    for (size_t i = 0; i < kMapCount; ++i) {
        const int source = g_map[i].load(std::memory_order_relaxed);
        if (source < 0) {
            continue;
        }
        const uint8_t level = SourceLevel(gamepad, source);
        const uint32_t cl = kMapButtons[i].cl;
        if (cl == kClL) {
            intent.triggerL = std::max(intent.triggerL, level);
        } else if (cl == kClR) {
            intent.triggerR = std::max(intent.triggerR, level);
        } else if (level >= kTriggerThreshold) {
            intent.cl |= cl;
        }
    }
    if (intent.triggerL >= kTriggerThreshold) intent.cl |= kClL;
    if (intent.triggerR >= kTriggerThreshold) intent.cl |= kClR;
}

// A gamepad (after the user's remapping) as the Classic Controller, by position as in Dolphin's
// Classic layout: A east, B south, X north, Y west, the triggers as L and R, the shoulders as ZL
// and ZR. PADStatus has no left shoulder or guide button, so those two come from SDL directly.
Intent PadIntent(uint32_t chan, const PADStatus& pad) {
    Intent intent;
    const uint32_t b = pad.button;
    const auto bit = [&](uint32_t button, uint32_t cl) {
        if (b & button) intent.cl |= cl;
    };
    bit(PAD_BUTTON_LEFT, kClLeft);
    bit(PAD_BUTTON_RIGHT, kClRight);
    bit(PAD_BUTTON_UP, kClUp);
    bit(PAD_BUTTON_DOWN, kClDown);
    bit(PAD_BUTTON_B, kClA);
    bit(PAD_BUTTON_A, kClB);
    bit(PAD_BUTTON_Y, kClX);
    bit(PAD_BUTTON_X, kClY);
    bit(PAD_BUTTON_START, kClPlus);
    bit(PAD_TRIGGER_Z, kClZR);
    if (pad.extButton & PAD_BUTTON_BACK) intent.cl |= kClMinus;
    const s32 index = PADGetIndexForPort(chan);
    SDL_Gamepad* gamepad = index >= 0 ? PADGetSDLGamepadForIndex(static_cast<u32>(index)) : nullptr;
    if (gamepad != nullptr) {
        if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) intent.cl |= kClZL;
        if (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_GUIDE)) intent.cl |= kClHome;
        intent.swap = SwapHeld(gamepad);
    }
    intent.triggerL = (b & PAD_TRIGGER_L) != 0 ? 255 : pad.triggerLeft;
    intent.triggerR = (b & PAD_TRIGGER_R) != 0 ? 255 : pad.triggerRight;
    if (intent.triggerL >= kTriggerThreshold) intent.cl |= kClL;
    if (intent.triggerR >= kTriggerThreshold) intent.cl |= kClR;
    intent.lStick[0] = std::clamp(pad.stickX / 127.0f, -1.0f, 1.0f);
    intent.lStick[1] = std::clamp(pad.stickY / 127.0f, -1.0f, 1.0f);
    intent.rStick[0] = std::clamp(pad.substickX / 127.0f, -1.0f, 1.0f);
    intent.rStick[1] = std::clamp(pad.substickY / 127.0f, -1.0f, 1.0f);
    if (g_mapOn.load(std::memory_order_relaxed) && gamepad != nullptr) {
        ApplyGamepadMap(gamepad, intent);
    }
    return intent;
}

// Accelerometer for the requested motion, in KPAD's frame (rest: y = -1). Tilting clockwise lowers
// the right end and raises the left one, where the remote's pointer end is, so gravity shows up on
// the remote's long axis (KPAD z) as +sin(angle).
void ApplyMotion(Motion& motion, const Intent& intent, WiiRemoteInput::KpadSample& sample) {
    if (intent.shake) {
        motion.shakeFramesLeft = std::max(motion.shakeFramesLeft, kShakeFrames);
    }
    motion.tilt += (intent.tilt - motion.tilt) * kTiltFollow;
    if (std::fabs(motion.tilt) < 0.001f) {
        motion.tilt = 0.0f;
    }
    const float angle = motion.tilt * kMaxTiltRadians;
    sample.acc[0] = 0.0f;
    sample.acc[1] = -std::cos(angle);
    sample.acc[2] = std::sin(angle);
    if (motion.shakeFramesLeft > 0) {
        --motion.shakeFramesLeft;
        sample.acc[1] += (motion.shakePhase++ & 1u) != 0 ? kShakeSwingG : -kShakeSwingG;
    }
}

void AnnounceLocked(uint32_t chan, bool pad, uint32_t port) {
    if (g_announced[chan]) {
        return;
    }
    g_announced[chan] = true;
    const char* source = "keyboard";
    if (pad) {
        const s32 index = PADGetIndexForPort(port);
        SDL_Gamepad* gamepad = index >= 0 ? PADGetSDLGamepadForIndex(static_cast<u32>(index)) : nullptr;
        const char* name = gamepad != nullptr ? SDL_GetGamepadName(gamepad) : nullptr;
        source = name != nullptr ? name : g_keyboardOnAPort ? "keyboard (settings bindings)" : "controller";
    }
    RT_LOGF(RT_TAG_RUNTIME, "player %u: %s as a sideways Wii Remote\n", chan + 1, source);
}

} // namespace

void SetTouchState(uint32_t touchButtons, bool shake, float tilt) {
    g_touchButtons.store(touchButtons, std::memory_order_relaxed);
    g_touchButtonsSinceRead.fetch_or(touchButtons, std::memory_order_relaxed);
    g_touchShake.store(shake, std::memory_order_relaxed);
    if (shake) {
        g_touchShakeSinceRead.store(true, std::memory_order_relaxed);
    }
    g_touchTilt.store(std::isfinite(tilt) ? tilt : 0.0f, std::memory_order_relaxed);
}

void SetTouchSticks(float leftX, float leftY, float rightX, float rightY) {
    g_touchSticks[0].store(leftX, std::memory_order_relaxed);
    g_touchSticks[1].store(leftY, std::memory_order_relaxed);
    g_touchSticks[2].store(rightX, std::memory_order_relaxed);
    g_touchSticks[3].store(rightY, std::memory_order_relaxed);
}

void SetGamepadMap(const char* map) {
    std::array<int, kMapCount> sources;
    sources.fill(-1);
    int swap[2] = {kDefaultSwap[0], kDefaultSwap[1]};
    size_t found = 0;
    const std::string text = map != nullptr ? map : "";
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(',', start);
        if (end == std::string::npos) end = text.size();
        const std::string entry = text.substr(start, end - start);
        start = end + 1;
        const size_t eq = entry.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const auto trim = [](std::string s) {
            const size_t a = s.find_first_not_of(" \t");
            const size_t b = s.find_last_not_of(" \t");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        const std::string key = trim(entry.substr(0, eq));
        const std::string value = trim(entry.substr(eq + 1));
        if (key == "swap") {
            // "none", one source, or two joined by '+'; anything it cannot read leaves Swap off the gamepad.
            swap[0] = swap[1] = -1;
            const size_t plus = value.find('+');
            const int first = ParseSource(trim(value.substr(0, plus)));
            const int second = plus == std::string::npos ? -1 : ParseSource(trim(value.substr(plus + 1)));
            if (first >= 0 && (plus == std::string::npos || second >= 0)) {
                swap[0] = first;
                swap[1] = second;
            }
            continue;
        }
        for (size_t i = 0; i < kMapCount; ++i) {
            if (key != kMapButtons[i].name) {
                continue;
            }
            const int source = ParseSource(value);
            if (source >= 0) {
                sources[i] = source;
                ++found;
            }
            break;
        }
    }
    for (size_t i = 0; i < kMapCount; ++i) {
        g_map[i].store(sources[i], std::memory_order_relaxed);
    }
    g_swapSources[0].store(swap[0], std::memory_order_relaxed);
    g_swapSources[1].store(swap[1], std::memory_order_relaxed);
    const bool on = !text.empty();
    if (g_mapOn.exchange(on) != on || on) {
        static std::string s_last;
        static std::mutex s_logMutex;
        std::lock_guard<std::mutex> lock(s_logMutex);
        if (s_last != text) {
            s_last = text;
            if (on) {
                RT_LOGF(RT_TAG_RUNTIME, "gamepad buttons: %zu set by the player (%s)\n", found, text.c_str());
            } else {
                RT_LOGF(RT_TAG_RUNTIME, "gamepad buttons: default layout\n");
            }
        }
    }
}

bool Present(uint32_t chan) {
    if (chan >= PAD_MAX_CONTROLLERS) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    RefreshPadsLocked();
    const int port = PadPortForChannel(chan);
    return chan == 0 || (port >= 0 && g_pads[port].err == PAD_ERR_NONE);
}

bool Sample(uint32_t chan, WiiRemoteInput::KpadSample& sample) {
    if (chan >= PAD_MAX_CONTROLLERS) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    RefreshPadsLocked();
    const int port = PadPortForChannel(chan);
    const bool pad = port >= 0 && g_pads[port].err == PAD_ERR_NONE;
    if (chan != 0 && !pad) {
        return false;
    }
    AnnounceLocked(chan, pad, static_cast<uint32_t>(std::max(port, 0)));
    Intent intent;
    static const bool s_configMap = [] {
        SetGamepadMap(RuntimeConfigFile::GamepadMap().c_str());
        return true;
    }();
    (void)s_configMap;
    if (pad) {
        intent = PadIntent(static_cast<uint32_t>(port), g_pads[port]);
    }
    const auto merge = [&intent](const Intent& other) {
        intent.cl |= other.cl;
        intent.shake = intent.shake || other.shake;
        intent.swap = intent.swap || other.swap;
        if (other.tilt != 0.0f) {
            intent.tilt = other.tilt;
        }
        for (int axis = 0; axis < 2; ++axis) {
            if (other.lStick[axis] != 0.0f) intent.lStick[axis] = other.lStick[axis];
            if (other.rStick[axis] != 0.0f) intent.rStick[axis] = other.rStick[axis];
        }
        intent.triggerL = std::max(intent.triggerL, other.triggerL);
        intent.triggerR = std::max(intent.triggerR, other.triggerR);
    };
    if (chan == 0 && !g_keyboardOnAPort) {
        merge(KeyboardIntent());
    }
    if (chan == 0) {
        merge(TouchIntent());
        merge(AutomationIntent());
        uint32_t playStyle = 0;
        if (Memory::TryRead32(kPlayStyle, playStyle)) {
            g_tagMode.store((playStyle >> 24) == kPlayStyleTag, std::memory_order_relaxed);
        }
    }
    // Swap: the game's R1 and R2 buttons together, from the press for at least kSwapPressNs and for as
    // long as it is held. Both come down in the same frame, which the game takes as either one held and
    // the other new; held on, they swap only once.
    SwapPress& swapPress = g_swapPress[chan];
    const uint64_t now = SDL_GetTicksNS();
    if (intent.swap && !swapPress.held) {
        swapPress.untilNs = now + kSwapPressNs;
    }
    swapPress.held = intent.swap;
    if (intent.swap || now < swapPress.untilNs) {
        const uint32_t buttons = TagSwapButtons(chan);
        intent.cl |= buttons;
        if (buttons & kClL) intent.triggerL = 255;
        if (buttons & kClR) intent.triggerR = 255;
    }
    if (InputBindings::InputBlocked()) {
        intent = {};  // the settings overlay owns input; the remote stays connected at rest
    }
    sample = {};
    ApplyMotion(g_motion[chan], intent, sample);
    // Basara only goes past its controller screen with an extension on the remote (WPADProbe type
    // 1 or 2), so the virtual remote always carries a Classic Controller. The remote's own buttons
    // follow it, for the code that still reads those.
    sample.hasClassic = true;
    sample.clHold = intent.cl;
    const auto wpad = [&](uint32_t cl, uint32_t button) {
        if (intent.cl & cl) sample.hold |= button;
    };
    wpad(kClUp, kScreenUp);
    wpad(kClDown, kScreenDown);
    wpad(kClLeft, kScreenLeft);
    wpad(kClRight, kScreenRight);
    wpad(kClA, kWpadTwo);
    wpad(kClB, kWpadOne);
    wpad(kClX, kWpadA);
    wpad(kClPlus, kWpadPlus);
    wpad(kClMinus, kWpadMinus);
    wpad(kClHome, kWpadHome);
    for (int axis = 0; axis < 2; ++axis) {
        sample.clLStick[axis] = intent.lStick[axis];
        sample.clRStick[axis] = intent.rStick[axis];
        sample.clLStickRaw[axis] = static_cast<int16_t>(intent.lStick[axis] * 511.0f);
        sample.clRStickRaw[axis] = static_cast<int16_t>(intent.rStick[axis] * 511.0f);
    }
    sample.clTriggerL = intent.triggerL;
    sample.clTriggerR = intent.triggerR;
    static const bool logClassic = std::getenv("BASARA_LOG_CLASSIC") != nullptr;
    if (logClassic && chan == 0) {
        // The flash manager's busy pointer, message code, state and answer tell the save flow apart.
        static uint32_t last[7] = {};
        const uint32_t analog = static_cast<uint32_t>(static_cast<int32_t>(intent.lStick[0] * 7) + 8) |
                                static_cast<uint32_t>(static_cast<int32_t>(intent.lStick[1] * 7) + 8) << 4 |
                                static_cast<uint32_t>(static_cast<int32_t>(intent.rStick[0] * 7) + 8) << 8 |
                                static_cast<uint32_t>(static_cast<int32_t>(intent.rStick[1] * 7) + 8) << 12 |
                                static_cast<uint32_t>(intent.triggerL) << 16 | static_cast<uint32_t>(intent.triggerR) << 24;
        const uint32_t now[7] = {intent.cl, Memory::Read32(kGameButtonHold), Memory::Read32(0x80580E00),
                                 Memory::Read32(0x80580F3C), Memory::Read32(0x80580F40), Memory::Read32(0x80580F70), analog};
        if (std::memcmp(now, last, sizeof(now)) != 0) {
            std::memcpy(last, now, sizeof(now));
            RT_LOGF(RT_TAG_RUNTIME, "classic: cl=%04X ls=%.2f,%.2f rs=%.2f,%.2f lt=%d rt=%d game=%08X mgr=%08X code=%08X state=%X answer=%d\n",
                    now[0], intent.lStick[0], intent.lStick[1], intent.rStick[0], intent.rStick[1],
                    intent.triggerL, intent.triggerR, now[1], now[2], now[3], now[4],
                    static_cast<int32_t>(now[5]));
        }
    }
    return true;
}

void SetTouchPlusPad(bool on) {
    if (g_touchPlusPad.exchange(on) != on) {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (bool& announced : g_announced) announced = false;  // say again who plays what
        RT_LOGF(RT_TAG_RUNTIME, "gamepad plays player 2: %s\n",
                on ? "on (touch plays player 1, the gamepads players 2-4)" : "off");
    }
}

int PadPortFor(uint32_t chan) { return chan < PAD_MAX_CONTROLLERS ? PadPortForChannel(chan) : -1; }

bool TagSwapMode() { return g_tagMode.load(std::memory_order_relaxed); }

} // namespace VirtualRemote
