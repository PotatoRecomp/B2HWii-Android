// Host check of the AX/DSP HLE mix (runtime/src/hle/audio): the reference sources (a git revision, built in
// namespace AxDspHleRef) and the working tree's run the same random command lists over the same random PB
// chains, sample data and aux buffers, each on its own copy of guest memory, and every byte of both
// copies (PB write-back, AI frame, aux and surround uploads, wiimote buses), the DSP mails and the speaker
// block must match after every frame. Covers the three PB layouts and detection, the three command
// layouts, ADPCM / PCM8 / PCM16 and odd formats, looping and ending voices, all SRC types and coefficient
// banks, filters, wiimote voices, PB updates (old layout), the compressor, the music split, the worker
// thread and the worker-safe paths with addresses outside MEM1/MEM2.
// Build and run (Linux or WSL):  ./run.sh [reference revision=133a886] [trials=400] [seed=1]
//   ./run.sh <rev> bench  times both builds on one battle-like frame list.
//   ./run.sh <rev> savestate [trials=200] [seed=1]  the working tree's AX state save and load (hle/savestate):
//   after a few frames the guest images and SaveStateBytes are kept, the next frames recorded, other frames
//   played over them (another session), then the images and LoadStateBytes put back and the same frames
//   played again: every mail, speaker block and guest byte must match the recording.
#include "abi_bridge.h"
#include "hle/audio/ax_internal.h"
#include "memory.h"
#include "music_attenuation.h"
#include "runtime_config.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace AxDspHle {
void TestBegin(bool worker, int pbLayout, int commandLayout, uint32_t crc);
uint64_t TestFrame(uint32_t cmdAddr, uint32_t words, bool onWorkerThread, bool* violation);
int TestPbLayout();
const uint8_t* TestSpeaker(uint32_t addr, uint32_t bytes);
void TestEnd();
// Save states (ax_mix.cpp, the working tree only).
void SaveStateBytes(std::vector<uint8_t>& out);
bool LoadStateBytes(const uint8_t* p, size_t n);
}
namespace AxDspHleRef {
void TestBegin(bool worker, int pbLayout, int commandLayout, uint32_t crc);
uint64_t TestFrame(uint32_t cmdAddr, uint32_t words, bool onWorkerThread, bool* violation);
int TestPbLayout();
const uint8_t* TestSpeaker(uint32_t addr, uint32_t bytes);
void TestEnd();
}

