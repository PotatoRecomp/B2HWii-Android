#pragma once
// Stand-in for runtime/include/runtime_config.h in the native host checks: Config.toml as if empty.
#include <cstdint>

namespace RuntimeConfigFile {
inline int CheatMoneyMode() { return 0; }
inline uint32_t CheatMoneyAmount() { return 9'999'999u; }
inline uint32_t CheatMoneyOnceSeq() { return 0u; }
inline bool CheatInfiniteHp() { return false; }
inline bool CheatInfiniteBasara() { return false; }
inline bool CheatUnlockAll() { return false; }
inline float CheatCameraDistance() { return 1.0f; }
inline int CheatTopCameraAngle() { return 0; }
inline int CheatTopCameraDistance() { return 0; }
inline bool CheatCameraKeepSkills() { return true; }
} // namespace RuntimeConfigFile
