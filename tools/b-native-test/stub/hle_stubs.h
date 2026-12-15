#pragma once
// Stand-in for runtime/include/hle_stubs.h in the native host checks: the context the natives see
// and the registration macros, which register nothing here.
#include <cstdint>
union PPC_FPR {
    uint64_t raw;
    double d;
};
struct CpuContext {
    uint32_t gpr[32];
    uint32_t cr, lr, ctr, xer, fpscr, pc;
    PPC_FPR fpr[32];
};
#define MKW_PPC_COLD __attribute__((cold, noinline))
#define PPC_NATIVE_OVERRIDE(addr_hex, name, ret_type, arg_list, call_list)
#define PPC_NATIVE_OVERRIDE_VOID(addr_hex, name, arg_list, call_list)
