// Save states: save the whole game into a slot and load it back, from the in-game menu. The engine, shared
// verbatim between the games of this runtime family; a game's own file (savestate_<game>.cpp) registers
// its hooks (savestate_core.h) and calls SaveState_FrameHead. It comes from SB3Utage's test build
// (feature/savestate 6440552, 5c8c72e, 5e2bae1: hle/savestate.cpp), whose design is the "rendezvous load"
// (D:/basara_scratch/savestate_research_v2.md, option (g)).
//
// Where: only at the game's frame head, where every guest thread but the one running the frame is parked
// in an HLE wait at a known site (SB3Utage's census: 100% of 16,435 frame heads). The park notes
// (SaveStateNoteWait, from the wait HLEs) say where: OSSleepThread on a queue (and the waits built on it:
// OSReceiveMessage, OSLockMutex, VIWaitForRetrace, OSJoinThread, a game's task wait), OSSleepTicks,
// OSSuspendThread of the running thread itself; a fiber that never ran is a park too (it starts from its
// entry and the guest OSThread, both in the state).
//
// Save: guest RAM (all-zero 64 KiB blocks left out), each parked thread's park record and register file,
// the main thread's registers, and the host state the game can see or that mirrors it: the time base,
// interrupts, VI, the AI DMA registers, the AX DSP mail state, the GX HLE state and TLUT objects, aurora's
// logical GX state (decoded registers, the GX API shadow, the register caches), the game's mirrors and a
// manifest of NAND /tmp. Copying RAM runs on the game thread (tens of ms); compression (zstd 1) and the
// file write run on a worker.
//
// Load: the file is read, checked and unpacked on the worker, then applied at a frame head of THIS process
// where the same threads are parked the same way (same sites, guest SPs and guest stack chains) and main
// is at the same guest SP and chain. RAM and host state go back, each parked thread gets its saved
// registers in its fiber record (taken back when it wakes), main gets its saved registers in the live
// context, and the register guards made before the load skip their restore (g_saveStateLoadEpoch,
// abi_bridge.h). No host stack is saved: this process's own parked host frames carry on, so a state
// survives an app restart. That holds because every translated frame on a parked chain reloads all its
// register locals from ctx after the call it is parked in: a call that can reach a thread switch is a
// full synchronization fence (translator: RuntimeNativeGuestEffectAnalyzer.AnalyzeBoundaryFlags marks
// SelectThread/SwitchTo/InvokeDirectCpu natives RequiresCompleteContext, GuestAbiContractAnalyzer
// propagates it to every caller, RegisterResidency.FromCalleeContract turns it into a full flush and
// reload). The wait HLEs' own host locals after waking are the park record's data (queue, r4 where read,
// interrupt level), which a load compares. Before a load the game's NAND save is copied to
// States/nand_backup.
//
// Refused (with the reason in the result): in deterministic/LAN play, while a NAND file is open or a NAND
// callback is pending, while GX is mid-draw, for the game's reasons (a movie), and when a state's header
// does not match this game, disc, patch, state layout or libmain build (BASARA_STATE_ANY_BUILD=1 lets
// another build's state load).
//
// Cost when unused: one relaxed atomic load per frame head, plus a few stores per guest thread park.
#include "hle/savestate/savestate_core.h"
#include "hle/savestate/savestate_format.h"

#include "abi_bridge.h"
#include "det_clock.h"
#include "fiber_manager.h"
#include "memory.h"
#include "runtime_config.h"
#include "runtime_log.h"
#include "hle/os/os_internal.h"
#include "hle/storage/nand_internal.h"
#include "hle/audio/ax_dsp.h"
#include "hle/gx/gx_internal.h"
#include <aurora/aurora.h>
#include <xxhash.h>
#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__) || defined(__linux__)
#include <link.h>
#endif

namespace OsHleInternal {
bool SleepTimerIsPending(uint32_t threadPtr);  // os_sleep.cpp
}
extern "C" bool AuroraGxThreadEnabled();
extern "C" uint64_t AuroraGxThreadMark();
extern "C" void AuroraGxThreadWaitMark(uint64_t ticket);
extern "C" void GX__LoadTexObj_80170f2c(uint32_t oa, uint32_t tid);

namespace SaveStateImpl {

using namespace SaveStateFormat;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

constexpr uint32_t kMainThread = kDefaultThreadContextAddr;  // os_internal.h: the thread the frame head runs on
constexpr int kSlots = 3;
constexpr double kSaveTimeoutSeconds = 3.0;
constexpr double kLoadTimeoutSeconds = 10.0;
constexpr uint64_t kFreeSpaceMargin = 64ull << 20;  // a save leaves this much free on the storage (B4S lesson)

const SaveStateGame* g_game = nullptr;

double Seconds(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); }
double Ms(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }

uint32_t Rd32(uint32_t a) {
    uint32_t v = 0;
    return ::Memory::TryRead32(a, v) ? v : 0xDEADDEADu;
}

const char* GameName() { return g_game != nullptr && g_game->name != nullptr ? g_game->name : "game"; }

// ---------------------------------------------------------------------------------------------------
// Park notes (the wait HLEs write them through SaveStateNoteWait; the game thread only).
WaitNotes g_notes;

// ---------------------------------------------------------------------------------------------------
// Identity.
std::string BuildId() {
    static const std::string id = [] {
#if defined(__ANDROID__) || defined(__linux__)
        struct Search {
            uintptr_t address;
            std::string out;
        } search{reinterpret_cast<uintptr_t>(&BuildId), {}};
        dl_iterate_phdr(
            [](dl_phdr_info* info, size_t, void* data) -> int {
                auto* s = static_cast<Search*>(data);
                bool mine = false;
                for (int i = 0; i < info->dlpi_phnum && !mine; ++i) {
                    const ElfW(Phdr)& ph = info->dlpi_phdr[i];
                    const uintptr_t start = info->dlpi_addr + ph.p_vaddr;
                    mine = ph.p_type == PT_LOAD && s->address >= start && s->address < start + ph.p_memsz;
                }
                if (!mine) return 0;
                for (int i = 0; i < info->dlpi_phnum; ++i) {
                    const ElfW(Phdr)& ph = info->dlpi_phdr[i];
                    if (ph.p_type != PT_NOTE) continue;
                    const auto* note = reinterpret_cast<const uint8_t*>(info->dlpi_addr + ph.p_vaddr);
                    const uint8_t* end = note + ph.p_memsz;
                    while (note + sizeof(ElfW(Nhdr)) <= end) {
                        const auto* h = reinterpret_cast<const ElfW(Nhdr)*>(note);
                        const uint8_t* name = note + sizeof(ElfW(Nhdr));
                        const uint8_t* desc = name + ((h->n_namesz + 3u) & ~3u);
                        if (h->n_type == NT_GNU_BUILD_ID && h->n_namesz == 4 && std::memcmp(name, "GNU", 4) == 0) {
                            char hex[3];
                            for (size_t k = 0; k < h->n_descsz && k < 20; ++k) {
                                std::snprintf(hex, sizeof(hex), "%02x", desc[k]);
                                s->out += hex;
                            }
                            return 1;
                        }
                        note = desc + ((h->n_descsz + 3u) & ~3u);
                    }
                }
                return 1;
            },
            &search);
        return search.out.empty() ? std::string("unknown") : search.out;
#else
        return std::string("pc-") + __DATE__ + " " + __TIME__;
#endif
    }();
    return id;
}

// The translation patch in use: the app sets BASARA_STATE_PATCH ("<id> <version>", "none").
std::string PatchIdentity() {
    const char* v = std::getenv("BASARA_STATE_PATCH");
    return v != nullptr && v[0] != '\0' ? std::string(v) : std::string("unknown");
}

