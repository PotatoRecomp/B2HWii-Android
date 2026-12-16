#pragma once

#include <cstdint>

struct CpuContext;

// Top-down battle camera (hle/basara_topcam.cpp): the battle seen from above. Set from Config.toml [cheats]
// top_camera_angle / top_camera_distance at start and from the Android launcher through JNI; env BASARA_TOPCAM
// overrides both. Never in a LAN session (Cheats::Available). The setter may be called from any thread.
namespace TopCam {

// pitch: degrees above the horizon; distance: battle units from the character (about 10 a metre). Either 0 is off.
void SetView(int pitch, int distance);

// How far camera `cam` has eased into the top-down view this frame, 0 (the game's camera) to 1. The camera
// distance cheat's wider view gives way to it (cheats.cpp BasaraCheats_BeforePerspective).
float Blend(uint32_t cam);

} // namespace TopCam

// Argument hooks (abi_bridge.h ApplyRuntimeCallOptions): the main camera update's lookAt (802BF3AC) and
// perspective (802BF3F4) wrappers.
void BasaraTopCam_BeforeLookAt(CpuContext* ctx);
void BasaraTopCam_BeforePerspective(CpuContext* ctx);
