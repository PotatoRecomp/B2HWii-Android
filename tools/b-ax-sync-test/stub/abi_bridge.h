#pragma once
// Stand-in for runtime/include/abi_bridge.h in the __AXSyncPBs host check: the context the native sees
// and the registration macro, which registers nothing here.
#include <cstdint>
struct CpuContext {
    uint32_t gpr[32];
    uint32_t cr, lr, ctr, xer, fpscr, pc;
};
#define MKW_PPC_COLD __attribute__((cold, noinline))
#define REGISTER_NATIVE_FUNCTION_AS(address, fn, pretty_name)