std::string AppVersion() {
    const char* v = std::getenv("BASARA_APP_VERSION");
    return v != nullptr && v[0] != '\0' ? std::string(v) : std::string("pc");
}

bool EnvOn(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] != '\0' && v[0] != '0';
}

// BASARA_SAVESTATE=0 turns save states off whatever the app shows (any other value, or none, leaves the
// choice to the app's setting).
bool ForcedOff() {
    static const bool off = [] {
        const char* v = std::getenv("BASARA_SAVESTATE");
        return v != nullptr && v[0] == '0';
    }();
    return off;
}

// The disc header the game booted from (guest 0x80000000): game code + maker, and the version byte.
std::string GameId() {
    std::string id;
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t word = Rd32(0x80000000u + (i & ~3u));
        const char c = static_cast<char>((word >> (8 * (3 - (i & 3u)))) & 0xFFu);
        if (c < 0x20 || c > 0x7E) break;
        id.push_back(c);
    }
    return id;
}
uint32_t DiscRevision() { return Rd32(0x80000004u) & 0xFFu; }

fs::path StateDir() {
    static const fs::path dir = [] {
        if (const char* v = std::getenv("BASARA_STATE_DIR"); v != nullptr && v[0] != '\0') return fs::u8path(v);
        return RuntimeConfigFile::ApplicationDataDirectory() / "States";
    }();
    return dir;
}

fs::path SlotPath(int slot, const char* ext) { return StateDir() / ("slot" + std::to_string(slot) + ext); }

// ---------------------------------------------------------------------------------------------------
// Status for the app and the log.
std::mutex g_statusMutex;
std::string g_status;

void SetStatus(const std::string& s) {
    std::lock_guard<std::mutex> lock(g_statusMutex);
    g_status = s;
}

// ---------------------------------------------------------------------------------------------------
// One parked thread, as saved and as found.
struct ParkRec {
    ParkId id;
    CpuContext ctx{};
};
static_assert(std::is_trivially_copyable_v<ParkRec>, "kept in states as bytes");

uint64_t ChainOf(uint32_t sp) { return ChainHash(sp, Rd32); }

struct FiberView {
    uint32_t thread;
    bool terminated;
    bool scheduler;
    bool started;
    uint32_t entry;
    uint32_t entryArg;
    CpuContext ctx;
};

std::vector<FiberView> Fibers() {
    std::vector<FiberView> fibers;
    Fiber::GuestFiberManager::ForEachFiberForSaveState(
        [](void* user, uint32_t thread, Fiber::GuestFiber& f) {
            static_cast<std::vector<FiberView>*>(user)->push_back(
                {thread, f.terminated, f.isSchedulerFiber, f.started, f.entryPoint, f.entryArg, f.cpuContext});
        },
        &fibers);
    std::sort(fibers.begin(), fibers.end(), [](const FiberView& a, const FiberView& b) { return a.thread < b.thread; });
    return fibers;
}

// Every live non-main thread parked at a noted wait; false (with a reason) when one is not.
bool CollectParks(std::vector<ParkRec>& out, std::string& why) {
    char buf[160];
    for (const FiberView& f : Fibers()) {
        if (f.terminated || f.scheduler || f.thread == kMainThread) continue;
        const uint16_t osState = static_cast<uint16_t>(Rd32(f.thread + kThreadStateOffset) >> 16);
        if (osState == 0 || osState == kThreadStateMoribund) continue;  // not set up / moribund
        ParkRec r;
        r.id.thread = f.thread;
        r.ctx = f.ctx;
        if (!f.started) {
            // Never ran: it starts from its entry and the guest OSThread (fiber_manager.cpp FiberProc), so it
            // has no host frames to match; created and not yet resumed, or resumed and not yet picked.
            r.id.kind = kSaveStateWaitNotStarted;
            r.id.lr = f.entry;
            r.id.arg = f.entryArg;
            r.id.sp = Rd32(f.thread + 0x04u);
            out.push_back(r);
            continue;
        }
        const int32_t suspend = static_cast<int32_t>(Rd32(f.thread + kThreadSuspendOffset));
        const uint32_t queue = Rd32(f.thread + kThreadQueueOffset);
        const WaitNote* note = g_notes.Find(f.thread, false);
        if (note == nullptr || note->lr != f.ctx.lr || note->sp != f.ctx.gpr[1]) {
            std::snprintf(buf, sizeof(buf), "thread %08X is not parked at a known wait (lr %08X sp %08X, state %u)",
                          f.thread, f.ctx.lr, f.ctx.gpr[1], osState);
            why = buf;
            return false;
        }
        // Still in its wait: its fiber's registers are the ones it parked with (checked above), so its host
        // frames are still in the wait HLE's SelectThread, which is what a load continues. Woken and not yet
        // picked (READY: a lower-priority thread the frame head came before) is the same host continuation;
        // its OS state is guest RAM, which the load puts back.
        bool parked = false;
        switch (note->kind) {
        case kSaveStateWaitQueue:
            parked = (osState == kThreadStateWaiting && queue == note->arg) || osState == kThreadStateReady;
            break;
        case kSaveStateWaitTicks:
            parked = osState == kThreadStateReady && suspend > 0 && OsHleInternal::SleepTimerIsPending(f.thread);
            break;
        case kSaveStateWaitSuspend:
            parked = osState == kThreadStateReady;  // suspended, or resumed and not yet picked
            break;
        default:
            break;
        }
        if (!parked) {
            std::snprintf(buf, sizeof(buf), "thread %08X is running (state %u, suspend %d, wait kind %u at %08X)", f.thread,
                          osState, suspend, note->kind, note->lr);
            why = buf;
            return false;
        }
        r.id.kind = note->kind;
        r.id.lr = note->lr;
        r.id.sp = note->sp;
        r.id.arg = note->kind == kSaveStateWaitQueue ? note->arg : 0;  // a sleep's length is data, not identity
        r.id.r4 = note->r4;
        r.id.irq = note->irq;
        r.id.chain = ChainOf(note->sp);
        out.push_back(r);
    }
    return true;
}

// The saved return addresses up the guest stack from `sp` (the callers of the parked call), for the census:
// tools/b-savestate-sites.py checks each of them in the generated code (a full register reload after the call).
std::string ChainLrs(uint32_t sp) {
    std::string out;
    char buf[12];
    for (int i = 0; i < 12 && sp != 0; ++i) {
        const uint32_t back = Rd32(sp);
        if (back == 0xDEADDEADu || back == 0 || back <= sp || back - sp > 0x100000u) break;
        std::snprintf(buf, sizeof(buf), " %08X", Rd32(back + 4u));
        out += buf;
        sp = back;
    }
    return out;
}

// Every guest thread as the save or load sees it, for the log (the census that tells which wait sites a
// game has; SB3Utage's came from its research build, a new game's comes from here).
void LogCensus(const char* when) {
    RT_LOGF(RT_TAG_RUNTIME, "savestate: census %s:\n", when);
    for (const FiberView& f : Fibers()) {
        if (f.terminated || f.scheduler) continue;
        const uint16_t osState = static_cast<uint16_t>(Rd32(f.thread + kThreadStateOffset) >> 16);
        const WaitNote* note = g_notes.Find(f.thread, false);
        const uint32_t sp = note != nullptr ? note->sp : f.ctx.gpr[1];
        RT_LOGF(RT_TAG_RUNTIME,
                "savestate:   thread %08X state %u suspend %d queue %08X prio %u entry %08X%s live lr %08X sp %08X"
                " | note kind %u lr %08X sp %08X arg %08X r4 %08X irq %d | chain %016llx callers%s\n",
                f.thread, osState, static_cast<int32_t>(Rd32(f.thread + kThreadSuspendOffset)),
                Rd32(f.thread + kThreadQueueOffset), Rd32(f.thread + kThreadPriorityOffset), f.entry,
                f.started ? "" : " (not started)", f.ctx.lr, f.ctx.gpr[1], note != nullptr ? note->kind : 0u,
                note != nullptr ? note->lr : 0u, note != nullptr ? note->sp : 0u, note != nullptr ? note->arg : 0u,
                note != nullptr ? note->r4 : 0u, note != nullptr ? note->irq : 0, static_cast<unsigned long long>(ChainOf(sp)),
                ChainLrs(sp).c_str());
    }
}

