#pragma once

// Save states: the file format and the checks that need nothing from the running game (header-only, no
// runtime dependencies), so runtime/tests/savestate_format_tests.cpp exercises them on a PC. The engine
// that fills and applies them is savestate_core.cpp. Shared verbatim between the games of this runtime
// family (SB3Utage's hle/savestate.cpp of 2026-11-29 is where it comes from; schema 1 was that file's).
//
// A file: a 512-byte FileHeader, then one zstd frame of the payload. The payload is a list of chunks
// (fourcc, u64 size, bytes), so a reader skips what it does not know and a missing chunk is named.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace SaveStateFormat {

// 1: SB3Utage's first test build. 2: the shared core (game magic, disc and layout fingerprints, the
// disc revision, park kinds 3 and 4, r4 only where a wait's host code reads it).
constexpr uint32_t kSchema = 2;
constexpr uint32_t kBlock = 64u * 1024u;  // RAM is kept in blocks; an all-zero block is left out

constexpr uint32_t Fourcc(const char (&s)[5]) {
    return static_cast<uint32_t>(static_cast<uint8_t>(s[0])) | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[3])) << 24);
}

// ---------------------------------------------------------------------------------------------------
// Byte stream helpers (host byte order: a state is only ever read by the kind of device that wrote it,
// arm64 or x86-64, both little-endian).
struct Writer {
    std::vector<uint8_t>& out;
    void Bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        out.insert(out.end(), b, b + n);
    }
    template <typename T>
    void Pod(const T& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        Bytes(&v, sizeof(T));
    }
    void Str(const std::string& s) {
        Pod(static_cast<uint32_t>(s.size()));
        Bytes(s.data(), s.size());
    }
};

struct Reader {
    const uint8_t* p;
    size_t n;
    size_t pos = 0;
    bool ok = true;
    bool Bytes(void* dst, size_t len) {
        if (!ok || len > n - pos) return ok = false;
        std::memcpy(dst, p + pos, len);
        pos += len;
        return true;
    }
    template <typename T>
    bool Pod(T& v) {
        static_assert(std::is_trivially_copyable_v<T>);
        return Bytes(&v, sizeof(T));
    }
    bool Str(std::string& s) {
        uint32_t len = 0;
        if (!Pod(len) || len > n - pos) return ok = false;
        s.assign(reinterpret_cast<const char*>(p + pos), len);
        pos += len;
        return true;
    }
    const uint8_t* Skip(size_t len) {
        if (!ok || len > n - pos) {
            ok = false;
            return nullptr;
        }
        const uint8_t* at = p + pos;
        pos += len;
        return at;
    }
};

inline void PutChunk(std::vector<uint8_t>& out, uint32_t fourcc, const std::vector<uint8_t>& body) {
    Writer w{out};
    w.Pod(fourcc);
    w.Pod(static_cast<uint64_t>(body.size()));
    w.Bytes(body.data(), body.size());
}

// A chunk written in place (the RAM chunk goes straight into the payload, no second copy): BeginChunk
// leaves the size open, EndChunk fills it in.
inline size_t BeginChunk(std::vector<uint8_t>& out, uint32_t fourcc) {
    Writer w{out};
    w.Pod(fourcc);
    const size_t at = out.size();
    w.Pod(uint64_t{0});
    return at;
}
inline void EndChunk(std::vector<uint8_t>& out, size_t at) {
    const uint64_t bytes = out.size() - at - sizeof(uint64_t);
    std::memcpy(out.data() + at, &bytes, sizeof(bytes));
}

