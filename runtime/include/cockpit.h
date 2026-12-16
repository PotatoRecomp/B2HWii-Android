#pragma once

#include <cstdint>

struct CpuContext;

// Proportional HUD's world-anchored 2D (hle/basara_cockpit.cpp): enemies' gauges and generals' plates over their
// characters again. display_settings.cpp gives it the picture's aspect and the 2D's shape whenever it
// gives them to aurora (AuroraSetFill2DAspect): picture 0 is Fill 2D off.
void BasaraCockpit_SetFill2D(float picture, float shape);

// Argument hook (abi_bridge.h ApplyRuntimeCallOptions): a HUD part shown (r3 the part), every frame for what passed
// the cockpit's cull, after its anchor was stored.
void BasaraCockpit_BeforePartShow(CpuContext* ctx);
