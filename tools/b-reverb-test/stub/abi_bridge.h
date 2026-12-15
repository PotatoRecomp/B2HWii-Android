#pragma once
#include <cstdint>
struct CpuContext {
    uint32_t gpr[32];
    struct { double d; } fpr[32];
};
struct RawDispatchRecord {
    uint32_t address;
    void (*entry)(CpuContext*);
    uint32_t nonvolatileFprWriteMask;
    bool preserveNonvolatileGprs;
};
struct TranslatedFunctionRegistry {
    static void SetRuntimeRedirect(const RawDispatchRecord*) {}
};