namespace {

constexpr size_t kMem1 = Memory::kMem1Size;
constexpr size_t kMem2 = Memory::kMem2Size;

struct Image {
    std::vector<uint8_t> mem1 = std::vector<uint8_t>(kMem1);
    std::vector<uint8_t> mem2 = std::vector<uint8_t>(kMem2);
    void Use() {
        Memory::mem1 = mem1.data();
        Memory::mem2 = mem2.data();
    }
};

Image g_ref, g_new;
std::mt19937 g_rng;

uint32_t R() { return g_rng(); }
uint32_t R(uint32_t n) { return n ? g_rng() % n : 0; }
bool Chance(uint32_t percent) { return R(100) < percent; }

// AXPBWii in halfwords (ax_internal.h of the working tree): the offsets the layouts cut around.
using AxDspHle::AXPBWii;
#define PBW(field) static_cast<uint32_t>(offsetof(AXPBWii, field) / 2)
constexpr uint32_t kPbWords = sizeof(AXPBWii) / 2;
constexpr uint32_t kUpdatesWord = PBW(updates);
constexpr uint32_t kUpdatesWords = sizeof(AxDspHle::PBUpdatesWii) / 2;
constexpr uint32_t kGapWord = PBW(hpf) + sizeof(AxDspHle::PBHighPassFilter) / 2;
constexpr uint32_t kGapEndWord = PBW(biquad) + sizeof(AxDspHle::PBBiquadFilter) / 2;

struct Segment {
    uint32_t guest, host, words;
};

// PBSegmentsForLayout, in words: 1 SkipBiquadGapOnly, 2 SkipUpdatesAndBiquadGap, 3/0 SkipUpdatesOnly.
std::vector<Segment> Segments(int layout) {
    switch (layout) {
    case 1:
        return {{0, 0, kGapWord}, {kGapWord, kGapEndWord, kPbWords - kGapEndWord}};
    case 2:
        return {{0, 0, kUpdatesWord},
                {kUpdatesWord, kUpdatesWord + kUpdatesWords, kGapWord - kUpdatesWord - kUpdatesWords},
                {kGapWord, kGapEndWord, kPbWords - kGapEndWord}};
    default:
        return {{0, 0, kUpdatesWord}, {kUpdatesWord, kUpdatesWord + kUpdatesWords, kPbWords - kUpdatesWord - kUpdatesWords}};
    }
}

uint32_t GuestWords(int layout) {
    uint32_t n = 0;
    for (const Segment& s : Segments(layout)) n = std::max(n, s.guest + s.words);
    return n;
}

void W16(uint32_t addr, uint16_t v) { Memory::Write16(addr, v); }
void W32(uint32_t addr, uint32_t v) { Memory::Write32(addr, v); }

// Guest addresses of the test's fixed regions (MEM1 unless noted).
constexpr uint32_t kCmd = 0x80200000u;
constexpr uint32_t kInit = 0x80210000u;
constexpr uint32_t kAux = 0x80220000u;     // 12 blocks of 96 words
constexpr uint32_t kOut = 0x80230000u;     // AI frame (lr), surround, wiimote
constexpr uint32_t kUpdates = 0x80240000u;
constexpr uint32_t kComp = 0x80250000u;
constexpr uint32_t kPbs = 0x80300000u;
constexpr uint32_t kSamples1 = 0x00400000u;  // ARAM byte offsets in MEM1
constexpr uint32_t kSamplesLen1 = 0x00800000u;
constexpr uint32_t kSamples2 = 0x10100000u;  // in MEM2
constexpr uint32_t kSamplesLen2 = 0x00400000u;

// An ARAM address in the units of the sample format's size field (0: nibbles, 1: bytes, 2: words).
uint32_t SampleAddr(uint32_t byteAddr, uint16_t format) {
    switch (format & 3u) {
    case 0: return byteAddr * 2 + R(16);
    case 1: return byteAddr;
    case 2: return byteAddr / 2;
    default: return byteAddr;
    }
}

uint32_t RandomSampleByte() {
    const uint32_t pick = R(100);
    if (pick < 60) return kSamples1 + R(kSamplesLen1);
    if (pick < 88) return kSamples2 + R(kSamplesLen2);
    if (pick < 94) return 0x017FF000u + R(0x1000);  // the last window of MEM1
    return 0x01800000u + R(0x800000);              // past MEM1 inside the 32 MB mask: reads as silence
}

struct Pb {
    uint16_t w[kPbWords];
};

Pb RandomPb(uint32_t self, uint32_t next, bool runningBias) {
    Pb pb{};
    for (uint16_t& v : pb.w) v = static_cast<uint16_t>(R());
    auto set = [&](uint32_t word, uint16_t v) { pb.w[word] = v; };
    set(0, static_cast<uint16_t>(next >> 16));
    set(1, static_cast<uint16_t>(next));
    const uint32_t thisPb = Chance(90) ? self : R();
    set(2, static_cast<uint16_t>(thisPb >> 16));
    set(3, static_cast<uint16_t>(thisPb));
    set(PBW(src_type), Chance(85) ? static_cast<uint16_t>(R(3)) : static_cast<uint16_t>(R()));  // src_type
    set(PBW(coef_select), Chance(90) ? static_cast<uint16_t>(R(4)) : static_cast<uint16_t>(R(8)));  // coef_select
    const uint32_t pick = R(100);
    set(PBW(running), pick < (runningBias ? 40u : 12u) ? 1 : (pick < 97 ? 0 : static_cast<uint16_t>(R(4))));  // running
    set(PBW(is_stream), static_cast<uint16_t>(R(2)));
    for (uint32_t i = 0; i < 12; ++i) {   // mixer: volume, delta
        set(PBW(mixer) + i * 2, static_cast<uint16_t>(R()));
        set(PBW(mixer) + 1 + i * 2, Chance(70) ? 0 : static_cast<uint16_t>(static_cast<int16_t>(R(129)) - 64));
    }
    // updates (only the SkipBiquadGapOnly layout carries them)
    for (uint32_t i = 0; i < 3; ++i) set(kUpdatesWord + i, Chance(30) ? static_cast<uint16_t>(R(5)) : 0);
    set(kUpdatesWord + 3, static_cast<uint16_t>(kUpdates >> 16));
    set(kUpdatesWord + 4, static_cast<uint16_t>(kUpdates + R(8) * 0x80));
    set(PBW(vol_env), static_cast<uint16_t>(R()));
    set(PBW(vol_env) + 1, Chance(60) ? 0 : static_cast<uint16_t>(static_cast<int16_t>(R(257)) - 128));
    // audio_addr
    const uint16_t formats[] = {0x00, 0x0A, 0x19, 0x00, 0x0A, 0x19};
    const uint16_t format = Chance(95) ? formats[R(6)] : static_cast<uint16_t>(R(0x40));
    set(PBW(audio_addr.looping), static_cast<uint16_t>(R(2)));
    set(PBW(audio_addr.sample_format), format);
    const uint32_t base = RandomSampleByte();
    const uint32_t cur = SampleAddr(base, format);
    const uint32_t loop = Chance(70) ? cur - R(std::min<uint32_t>(cur, 2000)) : SampleAddr(RandomSampleByte(), format);
    uint32_t end = Chance(60) ? cur + R(400) : cur + R(200000);
    if (Chance(10)) end = cur + 1 + R(3);
    if (Chance(5)) end = (end & ~15u) | R(2);  // the two nibble end cases
    const uint32_t curField = Chance(5) ? (cur | 0x80000000u) : cur;
    set(PBW(audio_addr.loop_addr_hi), static_cast<uint16_t>(loop >> 16));
    set(PBW(audio_addr.loop_addr_lo), static_cast<uint16_t>(loop));
    set(PBW(audio_addr.end_addr_hi), static_cast<uint16_t>(end >> 16));
    set(PBW(audio_addr.end_addr_lo), static_cast<uint16_t>(end));
    set(PBW(audio_addr.cur_addr_hi), static_cast<uint16_t>(curField >> 16));
    set(PBW(audio_addr.cur_addr_lo), static_cast<uint16_t>(curField));
    for (uint32_t i = 0; i < 16; ++i) set(PBW(adpcm.coefs) + i, static_cast<uint16_t>(static_cast<int16_t>(R(8193)) - 4096));
    set(PBW(adpcm.gain), static_cast<uint16_t>(Chance(50) ? 0 : R()));
    // src: ratio
    const uint32_t ratios[] = {0x10000u, 0x8000u, 0x5555u, 0xAC44u, 0x20000u, 0x0u};
    const uint32_t ratio = Chance(70) ? ratios[R(6)] : R(0x40001);
    set(PBW(src.ratio_hi), static_cast<uint16_t>(ratio >> 16));
    set(PBW(src.ratio_lo), static_cast<uint16_t>(ratio));
    set(PBW(lpf.on), static_cast<uint16_t>(R(2)));
    set(PBW(biquad.on), static_cast<uint16_t>(Chance(80) ? R(2) : R(3)));
    for (uint32_t i = PBW(biquad.b0); i <= PBW(biquad.a2); ++i) set(i, static_cast<uint16_t>(static_cast<int16_t>(R(4097)) - 2048));
    set(PBW(remote), Chance(25) ? 1 : 0);
    set(PBW(remote_iir.on), static_cast<uint16_t>(Chance(80) ? R(2) : R(3)));
    return pb;
}

void WritePb(uint32_t addr, const Pb& pb, int layout) {
    for (const Segment& s : Segments(layout)) {
        for (uint32_t i = 0; i < s.words; ++i) W16(addr + (s.guest + i) * 2, pb.w[s.host + i]);
    }
}

struct Frame {
    uint32_t words = 0;
};

struct Scene {
    int pbLayout = 0;       // as PBLayout: 0 Unknown, 1..3
    int commandLayout = 1;  // as AXCommandLayout: 0 Auto, 1 New, 2 NewNoOutputVolume, 3 Old
    uint32_t crc = 0;
    uint32_t pbCount = 0;
    uint32_t pbBytes = 0;
};

void FillRandom(std::vector<uint8_t>& mem, size_t from, size_t len) {
    for (size_t i = 0; i < len; i += 4) {
        const uint32_t v = R();
        std::memcpy(mem.data() + from + i, &v, std::min<size_t>(4, len - i));
    }
}

// Writes a whole scene into the reference image (Memory points at it).
Scene MakeScene(bool battle, bool offEndSafe) {
    Scene sc;
    const int layoutPick = static_cast<int>(R(10));
    sc.pbLayout = layoutPick < 2 ? 0 : 1 + (layoutPick % 3);
    sc.commandLayout = 1 + static_cast<int>(R(3));
    if (Chance(15)) sc.commandLayout = 0;
    sc.crc = Chance(30) ? 0 : (Chance(50) ? 0x347112bau : 0x7699af32u);
    const int effective = sc.pbLayout == 0 ? 3 : sc.pbLayout;
    sc.pbBytes = GuestWords(effective) * 2;
    sc.pbCount = battle ? 96 : 1 + R(128);
    // Fresh random everywhere the mix reads.
    FillRandom(g_ref.mem1, 0x200000, 0x60000);
    FillRandom(g_ref.mem1, kSamples1, kSamplesLen1);
    FillRandom(g_ref.mem1, 0x17FF000, 0x1000);
    FillRandom(g_ref.mem2, kSamples2 & 0x0FFFFFFFu, kSamplesLen2);
    // Update lists: offsets mostly inside the PB, values random.
    for (uint32_t i = 0; i < 8 * 32; ++i) {
        W16(kUpdates + i * 4, static_cast<uint16_t>(Chance(99) ? 2 + R(kPbWords - 2) : R()));  // rarely the link
        W16(kUpdates + i * 4 + 2, static_cast<uint16_t>(R()));
    }
    // Compressor tables: plausible gains.
    for (uint32_t i = 0; i < 0x4000; ++i) W16(kComp + i * 2, static_cast<uint16_t>(R(0x8001)));
    // The PB chain, in a shuffled order through the array.
    std::vector<uint32_t> order(sc.pbCount);
    for (uint32_t i = 0; i < sc.pbCount; ++i) order[i] = i;
    if (Chance(50)) std::shuffle(order.begin(), order.end(), g_rng);
    const uint32_t stride = (sc.pbBytes + 31) & ~31u;
    for (uint32_t k = 0; k < sc.pbCount; ++k) {
        const uint32_t self = kPbs + order[k] * stride;
        uint32_t next = k + 1 < sc.pbCount ? kPbs + order[k + 1] * stride : 0;
        if (k + 1 == sc.pbCount && offEndSafe && Chance(3)) next = 0x80000000u + 0x1800000u + R(0x100);  // off the end of MEM1
        WritePb(self, RandomPb(self, next, !battle || k < 12), effective);
    }
    return sc;
}

uint32_t g_head = 0;
uint32_t g_violations = 0;
uint64_t g_runningVoices = 0;

// A command list in the scene's layout: SETUP, PROCESS, then a random selection of the rest, END.
uint32_t MakeCommandList(const Scene& sc, bool battle) {
    const int layout = sc.commandLayout == 0 ? 1 : sc.commandLayout;
    const bool old = layout == 3;
    std::vector<uint16_t> cl;
    auto addr = [&](uint32_t a) {
        cl.push_back(static_cast<uint16_t>(a >> 16));
        cl.push_back(static_cast<uint16_t>(a));
    };
    auto op = [&](uint16_t newOp) { cl.push_back(old && newOp >= 4 ? static_cast<uint16_t>(newOp + 1) : newOp); };
    // SETUP's init block: 20 buses x (value hi, lo, delta).
    for (uint32_t i = 0; i < 20; ++i) {
        const uint32_t value = Chance(60) ? 0 : R();
        W16(kInit + i * 6, static_cast<uint16_t>(value >> 16));
        W16(kInit + i * 6 + 2, static_cast<uint16_t>(value));
        W16(kInit + i * 6 + 4, static_cast<uint16_t>(Chance(50) ? 0 : R()));
    }
    op(0);
    addr(kInit);
    if (old) {
        cl.push_back(4);  // SET_PB_ADDRESS
        addr(g_head);
        op(4);
    } else {
        op(4);
        addr(g_head);
    }
    const uint32_t extras = battle ? 6 : R(9);
    for (uint32_t e = 0; e < extras; ++e) {
        const uint32_t kind = battle ? e : R(9);
        switch (kind) {
        case 0: case 1: case 2:  // MIX_AUXA/B/C
            op(static_cast<uint16_t>(5 + kind));
            cl.push_back(static_cast<uint16_t>(Chance(30) ? 0x8000 : R()));
            addr(Chance(15) ? 0 : kAux + kind * 3 * 384);
            addr(kAux + (Chance(20) ? R(3) : kind) * 3 * 384);
            break;
        case 3: case 4: {  // UPL_AUXA/B
            op(static_cast<uint16_t>(8 + (kind - 3)));
            cl.push_back(static_cast<uint16_t>(R()));
            for (uint32_t s = 0; s < 6; ++s) addr(kAux + (R(9)) * 384);
            break;
        }
        case 5:  // COMPRESSOR
            op(0x0A);
            cl.push_back(static_cast<uint16_t>(R(0x8000)));
            cl.push_back(static_cast<uint16_t>(R(20)));
            addr(kComp);
            break;
        case 6: case 7:  // OUTPUT / OUTPUT_DPL2
            op(static_cast<uint16_t>(kind == 6 ? 0x0B : 0x0C));
            if (layout == 1) cl.push_back(static_cast<uint16_t>(Chance(40) ? 0x8000 : R()));
            addr(kOut + 0x1000);  // surround
            addr(kOut);           // AI frame
            break;
        case 8:  // WM_OUTPUT
            op(0x0D);
            for (uint32_t s = 0; s < 4; ++s) addr(kOut + 0x2000 + s * 0x100);
            break;
        }
    }
    if (battle || Chance(80)) {
        op(0x0B);
        if (layout == 1) cl.push_back(0x8000);
        addr(kOut + 0x1000);
        addr(kOut);
    }
    if (Chance(10)) {
        op(static_cast<uint16_t>(1 + R(3)));  // ADD_TO_LR / SUB_TO_LR / ADD_SUB_TO_LR
        addr(kAux);
    }
    op(0x0E);
    for (size_t i = 0; i < cl.size(); ++i) W16(kCmd + static_cast<uint32_t>(i * 2), cl[i]);
    return static_cast<uint32_t>(cl.size());
}

// What the game changes between frames (__AXSyncPBs): some voices start or stop, volumes move.
void TouchPbs(const Scene& sc) {
    const int layout = sc.pbLayout == 0 ? 3 : sc.pbLayout;
    const uint32_t stride = (sc.pbBytes + 31) & ~31u;
    for (uint32_t n = R(6); n > 0; --n) {
        const uint32_t pb = kPbs + R(sc.pbCount) * stride;
        W16(pb + PBW(running) * 2, Chance(70) ? 1 : 0);
        W16(pb + PBW(mixer) * 2, static_cast<uint16_t>(R()));
        (void)layout;
    }
}

size_t FirstDiff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    const size_t n = a.size();
    if (std::memcmp(a.data(), b.data(), n) == 0) return SIZE_MAX;
    for (size_t i = 0; i < n; ++i) if (a[i] != b[i]) return i;
    return SIZE_MAX;
}

