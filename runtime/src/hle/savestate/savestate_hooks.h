#pragma once

// Save states: what the rest of the runtime calls or provides (savestate_core.cpp has the engine,
// savestate_core.h its API). Kept free of runtime types beyond CpuContext so the OS, VI, audio and GX
// files can include it cheaply. The same file serves every game of this runtime family (SB3Utage, B2H):
// what differs between games is in the game's own savestate_<game>.cpp.

#include <cstddef>
#include <cstdint>
#include <vector>

struct CpuContext;

// --- Where each guest thread parks (os_sleep.cpp, os_thread.cpp) ---------------------------------
// A park record per thread: the wait kind, its data argument, the guest return address and stack
// pointer, r4 when the wait's host code uses it after waking, and the interrupt level the wait HLE
// restores on wake. Only the game thread writes and reads them (every guest fiber runs on it).
enum : uint32_t {
    kSaveStateWaitQueue = 1,     // OSSleepThread on a thread queue (arg = the queue)
    kSaveStateWaitTicks = 2,     // OSSleepTicks (arg = ticks, low word; a sleep's length is data, not identity)
    kSaveStateWaitSuspend = 3,   // OSSuspendThread of the running thread itself
    kSaveStateWaitNotStarted = 4 // a fiber that has not run yet (taken from the fiber table, never noted)
};
void SaveStateNoteWait(uint32_t thread, uint32_t kind, uint32_t arg, uint32_t lr, uint32_t sp, uint32_t r4,
                       int32_t irq);

// The host code of a few waits reads r4 after waking: OSReceiveMessage's out pointer and OSSendMessage's
// message (os_message.cpp MsgQueueOp), OSJoinThread's out value (os_thread.cpp). They say so right before
// their OSSleepThread, which takes the mark back as it notes the park; every other caller leaves r4 out of
// the record (VIWaitForRetrace, OSLockMutex, a game's task wait: r4 there is whatever the caller left,
// and comparing it would refuse loads for nothing).
#if defined(__ELF__)
__attribute__((visibility("hidden")))
#endif
inline bool g_saveStateWaitUsesR4 = false;
inline void SaveStateMarkWaitUsesR4() { g_saveStateWaitUsesR4 = true; }
inline bool SaveStateTakeWaitUsesR4() {
    const bool uses = g_saveStateWaitUsesR4;
    g_saveStateWaitUsesR4 = false;
    return uses;
}

// --- The frame head (the game's own hook calls it) ------------------------------------------------
// A queued save or load, else nothing (one relaxed atomic load). True when one was done this call, so
// the caller can start its frame pacing over.
bool SaveState_FrameHead(CpuContext* ctx);

// --- State the subsystems keep on the host, saved and put back with a state ------------------------
uint64_t SaveStateTimeBase();                   // ppc_helpers.cpp: the time base now
void SaveStateSetTimeBase(uint64_t value);      // ...and a load moving it to the saved value
bool VI_SaveStateWords(bool restore, uint32_t* w, size_t n);     // vi.cpp: 32 words
bool Audio_SaveStateWords(bool restore, uint32_t* w, size_t n);  // audio.cpp: 8 words (AI DMA)
namespace AxDspHle {
void SaveStateBytes(std::vector<uint8_t>& out);                  // ax_mix.cpp: the DSP mail protocol
bool LoadStateBytes(const uint8_t* p, size_t n);
}
void GxSaveStateZScale(bool restore, float* v);  // gx_transform.cpp: 3 floats (a game without the HLE keeps zeros)
void GxSaveStateResetCaches();                   // gx_dl.cpp: what was sent to aurora, the DL scan caches
size_t NandPendingCallbackCount();               // nand_async.cpp: guest callbacks queued, not run yet
uint64_t DVD_SaveStateFingerprint();             // dvd.cpp: the published disc (FST + overlays)
