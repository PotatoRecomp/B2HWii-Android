#pragma once

// A native AXFX ReverbHi, standard and Pro Logic II, for the game's two aux callbacks
// (axfx_reverb_native.cpp), bit-exact with the translated originals. Install, once at startup after
// network and lockstep play are decided and before guest code runs, routes the game's calls to them;
// in network or lockstep play, or with BASARA_REVERB_NATIVE=0, it does nothing and the translated
// reverbs run.
namespace AxfxReverbNative {
void Install();
} // namespace AxfxReverbNative