bool Compare(const char* what, int trial, int frame) {
    const size_t d1 = FirstDiff(g_ref.mem1, g_new.mem1);
    const size_t d2 = FirstDiff(g_ref.mem2, g_new.mem2);
    if (d1 == SIZE_MAX && d2 == SIZE_MAX) return true;
    if (d1 != SIZE_MAX) {
        std::printf("trial %d frame %d (%s): MEM1 differs at 0x%08zX: ref %02X new %02X\n", trial, frame, what,
                    d1 + 0x80000000u, g_ref.mem1[d1], g_new.mem1[d1]);
    } else {
        std::printf("trial %d frame %d (%s): MEM2 differs at 0x%08zX\n", trial, frame, what, d2 + 0x90000000u);
    }
    return false;
}

struct Mode {
    bool worker;
    bool workerPaths;
};

int RunTrials(int trials) {
    int failures = 0;
    uint64_t frames = 0;
    for (int trial = 0; trial < trials && failures < 5; ++trial) {
        const bool battle = Chance(30);
        const Mode mode{Chance(40), Chance(50)};
        g_ref.Use();
        const Scene sc = MakeScene(battle, mode.worker || mode.workerPaths);
        // The chain head is where the first PB in chain order sits: find it by walking from any PB... the
        // scene writer keeps it in order[0]; recover it from the PB whose this_pb is not anyone's next.
        {
            const uint32_t stride = (sc.pbBytes + 31) & ~31u;
            std::vector<bool> isNext(sc.pbCount, false);
            for (uint32_t i = 0; i < sc.pbCount; ++i) {
                const uint32_t next = Memory::Read32(kPbs + i * stride);
                if (next >= kPbs && next < kPbs + sc.pbCount * stride && (next - kPbs) % stride == 0) {
                    isNext[(next - kPbs) / stride] = true;
                }
            }
            g_head = kPbs;
            for (uint32_t i = 0; i < sc.pbCount; ++i) {
                if (!isNext[i]) { g_head = kPbs + i * stride; break; }
            }
        }
        if (Chance(30)) {
            MusicAttenuation::g_music = 0.5f;
            MusicAttenuation::g_effects = 0.8f;
        } else {
            MusicAttenuation::g_music = MusicAttenuation::g_effects = 1.0f;
        }
        uint32_t words = MakeCommandList(sc, battle);
        std::memcpy(g_new.mem1.data(), g_ref.mem1.data(), kMem1);
        std::memcpy(g_new.mem2.data(), g_ref.mem2.data(), kMem2);
        g_ref.Use();
        AxDspHleRef::TestBegin(mode.worker, sc.pbLayout, sc.commandLayout, sc.crc);
        g_new.Use();
        AxDspHle::TestBegin(mode.worker, sc.pbLayout, sc.commandLayout, sc.crc);
        if (!Compare("init", trial, -1)) { ++failures; continue; }
        const int frameCount = 2 + static_cast<int>(R(10));
        for (int f = 0; f < frameCount; ++f) {
            if (f > 0) {
                const uint32_t pick = R(4);
                g_ref.Use();
                if (pick == 0) words = MakeCommandList(sc, battle);
                TouchPbs(sc);
                std::memcpy(g_new.mem1.data(), g_ref.mem1.data(), kMem1);  // carry the ref's edits over
                // (both images were equal before the edit; copying keeps them equal)
            }
            g_ref.Use();
            if (sc.pbLayout != 0) {  // coverage: voices running at the start of this frame
                const uint32_t stride = (sc.pbBytes + 31) & ~31u;
                for (uint32_t i = 0; i < sc.pbCount; ++i) g_runningVoices += Memory::Read16(kPbs + i * stride + PBW(running) * 2) == 1;
            }
            bool violationRef = false, violationNew = false;
            const uint64_t mailsRef = AxDspHleRef::TestFrame(kCmd, words, !mode.worker && mode.workerPaths, &violationRef);
            const uint8_t* spRef = AxDspHleRef::TestSpeaker(kOut, 384);
            std::vector<uint8_t> speakerRef(spRef ? spRef : nullptr, spRef ? spRef + 384 : nullptr);
            g_new.Use();
            const uint64_t mailsNew = AxDspHle::TestFrame(kCmd, words, !mode.worker && mode.workerPaths, &violationNew);
            const uint8_t* spNew = AxDspHle::TestSpeaker(kOut, 384);
            std::vector<uint8_t> speakerNew(spNew ? spNew : nullptr, spNew ? spNew + 384 : nullptr);
            ++frames;
            bool ok = Compare("mix", trial, f);
            if (violationRef != violationNew) { std::printf("trial %d frame %d: guest access violation in one build only\n", trial, f); ok = false; }
            if (mailsRef != mailsNew) { std::printf("trial %d frame %d: DSP mails differ\n", trial, f); ok = false; }
            if (speakerRef != speakerNew) { std::printf("trial %d frame %d: speaker block differs\n", trial, f); ok = false; }
            if (AxDspHleRef::TestPbLayout() != AxDspHle::TestPbLayout()) {
                std::printf("trial %d frame %d: detected PB layout differs\n", trial, f);
                ok = false;
            }
            if (ok && violationRef) {
                if (++g_violations <= 6 && std::getenv("AX_TEST_VERBOSE")) {
                    std::printf("trial %d frame %d: guest access violation at %08X (layout %d/%d)\n", trial, f,
                                Memory::lastViolation, sc.pbLayout, sc.commandLayout);
                }
                break;  // the mail state is mid-command-list in both: next scene
            }
            if (!ok) {
                std::printf("  scene: pb layout %d, command layout %d, crc %08X, %u PBs, worker %d, worker paths %d\n",
                            sc.pbLayout, sc.commandLayout, sc.crc, sc.pbCount, mode.worker, mode.workerPaths);
                ++failures;
                break;
            }
            // Keep the new image identical for the next frame's start (it is, if this one matched).
        }
    }
    std::printf("%llu running voice frames mixed\n", static_cast<unsigned long long>(g_runningVoices));
    std::printf("%llu frames over %d trials (%u ended on the same guest access violation), %d failed\n", static_cast<unsigned long long>(frames), trials, g_violations, failures);
    return failures;
}