// Anything that makes this frame head a bad place to save or load, beyond the threads.
bool HostBusy(std::string& why) {
    if (DetClock::Enabled()) {
        why = "deterministic/LAN play";
        return true;
    }
    if (g_game->sessionBlocks != nullptr && g_game->sessionBlocks(why)) return true;
    {
        std::lock_guard<std::mutex> lock(g_fdMutex);
        if (!g_fileHandles.empty()) {
            why = "a NAND file is open (saving)";
            return true;
        }
    }
    if (NandPendingCallbackCount() != 0) {
        why = "NAND callbacks pending";
        return true;
    }
    if (g_game->busy != nullptr && g_game->busy(why)) return true;
    if (g_hleGxState.inBegin || g_hleGxState.fifoByteCount != 0 || IsDisplayListActive()) {
        why = "GX is mid-draw";
        return true;
    }
    return false;
}

void Quiesce() {
    AxDspHle::JoinMixWorker();
    if (AuroraGxThreadEnabled()) AuroraGxThreadWaitMark(AuroraGxThreadMark());
    aurora_wait_for_frame_worker();
}

// ---------------------------------------------------------------------------------------------------
// Guest RAM: MEM1, MEM2, the area past MEM1 that memory.cpp maps, the locked cache (where mapped here).
std::vector<RamRegion> Regions() {
    const RamRegion all[] = {{0x80000000u, 24u << 20, nullptr}, {0x90000000u, 128u << 20, nullptr},
                             {0x81800000u, 2u << 20, nullptr}, {0xE0000000u, 0x4000u, nullptr}};
    std::vector<RamRegion> out;
    for (RamRegion r : all) {
        if (!::Memory::Contains(r.base, r.size)) continue;
        r.host = ::Memory::GetPointer(r.base, r.size);
        if (r.host != nullptr) out.push_back(r);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------
// GX HLE state (gx_internal.h globals).
struct GxHleBlob {
    GXAttrType vtxDesc[26];
    VtxAttrFmt vtxAttrFmt[8][26];
    HleGxState::VtxArray vtxArray[26];
    GXVtxFmt currentVtxFmt;
    float viewport[6];
    float projection[7];
    int32_t scissor[4];
    uint32_t alphaValid;
    TexCopyState texCopy;
    float zscale[3];
    BoundTexInfo bound[8];
};
static_assert(std::is_trivially_copyable_v<GxHleBlob>);

void CaptureGxHle(std::vector<uint8_t>& out) {
    GxHleBlob b{};
    std::memcpy(b.vtxDesc, g_hleGxState.vtxDesc, sizeof(b.vtxDesc));
    std::memcpy(b.vtxAttrFmt, g_hleGxState.vtxAttrFmt, sizeof(b.vtxAttrFmt));
    std::memcpy(b.vtxArray, g_hleGxState.vtxArray, sizeof(b.vtxArray));
    b.currentVtxFmt = g_hleGxState.currentVtxFmt;
    std::memcpy(b.viewport, g_viewportState, sizeof(b.viewport));
    std::memcpy(b.projection, g_projectionVector, sizeof(b.projection));
    b.scissor[0] = g_scissorLeft;
    b.scissor[1] = g_scissorTop;
    b.scissor[2] = g_scissorWidth;
    b.scissor[3] = g_scissorHeight;
    b.alphaValid = g_alphaCompareValid ? 1u : 0u;
    b.texCopy = g_texCopyState;
    GxSaveStateZScale(false, b.zscale);
    for (size_t i = 0; i < 8; ++i) b.bound[i] = g_boundTexMaps[i];
    Writer{out}.Pod(b);
    // The TLUT objects the game set up (the guest object itself is never written): addr, data, format, n.
    std::lock_guard<std::mutex> lock(g_tlutObjMutex);
    Writer w{out};
    w.Pod(static_cast<uint32_t>(g_TlutObjMeta.size()));
    for (const auto& [addr, meta] : g_TlutObjMeta) {
        w.Pod(addr);
        w.Pod(meta.dataAddr);
        w.Pod(meta.format);
        w.Pod(static_cast<uint32_t>(meta.entries));
    }
}

bool CheckGxHle(const uint8_t* p, size_t n) {
    Reader rd{p, n};
    GxHleBlob b{};
    uint32_t tluts = 0;
    return rd.Pod(b) && rd.Pod(tluts) && static_cast<size_t>(tluts) * 16u == n - rd.pos;
}

void RestoreGxHle(const uint8_t* p, size_t n, GxHleBlob& b) {
    Reader rd{p, n};
    uint32_t tluts = 0;
    rd.Pod(b);
    rd.Pod(tluts);
    std::memcpy(g_hleGxState.vtxDesc, b.vtxDesc, sizeof(b.vtxDesc));
    std::memcpy(g_hleGxState.vtxAttrFmt, b.vtxAttrFmt, sizeof(b.vtxAttrFmt));
    std::memcpy(g_hleGxState.vtxArray, b.vtxArray, sizeof(b.vtxArray));
    g_hleGxState.currentVtxFmt = b.currentVtxFmt;
    g_hleGxState.InvalidateVtxLayoutHash();
    std::memcpy(g_viewportState, b.viewport, sizeof(b.viewport));
    std::memcpy(g_projectionVector, b.projection, sizeof(b.projection));
    g_scissorLeft = b.scissor[0];
    g_scissorTop = b.scissor[1];
    g_scissorWidth = b.scissor[2];
    g_scissorHeight = b.scissor[3];
    g_alphaCompareValid = b.alphaValid != 0;
    g_texCopyState = b.texCopy;
    GxSaveStateZScale(true, b.zscale);
    for (auto& bound : g_boundTexMaps) bound = BoundTexInfo{};  // the next load of each slot goes to aurora
    std::lock_guard<std::mutex> lock(g_tlutObjMutex);
    for (uint32_t i = 0; i < tluts; ++i) {
        uint32_t addr = 0, data = 0, format = 0, entries = 0;
        rd.Pod(addr);
        rd.Pod(data);
        rd.Pod(format);
        rd.Pod(entries);
        SetTlutObjMeta(addr, data, format, static_cast<uint16_t>(entries)).dirty = true;  // rebuilt at its next load
    }
}

// The textures bound at the save, bound again where the guest object still describes the same texture
// (the game may skip loading a texture it thinks is still bound).
int RebindTextures(const GxHleBlob& b) {
    int rebound = 0;
    for (uint32_t slot = 0; slot < 8; ++slot) {
        const BoundTexInfo& saved = b.bound[slot];
        if (saved.objAddr == 0 || !::Memory::Contains(saved.objAddr, 32)) continue;
        const TexObjMeta now = ExtractTexObjMetaFromGuest(saved.objAddr);
        if (now.dataAddr != saved.dataAddr || now.width != saved.width || now.height != saved.height ||
            now.format != saved.format) {
            continue;
        }
        GX__LoadTexObj_80170f2c(saved.objAddr, slot);
        ++rebound;
    }
    return rebound;
}

// The engine's state layout: what makes the chunks of one build readable by another. A field added to
// CpuContext, a GX blob or the VI/AI word lists changes it, and such a state is refused at its header.
uint64_t LayoutHash() {
    const uint64_t parts[] = {kSchema,
                              sizeof(CpuContext),
                              sizeof(ParkRec),
                              sizeof(GxHleBlob),
                              aurora_savestate_gx_size(),
                              aurora_savestate_gx_layout(),
                              32u,  // VI words
                              8u};  // AI words
    return XXH3_64bits(parts, sizeof(parts));
}

// ---------------------------------------------------------------------------------------------------
// NAND /tmp: disc archives a game copies there (SB3Utage's MT Framework does). The state keeps a manifest
// (path, size, hash); the contents go once into States/tmpstore/<hash>.bin, so a fresh process gets them
// back at a load. A game that never writes /tmp keeps an empty manifest.
struct TmpEntry {
    std::string rel;
    uint64_t size = 0;
    uint64_t hash = 0;
};
struct TmpCacheEntry {
    uint64_t size = 0;
    int64_t mtime = 0;
    uint64_t hash = 0;
};
std::unordered_map<std::string, TmpCacheEntry> g_tmpHashCache;  // game thread only

fs::path TmpRoot() { return GetNandBasePath() / "tmp"; }
fs::path StorePath(uint64_t hash) {
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.bin", static_cast<unsigned long long>(hash));
    return StateDir() / "tmpstore" / name;
}

bool ReadFile(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) return false;
    in.seekg(0);
    out.resize(static_cast<size_t>(size));
    in.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(in) || size == 0;
}

// Written to <path>.tmp, then renamed over <path>.
bool WriteFileAtomic(const fs::path& path, const void* data, size_t size) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.flush();
        if (!out) return false;
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        fs::rename(tmp, path, ec);
    }
    return !ec;
}

