#pragma once

// A native AXFX ReverbHi (Pro Logic II) for the game's aux callback (axfx_reverb_native.cpp),
// bit-exact with the translated original. Install, once at startup after network and lockstep play
// are decided and before guest code runs, routes the game's calls to it; in network or lockstep
// play, or with BASARA_REVERB_NATIVE=0, it does nothing and the translated reverb runs.
namespace AxfxReverbNative {
void Install();
} // namespace AxfxReverbNative