// Save states: one scene on the working tree's build only. Frames after the save point are made from the
// random stream as it stood there, so a replay gets the very same command lists and PB edits.
struct Played {
    uint64_t mails = 0;
    std::vector<uint8_t> speaker;
    uint64_t image = 0;
    bool violation = false;
};

uint64_t ImageHash() {
    uint64_t h = 1469598103934665603ull;
    for (const auto* v : {&g_new.mem1, &g_new.mem2}) {
        const uint64_t* w = reinterpret_cast<const uint64_t*>(v->data());
        for (size_t i = 0; i < v->size() / 8; ++i) h = (h ^ w[i]) * 1099511628211ull;
    }
    return h;
}

Played PlayFrame(const Scene& sc, bool battle, uint32_t& words, bool workerPaths, bool edit) {
    if (edit) {
        if (R(4) == 0) words = MakeCommandList(sc, battle);
        TouchPbs(sc);
    }
    Played p;
    p.mails = AxDspHle::TestFrame(kCmd, words, workerPaths, &p.violation);
    const uint8_t* sp = AxDspHle::TestSpeaker(kOut, 384);
    if (sp != nullptr) p.speaker.assign(sp, sp + 384);
    p.image = ImageHash();
    return p;
}

int RunSaveStateTrials(int trials) {
    int failures = 0, compared = 0, skipped = 0;
    for (int trial = 0; trial < trials && failures < 5; ++trial) {
        const bool battle = Chance(30);
        const Mode mode{Chance(40), Chance(50)};
        g_ref.Use();
        const Scene sc = MakeScene(battle, false);
        {
            const uint32_t stride = (sc.pbBytes + 31) & ~31u;
            std::vector<bool> isNext(sc.pbCount, false);
            for (uint32_t i = 0; i < sc.pbCount; ++i) {
                const uint32_t next = Memory::Read32(kPbs + i * stride);
                if (next >= kPbs && next < kPbs + sc.pbCount * stride && (next - kPbs) % stride == 0) {
                    isNext[(next - kPbs) / stride] = true;
                }
            }
            g_head = kPbs;
            for (uint32_t i = 0; i < sc.pbCount; ++i) {
                if (!isNext[i]) { g_head = kPbs + i * stride; break; }
            }
        }
        MusicAttenuation::g_music = MusicAttenuation::g_effects = 1.0f;
        uint32_t words = MakeCommandList(sc, battle);
        std::memcpy(g_new.mem1.data(), g_ref.mem1.data(), kMem1);
        std::memcpy(g_new.mem2.data(), g_ref.mem2.data(), kMem2);
        g_new.Use();
        AxDspHle::TestBegin(mode.worker, sc.pbLayout, sc.commandLayout, sc.crc);
        const bool workerPaths = !mode.worker && mode.workerPaths;
        bool violated = false;
        const int before = 1 + static_cast<int>(R(6));
        for (int f = 0; f < before && !violated; ++f) violated = PlayFrame(sc, battle, words, workerPaths, f > 0).violation;
        if (violated) { ++skipped; continue; }  // a guest access violation leaves the mails mid-list
        // The save point.
        Image saved = g_new;
        std::vector<uint8_t> ax;
        AxDspHle::SaveStateBytes(ax);
        const int after = 2 + static_cast<int>(R(6));
        const std::mt19937 rngAtSave = g_rng;  // after every draw the save point itself makes
        const uint32_t wordsAtSave = words;
        std::vector<Played> recorded;
        Image firstFrame;  // the image after the first recorded frame, to name the first differing byte
        for (int f = 0; f < after; ++f) {
            recorded.push_back(PlayFrame(sc, battle, words, workerPaths, true));
            if (f == 0) firstFrame = g_new;
        }
        // Another session: other frames move the mail state, the carried volumes and the guest images on.
        for (int f = 0, n = 1 + static_cast<int>(R(5)); f < n; ++f) PlayFrame(sc, battle, words, workerPaths, true);
        // The load: images and AX state back, the random stream and the command list as they were.
        std::memcpy(g_new.mem1.data(), saved.mem1.data(), kMem1);
        std::memcpy(g_new.mem2.data(), saved.mem2.data(), kMem2);
        if (!AxDspHle::LoadStateBytes(ax.data(), ax.size())) {
            std::printf("trial %d: LoadStateBytes refused its own %zu bytes\n", trial, ax.size());
            ++failures;
            continue;
        }
        g_rng = rngAtSave;
        words = wordsAtSave;
        bool ok = true;
        for (int f = 0; f < after && ok; ++f) {
            const Played p = PlayFrame(sc, battle, words, workerPaths, true);
            const Played& r = recorded[static_cast<size_t>(f)];
            if (p.violation != r.violation) { std::printf("trial %d frame %d: violation differs after the load\n", trial, f); ok = false; }
            if (p.mails != r.mails) { std::printf("trial %d frame %d: DSP mails differ after the load\n", trial, f); ok = false; }
            if (p.speaker != r.speaker) { std::printf("trial %d frame %d: speaker block differs after the load\n", trial, f); ok = false; }
            if (p.image != r.image) {
                std::printf("trial %d frame %d: guest memory differs after the load\n", trial, f);
                if (f == 0) {
                    const size_t d1 = FirstDiff(firstFrame.mem1, g_new.mem1), d2 = FirstDiff(firstFrame.mem2, g_new.mem2);
                    if (d1 != SIZE_MAX) std::printf("  first at MEM1 0x%08zX: recorded %02X, replayed %02X\n", d1 + 0x80000000u, firstFrame.mem1[d1], g_new.mem1[d1]);
                    if (d2 != SIZE_MAX) std::printf("  first at MEM2 0x%08zX\n", d2 + 0x90000000u);
                }
                ok = false;
            }
            if (r.violation) break;
            ++compared;
        }
        // A cut or padded state is refused and changes nothing that the next good load would not set.
        if (ok && (AxDspHle::LoadStateBytes(ax.data(), ax.size() - 1) || AxDspHle::LoadStateBytes(ax.data(), 8))) {
            std::printf("trial %d: a damaged AX state was taken\n", trial);
            ok = false;
        }
        if (!ok) {
            std::printf("  scene: pb layout %d, command layout %d, crc %08X, %u PBs, worker %d, worker paths %d\n", sc.pbLayout,
                        sc.commandLayout, sc.crc, sc.pbCount, mode.worker, mode.workerPaths);
            ++failures;
        }
    }
    std::printf("save states: %d frames replayed after a load over %d trials (%d skipped on a guest access violation), %d failed\n",
                compared, trials, skipped, failures);
    return failures;
}

