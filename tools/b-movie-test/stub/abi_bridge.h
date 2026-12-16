#pragma once
// tools/b-movie-test: the dispatch the translated functions use (their bctrl and bctr go to the harness's table
// of translated functions, TestDispatch) and the redirect registry hle/basara_movie_native.cpp installs into.
#include "memory.h"
#include "ppc_runtime.h"

#include <cstdint>

void TestDispatch(uint32_t target, CpuContext* ctx);
inline void ApplyRuntimeCallOptions(uint32_t, CpuContext*) {}
inline void InvokeIndirectCpu(uint32_t target, CpuContext* ctx) { TestDispatch(target, ctx); }
inline void InvokeIndirectJump(uint32_t target, CpuContext* ctx) { TestDispatch(target, ctx); }
#define MKW_STATIC_TRANSLATED_CALL(Target, Entry, Context) do { ApplyRuntimeCallOptions(Target, Context); Entry(Context); } while (false)

struct RawDispatchRecord {
    uint32_t address = 0;
    void (*entry)(CpuContext*) = nullptr;
    uint32_t nonvolatileFprWriteMask = 0;
    bool preserveNonvolatileGprs = false;
};

class TranslatedFunctionRegistry {
public:
    static void SetRuntimeRedirect(const RawDispatchRecord* record) noexcept {
        if (redirectCount < 16) redirects[redirectCount++] = record;
    }
    static const RawDispatchRecord* FindRuntimeRedirect(uint32_t address) noexcept {
        for (unsigned i = 0; i < redirectCount; ++i) {
            if (redirects[i]->address == address) return redirects[i];
        }
        return nullptr;
    }
    inline static const RawDispatchRecord* redirects[16]{};
    inline static unsigned redirectCount = 0;
};