int64_t MtimeOf(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return ec ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
}

// Game thread: the manifest; contents the store lacks are handed to the worker in `pending`.
void ScanTmp(std::vector<TmpEntry>& manifest, std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& pending) {
    std::error_code ec;
    const fs::path root = TmpRoot();
    if (!fs::is_directory(root, ec)) return;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path& path = it->path();
        const std::string rel = fs::relative(path, root, ec).generic_string();
        const uint64_t size = it->file_size(ec);
        const int64_t mtime = MtimeOf(path);
        TmpCacheEntry& cached = g_tmpHashCache[rel];
        if (cached.size != size || cached.mtime != mtime || cached.hash == 0) {
            std::vector<uint8_t> bytes;
            if (!ReadFile(path, bytes)) continue;
            cached = {bytes.size(), mtime, XXH3_64bits(bytes.data(), bytes.size()) | 1u};
            if (!fs::exists(StorePath(cached.hash), ec)) pending.emplace_back(cached.hash, std::move(bytes));
        }
        manifest.push_back({rel, cached.size, cached.hash});
    }
}

// Game thread, at a load: every file of the manifest in /tmp, from the store where it is missing or differs.
bool SyncTmp(const std::vector<TmpEntry>& manifest, int& copied, std::string& why) {
    copied = 0;
    const fs::path root = TmpRoot();
    std::error_code ec;
    for (const TmpEntry& e : manifest) {
        const fs::path dst = root / fs::u8path(e.rel);
        const auto cached = g_tmpHashCache.find(e.rel);
        const int64_t mtime = MtimeOf(dst);
        bool same = false;
        if (fs::is_regular_file(dst, ec) && fs::file_size(dst, ec) == e.size) {
            if (cached != g_tmpHashCache.end() && cached->second.size == e.size && cached->second.mtime == mtime) {
                same = cached->second.hash == e.hash;
            } else {
                std::vector<uint8_t> bytes;
                if (ReadFile(dst, bytes)) {
                    const uint64_t h = XXH3_64bits(bytes.data(), bytes.size()) | 1u;
                    g_tmpHashCache[e.rel] = {bytes.size(), mtime, h};
                    same = h == e.hash;
                }
            }
        }
        if (same) continue;
        std::vector<uint8_t> bytes;
        if (!ReadFile(StorePath(e.hash), bytes) || bytes.size() != e.size ||
            (XXH3_64bits(bytes.data(), bytes.size()) | 1u) != e.hash) {
            why = "NAND /tmp copy of " + e.rel + " is missing";
            return false;
        }
        if (!WriteFileAtomic(dst, bytes.data(), bytes.size())) {
            why = "could not write NAND /tmp/" + e.rel;
            return false;
        }
        g_tmpHashCache[e.rel] = {e.size, MtimeOf(dst), e.hash};
        ++copied;
    }
    return true;
}

void SerializeTmp(std::vector<uint8_t>& out, const std::vector<TmpEntry>& manifest) {
    Writer w{out};
    w.Pod(static_cast<uint32_t>(manifest.size()));
    for (const TmpEntry& e : manifest) {
        w.Str(e.rel);
        w.Pod(e.size);
        w.Pod(e.hash);
    }
}

bool ParseTmp(const uint8_t* p, size_t n, std::vector<TmpEntry>& manifest) {
    Reader rd{p, n};
    uint32_t count = 0;
    rd.Pod(count);
    for (uint32_t i = 0; i < count && rd.ok; ++i) {
        TmpEntry e;
        rd.Str(e.rel);
        rd.Pod(e.size);
        rd.Pod(e.hash);
        if (e.rel.find("..") != std::string::npos) return false;
        manifest.push_back(e);
    }
    return rd.ok && rd.pos == n;
}