// A battle-like frame list: 96 PBs, about 10 voices running, the usual command list.
int Bench() {
    g_ref.Use();
    Scene sc;
    for (;;) {
        sc = MakeScene(true, false);
        if (sc.pbLayout != 0) break;
    }
    sc.commandLayout = 1;
    {
        const uint32_t stride = (sc.pbBytes + 31) & ~31u;
        std::vector<bool> isNext(sc.pbCount, false);
        for (uint32_t i = 0; i < sc.pbCount; ++i) {
            const uint32_t next = Memory::Read32(kPbs + i * stride);
            if (next >= kPbs && next < kPbs + sc.pbCount * stride) isNext[(next - kPbs) / stride] = true;
        }
        for (uint32_t i = 0; i < sc.pbCount; ++i) if (!isNext[i]) { g_head = kPbs + i * stride; break; }
    }
    const uint32_t words = MakeCommandList(sc, true);
    std::memcpy(g_new.mem1.data(), g_ref.mem1.data(), kMem1);
    std::memcpy(g_new.mem2.data(), g_ref.mem2.data(), kMem2);
    // BENCH_RUNNING=n: voices kept running (12); 0 times the PB walk alone.
    const char* runningEnv = std::getenv("BENCH_RUNNING");
    const uint32_t keepRunning = runningEnv ? static_cast<uint32_t>(std::atoi(runningEnv)) : 12;
    {
        const uint32_t stride = (sc.pbBytes + 31) & ~31u;
        for (uint32_t i = 0; i < sc.pbCount; ++i) W16(kPbs + i * stride + PBW(running) * 2, i < keepRunning ? 1 : 0);
    }
    const std::vector<uint8_t> start1 = g_ref.mem1;
    MusicAttenuation::g_music = MusicAttenuation::g_effects = 1.0f;
    constexpr int kFrames = 20000;
    double ms[2] = {};
    for (int rep = 0; rep < 3; ++rep) {
        for (int v = 0; v < 2; ++v) {
            Image& img = v == 0 ? g_ref : g_new;
            std::memcpy(img.mem1.data(), start1.data(), kMem1);
            img.Use();
            if (v == 0) AxDspHleRef::TestBegin(false, sc.pbLayout, 1, 0x347112bau);
            else AxDspHle::TestBegin(false, sc.pbLayout, 1, 0x347112bau);
            const auto t0 = std::chrono::steady_clock::now();
            for (int f = 0; f < kFrames; ++f) {
                // Keep about ten voices alive: restart any that stopped.
                if ((f & 63) == 0) {
                    const uint32_t stride = (sc.pbBytes + 31) & ~31u;
                    for (uint32_t i = 0; i < keepRunning; ++i) W16(kPbs + i * stride + PBW(running) * 2, 1);
                }
                bool violation = false;
                if (v == 0) AxDspHleRef::TestFrame(kCmd, words, false, &violation);
                else AxDspHle::TestFrame(kCmd, words, false, &violation);
            }
            const double t = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ms[v] = rep == 0 ? t : std::min(ms[v], t);
        }
    }
    std::printf("bench: %d frames of 96 PBs: reference %.1f us a frame, new %.1f us a frame (%.2fx)\n", kFrames,
                ms[0] * 1000.0 / kFrames, ms[1] * 1000.0 / kFrames, ms[0] / ms[1]);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "bench") {
        g_rng.seed(argc > 2 ? std::atoi(argv[2]) : 7);
        const int r = Bench();
        AxDspHleRef::TestEnd();
        AxDspHle::TestEnd();
        return r;
    }
    if (argc > 1 && std::string(argv[1]) == "savestate") {
        g_rng.seed(argc > 3 ? std::atoi(argv[3]) : 1);
        const int r = RunSaveStateTrials(argc > 2 ? std::atoi(argv[2]) : 200);
        AxDspHleRef::TestEnd();
        AxDspHle::TestEnd();
        return r ? 1 : 0;
    }
    const int trials = argc > 1 ? std::atoi(argv[1]) : 400;
    g_rng.seed(argc > 2 ? std::atoi(argv[2]) : 1);
    const int failures = RunTrials(trials);
    AxDspHleRef::TestEnd();
    AxDspHle::TestEnd();
    return failures ? 1 : 0;
}
