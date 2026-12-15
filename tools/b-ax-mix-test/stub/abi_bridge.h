#pragma once
#include <cstdint>
struct CpuContext {
    uint32_t gpr[32];
};
inline CpuContext* TryGetCpuContext() { return nullptr; }
inline CpuContext& GetPersistentCpuContext() { static CpuContext c{}; return c; }
struct CpuContextScope { explicit CpuContextScope(CpuContext*) {} };
inline void InvokeIndirectCpu(uint32_t, CpuContext*) {}