// The game's own save, copied before a load (an old state then saved in game would overwrite newer progress).
bool BackupNandSave(std::string& where) {
    std::error_code ec;
    const fs::path data = GetNandBasePath() / fs::u8path(CurrentNandDataDir().substr(1));
    if (!fs::is_directory(data, ec)) return true;  // no save yet
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    const fs::path backups = StateDir() / "nand_backup";
    const fs::path dst = backups / stamp;
    fs::create_directories(dst, ec);
    fs::copy(data, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    where = dst.filename().string();
    // Keep the last five.
    std::vector<fs::path> all;
    for (const auto& e : fs::directory_iterator(backups, ec)) {
        if (e.is_directory(ec)) all.push_back(e.path());
    }
    std::sort(all.begin(), all.end());
    for (size_t i = 0; i + 5 < all.size(); ++i) fs::remove_all(all[i], ec);
    return true;
}

// ---------------------------------------------------------------------------------------------------
// A state in memory: header + chunks.
struct State {
    FileHeader header{};
    std::vector<uint8_t> payload;  // chunks
    // Parsed views into payload.
    const uint8_t* ram = nullptr;
    size_t ramSize = 0;
    CpuContext mainCtx{};
    uint64_t mainChain = 0;
    std::vector<ParkRec> parks;
    uint64_t timeBase = 0;
    uint32_t irqEnabled = 0, irqMask = 0;
    uint32_t vi[32] = {};
    uint32_t ai[8] = {};
    const uint8_t* ax = nullptr;
    size_t axSize = 0;
    const uint8_t* gxHle = nullptr;
    size_t gxHleSize = 0;
    const uint8_t* gxAurora = nullptr;
    size_t gxAuroraSize = 0;
    const uint8_t* mirrors = nullptr;
    size_t mirrorsSize = 0;
    std::vector<TmpEntry> tmp;
};

bool ParsePayload(State& s, std::string& why) {
    bool haveCpu = false, haveRam = false, haveOs = false, haveVi = false, haveAi = false;
    const auto here = Regions();
    const bool walked = ForEachChunk(
        s.payload.data(), s.payload.size(),
        [&](uint32_t fourcc, const uint8_t* body, size_t size) {
            Reader c{body, size};
            if (fourcc == Fourcc("RAM ")) {
                s.ram = body;
                s.ramSize = size;
                haveRam = CheckRam(body, size, here, why);
                return haveRam;
            }
            if (fourcc == Fourcc("CPU ")) {
                uint32_t ctxSize = 0, count = 0;
                c.Pod(ctxSize);
                if (ctxSize != sizeof(CpuContext)) {
                    why = "the state is from another build (register file)";
                    return false;
                }
                c.Pod(s.mainCtx);
                c.Pod(s.mainChain);
                c.Pod(count);
                for (uint32_t i = 0; i < count && c.ok; ++i) {
                    ParkRec r;
                    c.Pod(r);
                    s.parks.push_back(r);
                }
                haveCpu = c.ok && c.pos == c.n;
            } else if (fourcc == Fourcc("OS  ")) {
                c.Pod(s.timeBase);
                c.Pod(s.irqEnabled);
                c.Pod(s.irqMask);
                haveOs = c.ok;
            } else if (fourcc == Fourcc("VI  ")) {
                haveVi = c.Bytes(s.vi, sizeof(s.vi));
            } else if (fourcc == Fourcc("AI  ")) {
                haveAi = c.Bytes(s.ai, sizeof(s.ai));
            } else if (fourcc == Fourcc("AX  ")) {
                s.ax = body;
                s.axSize = size;
            } else if (fourcc == Fourcc("GXHL")) {
                s.gxHle = body;
                s.gxHleSize = size;
            } else if (fourcc == Fourcc("GXAU")) {
                s.gxAurora = body;
                s.gxAuroraSize = size;
            } else if (fourcc == Fourcc("HOOK")) {
                s.mirrors = body;
                s.mirrorsSize = size;
            } else if (fourcc == Fourcc("TMP ")) {
                if (!ParseTmp(body, size, s.tmp)) {
                    why = "the state is damaged (NAND manifest)";
                    return false;
                }
            }
            return c.ok;
        },
        why);
    if (!walked) return false;
    if (!haveCpu || !haveRam || !haveOs || !haveVi || !haveAi || s.ax == nullptr || s.gxAurora == nullptr ||
        s.gxHle == nullptr) {
        why = "the state is incomplete";
        return false;
    }
    if (s.gxAuroraSize != aurora_savestate_gx_size() || !CheckGxHle(s.gxHle, s.gxHleSize)) {
        why = "the state is from another build (GX state)";
        return false;
    }
    std::sort(s.parks.begin(), s.parks.end(), [](const ParkRec& a, const ParkRec& b) { return a.id.thread < b.id.thread; });
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Worker: compression and files, off the game thread.
std::mutex g_workMutex;
std::condition_variable g_workCv;
std::deque<std::function<void()>> g_work;
std::atomic<bool> g_workerBusy{false};

void Post(std::function<void()> job) {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread([] {
            for (;;) {
                std::function<void()> next;
                {
                    std::unique_lock<std::mutex> lock(g_workMutex);
                    g_workCv.wait(lock, [] { return !g_work.empty(); });
                    next = std::move(g_work.front());
                    g_work.pop_front();
                }
                next();
                g_workerBusy.store(false, std::memory_order_release);
            }
        }).detach();
    });
    g_workerBusy.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_workMutex);
        g_work.push_back(std::move(job));
    }
    g_workCv.notify_one();
}

// ---------------------------------------------------------------------------------------------------
// Requests. g_frameWork is the frame head's one check: nonzero while a request waits (or the PC test
// driver runs).
enum : int { kOpNone = 0, kOpSave = 1, kOpLoad = 2, kOpWriting = 3 };  // writing: a save's file is on the worker
std::atomic<int> g_frameWork{0};
// What the frame head should do: the op in the low byte, the slot above it, in one word so a request that
// loses the race never touches the running one's slot (Request publishes it with the compare-exchange).
std::atomic<int> g_op{kOpNone};
int OpOf(int v) { return v & 0xFF; }
int SlotOf(int v) { return v >> 8; }
std::atomic<bool> g_loadReady{false};  // the worker has the state unpacked in g_loadState
std::unique_ptr<State> g_loadState;    // written by the worker before g_loadReady, then the game thread's
std::atomic<int64_t> g_opSinceNs{0};   // steady_clock ticks: the request, or a load's state ready
std::string g_lastRefusal;             // game thread only
bool g_opStarted = false;              // game thread: the frame head has seen this request
bool g_censusLogged = false;           // game thread: this request's first refusal was logged with a census

void MarkOpSince() { g_opSinceNs.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed); }
Clock::time_point OpSince() { return Clock::time_point(Clock::duration(g_opSinceNs.load(std::memory_order_relaxed))); }
int g_loadsDone = 0, g_savesDone = 0;

// Test driver: BASARA_STATE_SCRIPT="SEC:save1,SEC:load1,..." (seconds from the first frame head),
// BASARA_STATE_REQ=<file> holding "save 1" / "load 2" (read every 15 frame heads, then deleted),
// BASARA_STATE_SHOTS=<dir> for frame captures after each save and load (BASARA_STATE_SHOT_EVERY=<s> also
// every s seconds).
struct ScriptStep {
    double at;
    int op;
    int slot;
};
std::vector<ScriptStep> g_script;
size_t g_scriptNext = 0;
std::string g_shotDir;
std::string g_reqFile;
Clock::time_point g_firstFrameHead{};
double g_shotEvery = 0.0;
double g_nextShot = 0.0;

// Game thread or worker (a save's write, a load's read): the result for the app, and the next request may
// come. The release store publishes g_opStarted to the next request's frame head (through Request's
// compare-exchange).
void Finish(const std::string& status) {
    SetStatus(status);
    g_opStarted = false;
    g_op.store(kOpNone, std::memory_order_release);
    if (g_script.empty() && g_reqFile.empty() && g_shotEvery <= 0.0) g_frameWork.store(0, std::memory_order_relaxed);
}

void RequestShot(const char* what, int n, uint32_t ahead) {
    if (g_shotDir.empty()) return;
    char name[64];
    std::snprintf(name, sizeof(name), "/state%02d_%s.bmp", n, what);
    static std::string s_path[4];  // aurora keeps the pointer's text: one per pending capture
    static int s_next = 0;
    std::string& path = s_path[s_next++ % 4];
    path = g_shotDir + name;
    aurora_request_frame_capture(aurora_current_frame() + ahead, path.c_str());
}

Expect Expected() {
    Expect e;
    e.magic = g_game->magic;
    e.gameId = GameId();
    e.discRevision = DiscRevision();
    e.patch = PatchIdentity();
    e.discHash = DVD_SaveStateFingerprint();
    e.layoutHash = LayoutHash();
    e.buildId = BuildId();
    e.anyBuild = EnvOn("BASARA_STATE_ANY_BUILD");
    return e;
}

