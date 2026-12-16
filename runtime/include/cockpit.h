#pragma once

#include <cstdint>

struct CpuContext;

// Proportional HUD's world-anchored 2D (hle/basara_cockpit.cpp): enemies' gauges, generals' plates and effects at
// projected points over their characters again. display_settings.cpp gives it the picture's aspect and the 2D's shape whenever it
// gives them to aurora (AuroraSetFill2DAspect): picture 0 is Fill 2D off.
void BasaraCockpit_SetFill2D(float picture, float shape);

// Argument hooks (abi_bridge.h ApplyRuntimeCallOptions), r3 the part: its anchor about to be added to its quad
// (8015EE78, 8015F210), and the part drawn (8015DF70, 8015E434); and the effects' 2D view set (800A0C58).
void BasaraCockpit_BeforeAnchorApply(CpuContext* ctx);
void BasaraCockpit_BeforePartDraw(CpuContext* ctx);
void BasaraCockpit_BeforeEffectView(CpuContext* ctx);
