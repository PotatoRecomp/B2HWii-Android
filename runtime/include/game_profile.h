#pragma once

#include <cstdint>

// The game this runtime is built for: the per-game values of the tools shared with Sengoku Basara 3 Utage
// (gecko.cpp), so their own files can be the same in both trees; Utage's copy of this header holds S3HJ08's.
// The app's counterpart is GameInfo.java, aurora's is aurora/lib/game_profile.hpp.
namespace GameProfile {

// The disc's game ID (Wii NTSC-J).
inline constexpr char kGameId[] = "RBSJ08";

// The app's Java package as JNI spells it. GAME_JNI(GameActivity, nativeX) is
// Java_com_shiinobu_basara_GameActivity_nativeX; the extra level expands the package before ## pastes it.
#define GAME_JNI_PACKAGE com_shiinobu_basara
#define GAME_JNI_PASTE(pkg, cls, fn) Java_##pkg##_##cls##_##fn
#define GAME_JNI_NAME(pkg, cls, fn) GAME_JNI_PASTE(pkg, cls, fn)
#define GAME_JNI(cls, fn) GAME_JNI_NAME(GAME_JNI_PACKAGE, cls, fn)

// --- Gecko codes (gecko.cpp): main.dol's sections and the heap's place ----------------------------------------
// From main.dol's header (sha256 df624991..., config/basara/recomp.yml): .init 80004000, extab and extabindex
// up to 80028EE0, .text to 804931E0; .ctors, .dtors, .rodata to 804AA2E0; .data 804AA2E0-80511280; the DOL's
// bss 80511280-80669820 holds .bss to 8065FC80, .sdata (r13 = 80667C80) to 80662680, .sbss to 80663100, then
// .sdata2 (r2 = 8066B100) and .sbss2.

struct Range {
    uint32_t lo, hi;
};

// Where codes may write besides the heaps: .data, .bss, .sdata and .sbss, one run here. Not low memory,
// .init/.text, .ctors/.dtors/.rodata, .sdata2/.sbss2 (r2's constants), the stack or anything else.
inline constexpr Range kGeckoData[] = {
    {0x804AA2E0u, 0x80663100u},
};
inline constexpr uint32_t kGeckoCodeLo = 0x80004000u, kGeckoCodeHi = 0x804931E0u;  // .init to the end of .text
inline constexpr uint32_t kGeckoHeapLo = 0x8067B820u;       // __ArenaLo (system_bridge.cpp kMem1ArenaLoDefault)
inline constexpr uint32_t kGeckoMem1ArenaHi = 0x817FF8A0u;  // system_bridge.cpp's mem1ArenaHiDefault
inline constexpr uint32_t kGeckoMem2Lo = 0x90000800u, kGeckoMem2ArenaHi = 0x93400000u;
// A heap address a code names is moved by the game's heap offset from a Wii's, found from a game object both
// place in the heap: its pointer in the game's data and its address on a Wii. Utage's heap lies 0x2000
// higher than a Wii's. For this game no such object is measured yet (0): heap addresses are taken as they
// are, and system_bridge.cpp's arena top (MEM1 end minus the FST, as the apploader leaves it) stands for a
// Wii's.
inline constexpr uint32_t kGeckoWiiArenaHi = 0x817FF8A0u;
inline constexpr uint32_t kGeckoGameObjectPtr = 0, kGeckoWiiGameObject = 0;

} // namespace GameProfile