// Game thread, at the first frame head after a load request: the identity this game expects (the disc header,
// the file table, the patch and the build, read where nothing changes them), then the file is read, checked
// and unpacked on the worker; a later frame head applies it once it is ready.
void PostLoad(int slot) {
    const Expect expect = Expected();
    // Read, check and unpack on the worker; the frame head applies it once it is ready.
    Post([slot, expect] {
        const auto t0 = Clock::now();
        auto state = std::make_unique<State>();
        const fs::path path = SlotPath(slot, ".sbs");
        std::ifstream in(path, std::ios::binary);
        std::string why;
        if (!in) {
            why = "slot " + std::to_string(slot) + " is empty";
        } else {
            in.read(reinterpret_cast<char*>(&state->header), sizeof(FileHeader));
            const FileHeader& h = state->header;
            if (!in) {
                why = "not a save state of this game";
            } else if (CheckHeader(h, expect, why)) {
                std::vector<uint8_t> comp(static_cast<size_t>(std::min<uint64_t>(h.compSize, 1ull << 31)));
                in.read(reinterpret_cast<char*>(comp.data()), static_cast<std::streamsize>(comp.size()));
                if (!in || h.rawSize > (1ull << 31) || h.compSize > (1ull << 31)) {
                    why = "the state file is cut short";
                } else {
                    state->payload.resize(static_cast<size_t>(h.rawSize));
                    const size_t got = ZSTD_decompress(state->payload.data(), state->payload.size(), comp.data(), comp.size());
                    if (ZSTD_isError(got) || got != h.rawSize ||
                        XXH3_64bits(state->payload.data(), state->payload.size()) != h.rawHash) {
                        why = "the state file is damaged";
                    } else {
                        ParsePayload(*state, why);
                    }
                }
            }
        }
        const double ms = Ms(t0, Clock::now());
        if (!why.empty()) {
            RT_LOGF(RT_TAG_RUNTIME, "savestate: load slot %d refused: %s (read %.0f ms)\n", slot, why.c_str(), ms);
            Finish("fail|" + std::to_string(slot) + "|" + why);
            return;
        }
        RT_LOGF(RT_TAG_RUNTIME,
                "savestate: slot %d read and unpacked in %.0f ms (%.1f MB file, %.1f MB unpacked, %s, saved by %s)\n",
                slot, ms, state->header.compSize / 1048576.0, state->header.rawSize / 1048576.0,
                Text(state->header.scene).c_str(), Text(state->header.appVersion).c_str());
        g_loadState = std::move(state);
        MarkOpSince();
        g_loadReady.store(true, std::memory_order_release);
    });
}

