#pragma once

#include <cstdint>

struct CpuContext;

// Native skinning (hle/basara_skinning.cpp): the game's two paired-single skinning loops, positions (801657C4) and
// normals (8016574C), run in host vectors for all but the last vertex or two, bit-identical to the translated code.
// Argument hooks (abi_bridge.h ApplyRuntimeCallOptions), r3 src, r4 the matrices, r5 dst, r6 the count: each moves
// r3 and r5 on and r6 down past the vertices it has done. BASARA_SKIN_NATIVE=0 turns them off.
void BasaraSkinning_BeforePositions(CpuContext* ctx);
void BasaraSkinning_BeforeNormals(CpuContext* ctx);
