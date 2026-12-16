#pragma once

#include <cstdint>

struct CpuContext;

// Proportional HUD's world-anchored 2D (hle/basara_cockpit.cpp): enemies' gauges, generals' plates and score popups
// over their characters again. display_settings.cpp gives it the picture's aspect and the 2D's shape whenever it
// gives them to aurora (AuroraSetFill2DAspect): picture 0 is Fill 2D off.
void BasaraCockpit_SetFill2D(float picture, float shape);

// Argument hooks (abi_bridge.h ApplyRuntimeCallOptions): the calls right after each cockpit class stores a
// projected, culled anchor x.
void BasaraCockpit_BeforeEnemyAnchorUse(CpuContext* ctx);
void BasaraCockpit_BeforePartShow(CpuContext* ctx);
void BasaraCockpit_BeforeScorePopupPart(CpuContext* ctx);