// Calls f(fourcc, body, size) for every chunk; false (with a reason) when the table is damaged or f
// refuses a chunk (it sets the reason then).
template <typename F>
bool ForEachChunk(const uint8_t* p, size_t n, F f, std::string& why) {
    Reader rd{p, n};
    while (rd.ok && rd.pos < rd.n) {
        uint32_t fourcc = 0;
        uint64_t size = 0;
        if (!rd.Pod(fourcc) || !rd.Pod(size) || size > rd.n - rd.pos) {
            why = "the state is damaged (chunk table)";
            return false;
        }
        const uint8_t* body = rd.Skip(static_cast<size_t>(size));
        if (!f(fourcc, body, static_cast<size_t>(size))) {
            if (why.empty()) why = "the state is damaged (chunk)";
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------
// File header: 512 bytes, then the zstd frame of the payload.
struct FileHeader {
    char magic[8];          // the game's (SaveStateGame::magic)
    uint32_t schema;        // kSchema
    uint32_t headerBytes;   // sizeof(FileHeader)
    char gameId[8];         // the disc header's game code and maker (guest 0x80000000, 6 characters)
    char buildId[48];       // the libmain that wrote it (GNU build-id, hex)
    char appVersion[32];    // the app's version name (shown, not checked)
    char patch[96];         // the translation patch in use: "<id> <version>", or "none"
    char scene[16];         // the game's label for the slot list ("battle", "menu"...)
    int64_t unixTime;
    uint64_t rawSize;       // the payload, unpacked
    uint64_t compSize;      // the zstd frame after the header
    uint64_t rawHash;       // XXH3-64 of the payload
    uint64_t discHash;      // the published disc: file table order, sizes and offsets (overlays included)
    uint64_t layoutHash;    // the engine's state layout (CpuContext, the GX blobs, word counts)
    uint32_t discRevision;  // the disc header's version byte (guest 0x80000007)
    uint32_t level;         // zstd level
    uint32_t slot;
    uint32_t flags;         // reserved, 0
    double saveMs;          // time the game thread spent on the save
    uint8_t reserved[512 - 8 - 4 - 4 - 8 - 48 - 32 - 96 - 16 - 8 - 8 * 5 - 4 * 4 - 8];
};
static_assert(sizeof(FileHeader) == 512, "the header is 512 bytes");
static_assert(std::is_trivially_copyable_v<FileHeader>, "the header is copied as bytes");

template <size_t N>
void CopyText(char (&dst)[N], const std::string& s) {
    std::memset(dst, 0, N);
    std::memcpy(dst, s.data(), std::min(N - 1, s.size()));
}
template <size_t N>
std::string Text(const char (&src)[N]) {
    size_t len = 0;
    while (len < N && src[len] != '\0') ++len;
    return std::string(src, len);
}

// What the running game expects of a state before it is unpacked.
struct Expect {
    std::string magic;
    std::string gameId;
    uint32_t discRevision = 0;
    std::string patch;
    uint64_t discHash = 0;
    uint64_t layoutHash = 0;
    std::string buildId;
    bool anyBuild = false;  // BASARA_STATE_ANY_BUILD=1: a state of another libmain build loads too
};

// Every check a header can fail, in the order a player can act on them; the reason is shown as is.
inline bool CheckHeader(const FileHeader& h, const Expect& e, std::string& why) {
    if (std::memcmp(h.magic, e.magic.data(), std::min<size_t>(8, e.magic.size())) != 0 || e.magic.size() != 8) {
        why = "not a save state of this game";
        return false;
    }
    if (h.schema != kSchema || h.headerBytes != sizeof(FileHeader)) {
        why = "state format " + std::to_string(h.schema) + " (this app reads " + std::to_string(kSchema) + ")";
        return false;
    }
    if (Text(h.gameId) != e.gameId) {
        why = "the state is from another game (" + Text(h.gameId) + ")";
        return false;
    }
    if (h.discRevision != e.discRevision) {
        why = "the state is from another version of the game (disc revision " + std::to_string(h.discRevision) +
              ", this one " + std::to_string(e.discRevision) + ")";
        return false;
    }
    if (Text(h.patch) != e.patch) {
        why = "the state belongs to patch \"" + Text(h.patch) + "\", this game runs \"" + e.patch + "\"";
        return false;
    }
    if (h.discHash != e.discHash) {
        why = "the state was made with other game files (the disc's file table differs)";
        return false;
    }
    if (h.layoutHash != e.layoutHash) {
        why = "the state is from another version of the app (state layout)";
        return false;
    }
    if (!e.anyBuild && Text(h.buildId) != e.buildId) {
        why = "the state was made by another build of the app (" + Text(h.appVersion) + ")";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Guest RAM: per region base, size, block size, block count, a bitmap of the non-zero blocks, their bytes.
struct RamRegion {
    uint32_t base;
    uint32_t size;
    uint8_t* host;  // the region's bytes in this process
};

inline bool AllZero(const uint8_t* p, size_t n) {
    size_t i = 0;
    for (; i + 64 <= n; i += 64) {
        uint64_t w[8];
        std::memcpy(w, p + i, sizeof(w));
        if ((w[0] | w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]) != 0) return false;
    }
    for (; i < n; ++i) {
        if (p[i] != 0) return false;
    }
    return true;
}

inline void CaptureRam(std::vector<uint8_t>& out, const std::vector<RamRegion>& regions, size_t& nonZeroBytes) {
    Writer w{out};
    w.Pod(static_cast<uint32_t>(regions.size()));
    nonZeroBytes = 0;
    for (const RamRegion& r : regions) {
        const uint32_t block = std::min(kBlock, r.size);
        const uint32_t count = (r.size + block - 1) / block;
        std::vector<uint8_t> bitmap((count + 7) / 8, 0);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t len = std::min(block, r.size - i * block);
            if (!AllZero(r.host + static_cast<size_t>(i) * block, len)) bitmap[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
        }
        w.Pod(r.base);
        w.Pod(r.size);
        w.Pod(block);
        w.Pod(count);
        w.Bytes(bitmap.data(), bitmap.size());
        for (uint32_t i = 0; i < count; ++i) {
            if ((bitmap[i / 8] & (1u << (i % 8))) == 0) continue;
            const uint32_t len = std::min(block, r.size - i * block);
            w.Bytes(r.host + static_cast<size_t>(i) * block, len);
            nonZeroBytes += len;
        }
    }
}

// The chunk walks to its end, and every region it names exists here with the same size.
inline bool CheckRam(const uint8_t* p, size_t n, const std::vector<RamRegion>& here, std::string& why) {
    Reader rd{p, n};
    uint32_t regions = 0;
    rd.Pod(regions);
    for (uint32_t k = 0; k < regions && rd.ok; ++k) {
        uint32_t base = 0, size = 0, block = 0, count = 0;
        rd.Pod(base);
        rd.Pod(size);
        rd.Pod(block);
        rd.Pod(count);
        if (!rd.ok || block == 0 || size == 0 || count != (size + block - 1) / block) {
            rd.ok = false;
            break;
        }
        const bool known = std::any_of(here.begin(), here.end(),
                                       [&](const RamRegion& r) { return r.base == base && r.size == size; });
        if (!known) {
            why = "the state's memory layout differs";
            return false;
        }
        const uint8_t* bitmap = rd.Skip((count + 7) / 8);
        if (bitmap == nullptr) break;
        for (uint32_t i = 0; i < count; ++i) {
            if ((bitmap[i / 8] & (1u << (i % 8))) != 0 && rd.Skip(std::min(block, size - i * block)) == nullptr) break;
        }
    }
    if (!rd.ok || rd.pos != n) {
        why = "the state's memory image is damaged";
        return false;
    }
    return true;
}

// Only after CheckRam: every region back (left-out blocks zeroed), then notify(base, size) per region,
// for the caches that key on guest writes (a memcpy bumps no write generation).
template <typename Notify>
void RestoreRam(const uint8_t* p, size_t n, const std::vector<RamRegion>& here, Notify notify) {
    Reader rd{p, n};
    uint32_t regions = 0;
    rd.Pod(regions);
    for (uint32_t k = 0; k < regions; ++k) {
        uint32_t base = 0, size = 0, block = 0, count = 0;
        rd.Pod(base);
        rd.Pod(size);
        rd.Pod(block);
        rd.Pod(count);
        uint8_t* dst = nullptr;
        for (const RamRegion& r : here) {
            if (r.base == base && r.size == size) dst = r.host;
        }
        const uint8_t* bitmap = rd.Skip((count + 7) / 8);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t len = std::min(block, size - i * block);
            uint8_t* at = dst + static_cast<size_t>(i) * block;
            if ((bitmap[i / 8] & (1u << (i % 8))) != 0) {
                std::memcpy(at, rd.Skip(len), len);
            } else {
                std::memset(at, 0, len);
            }
        }
        notify(base, size);
    }
}

// ---------------------------------------------------------------------------------------------------
// The guest stack's back chain from `sp`: every frame's back pointer and saved return address, up to 24
// frames. rd(addr) returns the big-endian word there, 0xDEADDEAD where nothing is mapped.
template <typename Rd32>
uint64_t ChainHash(uint32_t sp, Rd32 rd) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 24 && sp != 0; ++i) {
        const uint32_t back = rd(sp);
        if (back == 0xDEADDEADu || back == 0 || back <= sp || back - sp > 0x100000u) break;
        const uint32_t lr = rd(back + 4u);
        h = (h ^ back) * 1099511628211ull;
        h = (h ^ lr) * 1099511628211ull;
        sp = back;
    }
    return h;
}

// ---------------------------------------------------------------------------------------------------
// Where a guest thread parked, as a state keeps it and as a load compares it: the control-flow identity
// (thread, wait kind, return address, guest SP, the guest stack chain) and the data the wait's host code
// still holds when it wakes (the queue, r4 where it is read, the interrupt level it restores). The
// register file goes with it in the state; it is installed, never compared.
struct ParkId {
    uint32_t thread = 0;
    uint32_t kind = 0;
    uint32_t lr = 0;    // kind 4: the entry point
    uint32_t sp = 0;
    uint32_t arg = 0;   // kind 1: the queue; kind 4: the entry argument; else 0
    uint32_t r4 = 0;    // only where the wait's host code reads it (savestate_hooks.h)
    int32_t irq = 0;
    uint32_t pad = 0;
    uint64_t chain = 0;
};
static_assert(sizeof(ParkId) == 40, "kept in states as bytes");

// The same threads parked the same way, in thread order (both lists sorted by thread).
inline bool SameParks(const std::vector<ParkId>& now, const std::vector<ParkId>& saved, std::string& why) {
    char buf[200];
    if (now.size() != saved.size()) {
        std::snprintf(buf, sizeof(buf), "%zu threads parked here, the state has %zu", now.size(), saved.size());
        why = buf;
        return false;
    }
    for (size_t i = 0; i < now.size(); ++i) {
        const ParkId& a = now[i];
        const ParkId& b = saved[i];
        if (a.thread != b.thread || a.kind != b.kind || a.lr != b.lr || a.sp != b.sp || a.chain != b.chain ||
            a.arg != b.arg || a.r4 != b.r4 || a.irq != b.irq) {
            std::snprintf(buf, sizeof(buf),
                          "thread %08X waits at %08X sp %08X kind %u; the state has %08X at %08X sp %08X kind %u", a.thread,
                          a.lr, a.sp, a.kind, b.thread, b.lr, b.sp, b.kind);
            why = buf;
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------
// Park notes, by thread: an open-addressed table (512 slots, 8 probes). A thread that finds its
// neighbourhood full takes over its home slot: the lost note only refuses a save, it never misleads one,
// because a save also checks the note against the thread's live registers and OS state.
struct WaitNote {
    uint32_t thread = 0;
    uint32_t kind = 0;
    uint32_t arg = 0;
    uint32_t lr = 0;
    uint32_t sp = 0;
    uint32_t r4 = 0;
    int32_t irq = 0;
};

class WaitNotes {
public:
    static constexpr size_t kSlots = 512;

    WaitNote* Find(uint32_t thread, bool create) {
        const size_t start = static_cast<size_t>((thread >> 5) * 2654435761u) % kSlots;
        for (size_t i = 0; i < 8; ++i) {
            WaitNote& n = m_notes[(start + i) % kSlots];
            if (n.thread == thread) return &n;
            if (n.thread == 0) {
                if (!create) return nullptr;
                n.thread = thread;
                return &n;
            }
        }
        if (!create) return nullptr;
        WaitNote& n = m_notes[start];
        n = WaitNote{};
        n.thread = thread;
        return &n;
    }

private:
    WaitNote m_notes[kSlots];
};

} // namespace SaveStateFormat