bool Request(int op, int slot) {
    if (slot < 1 || slot > kSlots || (op != kOpSave && op != kOpLoad)) return false;
    std::string why;
    if (g_game == nullptr) {
        why = "this game has no save states";
    } else if (ForcedOff()) {
        why = "save states are off (BASARA_SAVESTATE=0)";
    } else if (DetClock::Enabled()) {
        why = "not in LAN play";
    } else if (g_game->sessionBlocks != nullptr) {
        g_game->sessionBlocks(why);
    }
    if (!why.empty()) {
        SetStatus("off|" + std::to_string(slot) + "|" + why);
        return false;
    }
    SetStatus("");
    int expected = kOpNone;
    if (g_workerBusy.load(std::memory_order_acquire) || !g_op.compare_exchange_strong(expected, op | (slot << 8))) {
        SetStatus("busy|" + std::to_string(slot) + "|another save or load is still running");
        return false;
    }
    // The next frame head takes it from here: it starts the clock, and for a load it reads the identity this
    // game expects and posts the file's read (PostLoad).
    g_frameWork.store(1, std::memory_order_release);
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Save, at a frame head.
enum class Try { Done, Retry };

void Refuse(const std::string& why) {
    g_lastRefusal = why;
    if (!g_censusLogged) {
        g_censusLogged = true;
        RT_LOGF(RT_TAG_RUNTIME, "savestate: not at this frame head: %s (trying again for a few seconds)\n", why.c_str());
        LogCensus("at the first refusal");
    }
}

Try DoSave(CpuContext* ctx, int slot) {
    std::string why;
    std::vector<ParkRec> parks;
    if (HostBusy(why) || !CollectParks(parks, why)) {
        Refuse(why);
        return Try::Retry;
    }
    if (g_game->idleSite != nullptr) {
        for (const ParkRec& r : parks) {
            if (r.id.kind != kSaveStateWaitNotStarted && !g_game->idleSite(r.id.lr)) {
                char buf[120];
                std::snprintf(buf, sizeof(buf), "thread %08X is busy (waits at %08X: loading or saving)", r.id.thread, r.id.lr);
                Refuse(buf);
                return Try::Retry;
            }
        }
    }
    const auto t0 = Clock::now();
    Quiesce();
    aurora_flush_efb_copies_to_ram();

    // RAM straight into the payload (no second copy): the worst case reserved, untouched pages cost nothing.
    std::vector<uint8_t> payload;
    payload.reserve(160u << 20);
    size_t nonZero = 0;
    {
        const size_t at = BeginChunk(payload, Fourcc("RAM "));
        CaptureRam(payload, Regions(), nonZero);
        EndChunk(payload, at);
    }
    const auto tRam = Clock::now();

    std::vector<uint8_t> body;
    {
        Writer w{body};
        w.Pod(static_cast<uint32_t>(sizeof(CpuContext)));
        w.Pod(*ctx);
        w.Pod(ChainOf(ctx->gpr[1]));
        w.Pod(static_cast<uint32_t>(parks.size()));
        for (const ParkRec& r : parks) w.Pod(r);
    }
    PutChunk(payload, Fourcc("CPU "), body);

    body.clear();
    {
        Writer w{body};
        w.Pod(SaveStateTimeBase());
        w.Pod(static_cast<uint32_t>(OsHleInternal::g_interrupts_enabled.load() ? 1u : 0u));
        w.Pod(OsHleInternal::g_interrupt_mask.load());
    }
    PutChunk(payload, Fourcc("OS  "), body);

    uint32_t vi[32] = {};
    VI_SaveStateWords(false, vi, 32);
    body.assign(reinterpret_cast<uint8_t*>(vi), reinterpret_cast<uint8_t*>(vi) + sizeof(vi));
    PutChunk(payload, Fourcc("VI  "), body);
    uint32_t ai[8] = {};
    Audio_SaveStateWords(false, ai, 8);
    body.assign(reinterpret_cast<uint8_t*>(ai), reinterpret_cast<uint8_t*>(ai) + sizeof(ai));
    PutChunk(payload, Fourcc("AI  "), body);
    body.clear();
    AxDspHle::SaveStateBytes(body);
    PutChunk(payload, Fourcc("AX  "), body);
    body.clear();
    CaptureGxHle(body);
    PutChunk(payload, Fourcc("GXHL"), body);
    body.assign(aurora_savestate_gx_size(), 0);
    if (!aurora_savestate_gx_capture(body.data(), body.size())) {
        RT_LOGF(RT_TAG_RUNTIME, "savestate: save slot %d failed: the GX state could not be read\n", slot);
        Finish("fail|" + std::to_string(slot) + "|the GX state could not be read");
        return Try::Done;
    }
    PutChunk(payload, Fourcc("GXAU"), body);
    body.clear();
    if (g_game->captureMirrors != nullptr) g_game->captureMirrors(body);
    PutChunk(payload, Fourcc("HOOK"), body);

    std::vector<TmpEntry> manifest;
    auto pending = std::make_shared<std::vector<std::pair<uint64_t, std::vector<uint8_t>>>>();
    ScanTmp(manifest, *pending);
    body.clear();
    SerializeTmp(body, manifest);
    PutChunk(payload, Fourcc("TMP "), body);
    const auto t1 = Clock::now();

    const Expect expect = Expected();
    auto header = std::make_shared<FileHeader>();
    std::memset(header.get(), 0, sizeof(FileHeader));
    std::memcpy(header->magic, expect.magic.data(), 8);
    header->schema = kSchema;
    header->headerBytes = sizeof(FileHeader);
    CopyText(header->gameId, expect.gameId);
    header->discRevision = expect.discRevision;
    CopyText(header->buildId, expect.buildId);
    CopyText(header->appVersion, AppVersion());
    CopyText(header->patch, expect.patch);
    header->discHash = expect.discHash;
    header->layoutHash = expect.layoutHash;
    const std::string scene = g_game->sceneLabel != nullptr ? g_game->sceneLabel() : std::string("game");
    CopyText(header->scene, scene);
    header->unixTime = static_cast<int64_t>(std::time(nullptr));
    header->rawSize = payload.size();
    header->level = 1;
    header->slot = static_cast<uint32_t>(slot);
    header->saveMs = Ms(t0, t1);
    const double ramMs = Ms(t0, tRam);
    const size_t tmpFiles = manifest.size();
    const size_t tmpNew = pending->size();
    const size_t threads = parks.size();
    ++g_savesDone;
    LogCensus("at the save");
    RequestShot("save", g_savesDone + g_loadsDone, 2);
    g_op.store(kOpWriting | (slot << 8), std::memory_order_relaxed);  // done here; Finish ends it once the file is written
    auto shared = std::make_shared<std::vector<uint8_t>>(std::move(payload));
    Post([slot, header, shared, pending, ramMs, nonZero, tmpFiles, tmpNew, scene, threads] {
        const auto w0 = Clock::now();
        header->rawHash = XXH3_64bits(shared->data(), shared->size());
        std::vector<uint8_t> file(sizeof(FileHeader) + ZSTD_compressBound(shared->size()));
        const size_t comp = ZSTD_compress(file.data() + sizeof(FileHeader), file.size() - sizeof(FileHeader),
                                          shared->data(), shared->size(), 1);
        shared->clear();
        shared->shrink_to_fit();  // the raw copy (up to 150 MB) goes before the write
        const auto w1 = Clock::now();
        std::string why;
        if (ZSTD_isError(comp)) {
            why = std::string("compression failed: ") + ZSTD_getErrorName(comp);
        } else {
            header->compSize = comp;
            std::memcpy(file.data(), header.get(), sizeof(FileHeader));
            file.resize(sizeof(FileHeader) + comp);
            std::error_code ec;
            fs::create_directories(StateDir(), ec);
            const fs::space_info space = fs::space(StateDir(), ec);
            if (!ec && space.available < file.size() + kFreeSpaceMargin) {
                why = "not enough free storage for the state";
            } else {
                for (auto& [hash, bytes] : *pending) WriteFileAtomic(StorePath(hash), bytes.data(), bytes.size());
                if (!WriteFileAtomic(SlotPath(slot, ".sbs"), file.data(), file.size())) {
                    why = "could not write " + SlotPath(slot, ".sbs").string();
                } else {
                    // The slot's summary for the menu (the app reads it; no need to open the state).
                    char json[512];
                    std::snprintf(json, sizeof(json),
                                  "{\"slot\":%d,\"time\":%lld,\"scene\":\"%s\",\"patch\":\"%s\",\"bytes\":%zu,\"app\":\"%s\","
                                  "\"build\":\"%s\",\"schema\":%u}\n",
                                  slot, static_cast<long long>(header->unixTime), scene.c_str(), Text(header->patch).c_str(),
                                  file.size(), Text(header->appVersion).c_str(), Text(header->buildId).c_str(), kSchema);
                    WriteFileAtomic(SlotPath(slot, ".json"), json, std::strlen(json));
                }
            }
        }
        const auto w2 = Clock::now();
        if (!why.empty()) {
            RT_LOGF(RT_TAG_RUNTIME, "savestate: save slot %d failed: %s\n", slot, why.c_str());
            Finish("fail|" + std::to_string(slot) + "|" + why);
            return;
        }
        RT_LOGF(RT_TAG_RUNTIME,
                "savestate: SAVED slot %d (%s, %zu parked threads): game thread %.0f ms (RAM %.0f ms, %.1f MB non-zero), "
                "compress %.0f ms, write %.0f ms, file %.1f MB (raw %.1f MB), NAND /tmp %zu files (%zu new to the store)\n",
                slot, scene.c_str(), threads, header->saveMs, ramMs, nonZero / 1048576.0, Ms(w0, w1), Ms(w1, w2),
                header->compSize / 1048576.0, header->rawSize / 1048576.0, tmpFiles, tmpNew);
        char status[160];
        std::snprintf(status, sizeof(status), "saved|%d|%.1f MB|%.2f s", slot, (header->compSize + sizeof(FileHeader)) / 1048576.0,
                      (header->saveMs + Ms(w0, w2)) / 1000.0);
        Finish(status);
    });
    return Try::Done;
}

// ---------------------------------------------------------------------------------------------------
// Load, at a frame head of this process.
void DropLoad(int slot, const std::string& why) {
    RT_LOGF(RT_TAG_RUNTIME, "savestate: load slot %d refused: %s\n", slot, why.c_str());
    g_loadState.reset();
    g_loadReady.store(false, std::memory_order_relaxed);
    Finish("fail|" + std::to_string(slot) + "|" + why);
}

Try DoLoad(CpuContext* ctx, int slot) {
    State& s = *g_loadState;
    std::string why;
    std::vector<ParkRec> parks;
    if (HostBusy(why) || !CollectParks(parks, why)) {
        Refuse(why);
        return Try::Retry;
    }
    // The same threads parked the same way, and main at the same place.
    std::vector<ParkId> now, saved;
    for (const ParkRec& r : parks) now.push_back(r.id);
    for (const ParkRec& r : s.parks) saved.push_back(r.id);
    if (!SameParks(now, saved, why)) {
        Refuse(why);
        return Try::Retry;
    }
    if (ctx->gpr[1] != s.mainCtx.gpr[1] || (g_game->frameHeadLr != 0 && ctx->lr != s.mainCtx.lr) ||
        ChainOf(ctx->gpr[1]) != s.mainChain) {
        Refuse("the game loop is not at the saved frame head");
        return Try::Retry;
    }

    const auto t0 = Clock::now();
    Quiesce();
    aurora_flush_efb_copies_to_ram();  // a readback in flight would land on the loaded RAM
    std::string backup;
    if (!BackupNandSave(backup)) {
        DropLoad(slot, "the game's save could not be backed up");
        return Try::Done;
    }
    int tmpCopied = 0;
    if (!SyncTmp(s.tmp, tmpCopied, why)) {
        DropLoad(slot, why);
        return Try::Done;
    }
    const auto t1 = Clock::now();

    RestoreRam(s.ram, s.ramSize, Regions(), [](uint32_t base, uint32_t size) {
        // A RAM copy bumps none of the GX caches' write generations: notify the whole region, as a DMA.
        if (base == 0x80000000u || base == 0x90000000u) GxNotifyGuestRamDmaWrite(base, size);
    });
    const auto t2 = Clock::now();
    GxSaveStateResetCaches();
    GxHleBlob gx{};
    RestoreGxHle(s.gxHle, s.gxHleSize, gx);
    EnsureAuroraFrameActive();
    aurora_savestate_gx_restore(s.gxAurora, s.gxAuroraSize);
    const int rebound = RebindTextures(gx);
    SaveStateSetTimeBase(s.timeBase);
    OsHleInternal::g_interrupts_enabled.store(s.irqEnabled != 0);
    OsHleInternal::g_interrupt_mask.store(s.irqMask);
    VI_SaveStateWords(true, s.vi, 32);
    Audio_SaveStateWords(true, s.ai, 8);
    AxDspHle::LoadStateBytes(s.ax, s.axSize);
    if (g_game->restoreMirrors != nullptr) g_game->restoreMirrors(s.mirrors, s.mirrors != nullptr ? s.mirrorsSize : 0);

    // Registers: each parked thread's saved file goes into its fiber record (it takes it back when it
    // wakes, or starts from it), main's into the live context; the guards made before this skip their restore.
    struct Install {
        const std::vector<ParkRec>* parks;
        int done;
    } install{&s.parks, 0};
    Fiber::GuestFiberManager::ForEachFiberForSaveState(
        [](void* user, uint32_t thread, Fiber::GuestFiber& f) {
            auto* in = static_cast<Install*>(user);
            for (const ParkRec& r : *in->parks) {
                if (r.id.thread == thread) {
                    f.cpuContext = r.ctx;
                    ++in->done;
                }
            }
        },
        &install);
    *ctx = s.mainCtx;
    MkwApplyHostNiMode(ctx->fpscr);
    ++g_saveStateLoadEpoch;
    const auto t3 = Clock::now();

    ++g_loadsDone;
    RequestShot("load", g_savesDone + g_loadsDone, 2);
    RT_LOGF(RT_TAG_RUNTIME,
            "savestate: LOADED slot %d (%s, saved by %s) in %.0f ms (RAM %.0f ms, NAND backup %s and /tmp %d files copied %.0f ms), "
            "%d threads, %d textures bound again, %.1f s after the request\n",
            slot, Text(s.header.scene).c_str(), Text(s.header.appVersion).c_str(), Ms(t0, t3), Ms(t1, t2),
            backup.empty() ? "(no save)" : backup.c_str(), tmpCopied, Ms(t0, t1), install.done, rebound,
            Seconds(OpSince(), Clock::now()));
    char status[160];
    std::snprintf(status, sizeof(status), "loaded|%d|%s|%.2f s", slot, Text(s.header.scene).c_str(), Ms(t0, t3) / 1000.0);
    g_loadState.reset();
    g_loadReady.store(false, std::memory_order_relaxed);
    Finish(status);
    return Try::Done;
}

void PollTestDriver() {
    const auto now = Clock::now();
    if (g_firstFrameHead == Clock::time_point{}) g_firstFrameHead = now;
    if (g_op.load(std::memory_order_relaxed) != kOpNone) return;
    const double t = Seconds(g_firstFrameHead, now);
    if (g_shotEvery > 0.0 && !g_shotDir.empty() && t >= g_nextShot) {
        g_nextShot = t + g_shotEvery;
        static std::string s_path;
        char name[64];
        std::snprintf(name, sizeof(name), "/t%05.0f.bmp", t * 10.0);
        s_path = g_shotDir + name;
        aurora_request_frame_capture(aurora_current_frame() + 2, s_path.c_str());
    }
    if (g_scriptNext < g_script.size() && t >= g_script[g_scriptNext].at) {
        const ScriptStep step = g_script[g_scriptNext++];
        RT_LOGF(RT_TAG_RUNTIME, "savestate: test driver at %.1f s: %s slot %d\n", t, step.op == kOpSave ? "save" : "load",
                step.slot);
        Request(step.op, step.slot);
        return;
    }
    static uint32_t s_poll = 0;
    if (!g_reqFile.empty() && ++s_poll % 15 == 0) {
        std::ifstream in(g_reqFile);
        std::string op;
        int slot = 0;
        if (in >> op >> slot) {
            in.close();
            std::error_code ec;
            fs::remove(g_reqFile, ec);
            RT_LOGF(RT_TAG_RUNTIME, "savestate: request file: %s slot %d\n", op.c_str(), slot);
            Request(op == "save" ? kOpSave : kOpLoad, slot);
        }
    }
}

bool InitTestDriver() {
    if (const char* v = std::getenv("BASARA_STATE_SCRIPT"); v != nullptr) {
        for (const char* p = v; *p;) {
            char* end = nullptr;
            const double at = std::strtod(p, &end);
            if (end == p || *end != ':') break;
            p = end + 1;
            const int op = std::strncmp(p, "save", 4) == 0 ? kOpSave : std::strncmp(p, "load", 4) == 0 ? kOpLoad : kOpNone;
            if (op == kOpNone) break;
            const int slot = std::atoi(p + 4);
            g_script.push_back({at, op, slot});
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
    }
    if (const char* v = std::getenv("BASARA_STATE_SHOTS"); v != nullptr) g_shotDir = v;
    if (const char* v = std::getenv("BASARA_STATE_REQ"); v != nullptr) g_reqFile = v;
    if (const char* v = std::getenv("BASARA_STATE_SHOT_EVERY"); v != nullptr) g_shotEvery = std::atof(v);
    if (!g_script.empty() || !g_reqFile.empty() || g_shotEvery > 0.0) g_frameWork.store(1, std::memory_order_relaxed);
    return true;
}

bool FrameHeadSlow(CpuContext* ctx) {
    static const bool s_driver = InitTestDriver();  // after main() applied env.txt: the first frame head
    (void)s_driver;
    if (g_game == nullptr) {
        g_frameWork.store(0, std::memory_order_relaxed);
        return false;
    }
    PollTestDriver();
    const int word = g_op.load(std::memory_order_acquire);
    const int op = OpOf(word);
    if (op == kOpNone || op == kOpWriting) return false;
    const int slot = SlotOf(word);
    if (!g_opStarted) {
        g_opStarted = true;
        g_censusLogged = false;
        g_lastRefusal.clear();
        MarkOpSince();
        if (op == kOpLoad) {
            g_loadReady.store(false, std::memory_order_relaxed);
            PostLoad(slot);
            return false;
        }
    }
    if (op == kOpLoad && !g_loadReady.load(std::memory_order_acquire)) return false;  // still reading
    if (g_game->settle != nullptr) g_game->settle();
    const Try result = op == kOpSave ? DoSave(ctx, slot) : DoLoad(ctx, slot);
    if (result == Try::Done) return true;
    const double waited = Seconds(OpSince(), Clock::now());
    if (waited < (op == kOpSave ? kSaveTimeoutSeconds : kLoadTimeoutSeconds)) return false;
    RT_LOGF(RT_TAG_RUNTIME, "savestate: %s slot %d cancelled after %.1f s: %s\n", op == kOpSave ? "save" : "load", slot, waited,
            g_lastRefusal.c_str());
    LogCensus("at the cancel");
    if (op == kOpLoad) {
        g_loadState.reset();
        g_loadReady.store(false, std::memory_order_relaxed);
    }
    Finish(std::string(op == kOpSave ? "nosave|" : "noload|") + std::to_string(slot) + "|" + g_lastRefusal);
    return false;
}

} // namespace SaveStateImpl

void SaveStateRegisterGame(const SaveStateGame* game) { SaveStateImpl::g_game = game; }

int SaveStateSlots() { return SaveStateImpl::kSlots; }

bool SaveStateRequest(int op, int slot) { return SaveStateImpl::Request(op, slot); }

std::string SaveStateTakeResult() {
    std::string s;
    std::lock_guard<std::mutex> lock(SaveStateImpl::g_statusMutex);
    s.swap(SaveStateImpl::g_status);
    return s;
}

// The wait HLEs: every park (savestate_hooks.h).
void SaveStateNoteWait(uint32_t thread, uint32_t kind, uint32_t arg, uint32_t lr, uint32_t sp, uint32_t r4, int32_t irq) {
    SaveStateFormat::WaitNote* n = SaveStateImpl::g_notes.Find(thread, true);
    n->kind = kind;
    n->arg = arg;
    n->lr = lr;
    n->sp = sp;
    n->r4 = r4;
    n->irq = irq;
}

// The game's frame head.
bool SaveState_FrameHead(CpuContext* ctx) {
    if (SaveStateImpl::g_frameWork.load(std::memory_order_relaxed) == 0) {
        // The test driver's env is only known once main() has applied env.txt: look once, at the first frame head.
        static bool s_looked = false;
        if (s_looked) return false;
        s_looked = true;
    }
    return SaveStateImpl::FrameHeadSlow(ctx);
}
