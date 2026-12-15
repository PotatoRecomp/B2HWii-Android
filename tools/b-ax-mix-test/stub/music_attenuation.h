#pragma once
namespace MusicAttenuation {
inline float g_music = 1.0f, g_effects = 1.0f;
inline float MusicVolume() { return g_music; }
inline float SoundEffectsVolume() { return g_effects; }
}
