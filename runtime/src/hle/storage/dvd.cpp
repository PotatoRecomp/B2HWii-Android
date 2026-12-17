#include "hle_stubs.h"
#include "isa/big_endian.h"
#include "hle/dvd_contract.h"
#include "hle/runtime_parse_helpers.h"
#include "memory.h"

// Defined in hle/gx/gx_objects.cpp. DVD reads are DMA-class writes to guest
// RAM: the game brackets them with DCInvalidateRange (not a flush), so the GX
// layer's caches must be notified explicitly that these bytes changed.
extern "C" void GxNotifyGuestRamDmaWrite(uint32_t addr, uint32_t size);
#include "hle/storage/riivolution.h"
#include "../../../disc/disc_extract.h"
#include "ppc_runtime.h"
#include "recomp_mod_loader.h"
#include "runtime_config.h"
#include "runtime_log.h"
#include "runtime_product.h"
#include "hle/savestate/savestate_hooks.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__ANDROID__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <vector>
#include <string>
#include <map>
#include <unordered_set>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <mutex>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <unordered_map>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;

// ============================================================================
// Configuration
// ============================================================================

// The extracted ISO "DATA" folder. We map its "files" subfolder to the DVD
// root "/" and its "sys" subfolder to "/sys/". The root is user-owned input:
// it is never embedded into or copied by the public runtime.
static fs::path g_dvdRoot;
static std::once_flag g_dvdRootOnce;

// Read mode: dvd_root names the ISO or RVZ itself, and the game's files are read from it in place.
// Their host paths are then <image>/files/... and <image>/sys/..., names only (ImageHostPath), kept
// here with where each one's bytes are. Both are set once, before the game reads anything.
struct ImageFile {
    uint64_t offset = 0;
    uint64_t size = 0;
};
static std::unique_ptr<disc::GameDisc> g_discImage;
static std::unordered_map<fs::path::string_type, ImageFile> g_imageFiles;
// Why this thread's last read of the image failed (the reader's message and trace code), for FailDamagedGameFile.
static thread_local std::string tl_imageReadError;

static fs::path ImageHostPath(const fs::path& image, const std::string& discPath) {
    return image / fs::path(discPath).make_preferred();
}

static const ImageFile* FindImageFile(const fs::path& hostPath) {
    if (!g_discImage) {
        return nullptr;
    }
    const auto it = g_imageFiles.find(hostPath.native());
    return it != g_imageFiles.end() ? &it->second : nullptr;
}

static uint32_t CurrentDiscGameCode() {
    return RuntimeHle::CurrentGameCode(0x534D4E45u); // SMNE (NSMBW) fallback
}

// Pieced files: a disc file served from byte ranges of other files (ApplyPieceMaps). A mod changes a few members
// of linkData.afs or linkDt01.afs (944 MB and 1.4 GB); writing the whole archive again for every set of mods would
// cost the player that much storage and minutes per change. The app (ModLayer.java) writes only the members the
// mods make, the archive's new table and a map: the new archive as pieces of the file it goes over (the patch's
// archive or the disc's) and of those files. Bytes no piece covers (the 0x800 padding between members) are zeros.
// Set once in DVDInit, before the game reads anything; read-only afterwards.
struct FilePiece {
    uint64_t start = 0;   // in the pieced file
    uint64_t length = 0;
    bool fromBase = true;
    fs::path host;        // !fromBase: a file beside the map
    uint64_t offset = 0;  // in the base file or in `host`
};
struct PiecedFile {
    fs::path base;  // the host path the disc path resolved to before the map (itself an image file, a patch's, ...)
    uint64_t size = 0;
    std::vector<FilePiece> pieces;  // by start, not overlapping
    // Disc files that go with this layout and replace theirs only while it is used: an archive's .alg (the end of
    // its member data). {disc path, file beside the map}.
    std::vector<std::pair<std::string, fs::path>> also;
};
static std::unordered_map<fs::path::string_type, PiecedFile> g_piecedFiles;

static const PiecedFile* FindPiecedFile(const fs::path& hostPath) {
    if (g_piecedFiles.empty()) {
        return nullptr;
    }
    const auto it = g_piecedFiles.find(hostPath.native());
    return it != g_piecedFiles.end() ? &it->second : nullptr;
}

// ============================================================================
// DVD Constants & Structures
// ============================================================================

#define DVD_STATE_FATAL_ERROR  -1
#define DVD_STATE_END           0
#define DVD_STATE_BUSY          1
#define DVD_STATE_WAITING       2
#define DVD_STATE_COVER_CLOSED  3
#define DVD_STATE_NO_DISK       4
#define DVD_STATE_COVER_OPEN    5

// Offsets in DVD Command Block (OS standard)
#define DVD_CB_OFFSET_STATE       0x0C
#define DVD_CB_OFFSET_TRANSFERRED 0x20
#define DVD_FILEINFO_OFFSET_ADDR  0x30
#define DVD_FILEINFO_OFFSET_LEN   0x34

struct DVDFileEntry {
    fs::path hostPath;
    std::string dvdPath;  // Virtual Wii path (e.g., "/Race/Course.szs")
    uint32_t size;
    uint32_t discOffsetWords = 0;
    bool isDirectory = false;
};

struct FstFileEntry {
    uint32_t start;
    uint32_t end;
    uint32_t size;
    std::string dvdPath;
    fs::path hostPath;
};

// Global State
static std::vector<DVDFileEntry> g_fileEntries;

// ============================================================================
// Host read cache
// ============================================================================

// The game's reads (course and object archives, and the music it streams while playing) run on the
// one host thread every guest thread shares, so a slow read stalls the frame. Each read used to open
// the file again, which on a busy PC (antivirus and sync filters, a hard disk) took long enough to
// drop frames during play. On Windows the whole disc (about 340 MB) is read into memory once, on a
// background thread at the lowest I/O priority, and reads are then served from it. Android does the
// same on phones with 3 GB of RAM or more (the game itself takes under 1 GB): there the game files
// sit in the app's shared storage, where every open goes through FUSE, and a scene change's reads
// cost 30-110 ms of its load frame on a Pixel 3 XL. Until the cache has a file, Android reads it
// with pread on a descriptor kept open, so a file is opened once rather than on every read.
namespace {

// A cached file: heap bytes on Windows, a read-only file mapping on Android. The mapping lives in
// the page cache, so under memory pressure the kernel drops its pages (a later read faults them
// back from storage) instead of lmkd killing the game, as 0.9 GiB of heap did on a 6 GB Redmi.
struct CachedBytes {
    std::vector<uint8_t> owned;
    void* map = nullptr;
    const uint8_t* data = nullptr;
    size_t size = 0;
    CachedBytes() = default;
    CachedBytes(const CachedBytes&) = delete;
    CachedBytes& operator=(const CachedBytes&) = delete;
    ~CachedBytes() {
#if defined(__ANDROID__)
        if (map != nullptr) ::munmap(map, size);
#endif
    }
};
using FileBytes = std::shared_ptr<const CachedBytes>;
std::mutex g_readCacheMutex;
std::unordered_map<fs::path::string_type, FileBytes> g_readCache;
std::atomic<uint64_t> g_dvdReadNanos{0};
std::atomic<uint32_t> g_dvdReads{0};

FileBytes CachedFile(const fs::path& path) {
    std::lock_guard lock(g_readCacheMutex);
    const auto it = g_readCache.find(path.native());
    return it != g_readCache.end() ? it->second : nullptr;
}

#if defined(__ANDROID__)
// Files the game has read, kept open (with their sizes), so the next read of one skips the open.
struct OpenFile {
    int fd = -1;
    uint64_t size = 0;
    uint64_t lastUse = 0;
};
std::mutex g_openFilesMutex;
std::unordered_map<fs::path::string_type, OpenFile> g_openFiles;
uint64_t g_openFilesClock = 0;
constexpr size_t kMaxOpenFiles = 96;

// ReadExact's contract (whole range or a failure saying why) with pread on a kept descriptor.
bool ReadWithOpenFile(const fs::path& path, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                      DvdReadContract::HostReadFailure& failure) {
    failure = DvdReadContract::HostReadFailure::None;
    OpenFile file;
    {
        std::lock_guard lock(g_openFilesMutex);
        if (auto it = g_openFiles.find(path.native()); it != g_openFiles.end()) {
            it->second.lastUse = ++g_openFilesClock;
            file = it->second;
        } else {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            struct stat st {};
            if (fd < 0 || ::fstat(fd, &st) != 0) {
                if (fd >= 0) ::close(fd);
                failure = DvdReadContract::HostReadFailure::MissingFile;
                return false;
            }
            if (g_openFiles.size() >= kMaxOpenFiles) {
                auto oldest = g_openFiles.begin();
                for (auto i = g_openFiles.begin(); i != g_openFiles.end(); ++i) {
                    if (i->second.lastUse < oldest->second.lastUse) oldest = i;
                }
                ::close(oldest->second.fd);
                g_openFiles.erase(oldest);
            }
            file = {fd, static_cast<uint64_t>(st.st_size), ++g_openFilesClock};
            g_openFiles.emplace(path.native(), file);
        }
        // The read stays under the lock: the preload thread never closes descriptors, but a later
        // read evicting this one could.
        if (offset >= file.size) {
            failure = DvdReadContract::HostReadFailure::BadOffset;
            return false;
        }
        if (length > file.size - offset) {
            failure = DvdReadContract::HostReadFailure::ShortRead;
            return false;
        }
        destination.resize(length);
        uint64_t done = 0;
        while (done < length) {
            const ssize_t got = ::pread(file.fd, destination.data() + done, length - done,
                                        static_cast<off_t>(offset + done));
            if (got <= 0) {
                failure = DvdReadContract::HostReadFailure::ShortRead;
                return false;
            }
            done += static_cast<uint64_t>(got);
        }
    }
    return true;
}
#endif

// Read mode: what the image's reads cost since the last line, every 30 s at most while the game reads (4 MiB
// or more since): the numbers to look at when loading from an ISO or RVZ feels slow on a phone.
void LogImageReads() {
    static std::atomic<int64_t> s_next{0};
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    if (now < s_next.load(std::memory_order_relaxed)) return;
    static std::mutex s_mutex;
    std::unique_lock lock(s_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return;
    static disc::ReadStats s_last;
    const disc::ReadStats s = g_discImage->Stats();
    if (s.bytes - s_last.bytes < (4u << 20)) return;
    s_next.store(now + 30000, std::memory_order_relaxed);
    const auto ms = [](uint64_t ns) { return static_cast<double>(ns) / 1e6; };
    const auto mib = [](uint64_t bytes) { return static_cast<double>(bytes) / (1 << 20); };
    const uint64_t decoded = s.decoded - s_last.decoded, hits = s.hits - s_last.hits;
    RT_LOGF(RT_TAG_DVD,
            "image reads: %llu reads %.1f MiB in %.0f ms (%.0f ms waiting); file %llu reads %.1f MiB in %.0f ms, "
            "decode %.0f ms; pieces %llu decoded, %llu found (%.0f%%), %llu read ahead (%llu used)\n",
            static_cast<unsigned long long>(s.reads - s_last.reads), mib(s.bytes - s_last.bytes),
            ms(s.readNanos - s_last.readNanos), ms(s.waitNanos - s_last.waitNanos),
            static_cast<unsigned long long>(s.ioCalls - s_last.ioCalls), mib(s.ioBytes - s_last.ioBytes),
            ms(s.ioNanos - s_last.ioNanos), ms(s.decodeNanos - s_last.decodeNanos),
            static_cast<unsigned long long>(decoded), static_cast<unsigned long long>(hits),
            decoded + hits != 0 ? 100.0 * static_cast<double>(hits) / static_cast<double>(decoded + hits) : 0.0,
            static_cast<unsigned long long>(s.ahead - s_last.ahead),
            static_cast<unsigned long long>(s.aheadUsed - s_last.aheadUsed));
    s_last = s;
}

// ReadExact's contract for a file of the disc image (Read mode).
bool ReadImageFile(const ImageFile& file, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                   DvdReadContract::HostReadFailure& failure) {
    failure = DvdReadContract::HostReadFailure::None;
    if (offset >= file.size) {
        failure = DvdReadContract::HostReadFailure::BadOffset;
        return false;
    }
    if (length > file.size - offset) {
        failure = DvdReadContract::HostReadFailure::ShortRead;
        return false;
    }
    destination.resize(length);
    std::string error;
    if (!g_discImage->Read(file.offset + offset, destination.data(), length, &error)) {
        RT_LOGF(RT_TAG_DVD, "ERROR: reading the game file: %s\n", error.c_str());
        tl_imageReadError = error;
        failure = DvdReadContract::HostReadFailure::ShortRead;
        return false;
    }
    LogImageReads();
    return true;
}

bool ReadHostBytes(const fs::path& path, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                   DvdReadContract::HostReadFailure& failure);

// ReadExact's contract for a pieced file: each piece from its file, the gaps as zeros.
bool ReadPiecedFile(const PiecedFile& file, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                    DvdReadContract::HostReadFailure& failure) {
    failure = DvdReadContract::HostReadFailure::None;
    if (offset >= file.size) {
        failure = DvdReadContract::HostReadFailure::BadOffset;
        return false;
    }
    if (length > file.size - offset) {
        failure = DvdReadContract::HostReadFailure::ShortRead;
        return false;
    }
    destination.assign(length, 0);
    const uint64_t end = offset + length;
    auto it = std::upper_bound(file.pieces.begin(), file.pieces.end(), offset,
                               [](uint64_t value, const FilePiece& piece) { return value < piece.start; });
    if (it != file.pieces.begin()) {
        --it;
    }
    std::vector<uint8_t> part;
    for (; it != file.pieces.end() && it->start < end; ++it) {
        const uint64_t from = std::max(offset, it->start);
        const uint64_t to = std::min(end, it->start + it->length);
        if (from >= to) {
            continue;
        }
        if (!ReadHostBytes(it->fromBase ? file.base : it->host, it->offset + (from - it->start),
                           static_cast<uint32_t>(to - from), part, failure)) {
            return false;
        }
        std::memcpy(destination.data() + (from - offset), part.data(), static_cast<size_t>(to - from));
    }
    return true;
}

bool ReadHostBytes(const fs::path& path, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                   DvdReadContract::HostReadFailure& failure) {
    bool ok = false;
    if (const PiecedFile* pieced = FindPiecedFile(path)) {
        ok = ReadPiecedFile(*pieced, offset, length, destination, failure);
    } else if (const ImageFile* image = FindImageFile(path)) {
        ok = ReadImageFile(*image, offset, length, destination, failure);
    } else if (const FileBytes bytes = CachedFile(path)) {
        failure = DvdReadContract::HostReadFailure::None;
        if (offset >= bytes->size) {
            failure = DvdReadContract::HostReadFailure::BadOffset;
        } else if (length > bytes->size - offset) {
            failure = DvdReadContract::HostReadFailure::ShortRead;
        } else {
            destination.assign(bytes->data + offset, bytes->data + offset + length);
            ok = true;
        }
    } else {
#if defined(__ANDROID__)
        ok = ReadWithOpenFile(path, offset, length, destination, failure);
#else
        ok = DvdReadContract::ReadExact(path, offset, length, destination, failure);
#endif
    }
    return ok;
}

bool ReadHostFile(const fs::path& path, uint64_t offset, uint32_t length, std::vector<uint8_t>& destination,
                  DvdReadContract::HostReadFailure& failure) {
    const auto start = std::chrono::steady_clock::now();
    const bool ok = ReadHostBytes(path, offset, length, destination, failure);
    g_dvdReadNanos.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                       std::chrono::steady_clock::now() - start)
                                                       .count()),
                             std::memory_order_relaxed);
    g_dvdReads.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

// Bytes the preload has read so far, and -1 once it is off; the stall watchdog prints them.
std::atomic<int64_t> g_preloadBytes{0};

void StartReadCachePreload() {
    if (g_discImage) {
        // Nothing to map: the image is compressed or encrypted. Its decoded pieces are cached instead.
        RT_LOGF(RT_TAG_DVD, "read cache: off (reading the game file in place)\n");
        g_preloadBytes.store(-1, std::memory_order_relaxed);
        return;
    }
#if defined(__ANDROID__)
    const uint64_t ram = static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * static_cast<uint64_t>(sysconf(_SC_PAGE_SIZE));
    // On the heap the preload held ~0.9 GiB for the whole session: on a 4 GB phone (3.8 GiB
    // reported) that left under 0.1 GiB free in battle and lmkd killed the game. Mapped files are
    // page cache the kernel can take back, so 3 GB phones and up keep it now.
    if (ram < (3ull << 30) || std::getenv("BASARA_NO_DVD_PRELOAD") != nullptr) {
        RT_LOGF(RT_TAG_DVD, "read cache: off (%llu MiB of RAM)\n", static_cast<unsigned long long>(ram >> 20));
        g_preloadBytes.store(-1, std::memory_order_relaxed);
        return;
    }
#endif
#if defined(_WIN32) || defined(__ANDROID__)
    constexpr uint64_t kCacheLimitBytes = 1ull << 30;  // mods can be larger than the disc; stop at 1 GiB
    // Only the file each disc path reads now: an overlay registers its files after the disc's, so the
    // disc's linkData.afs (944 MB) that a translation patch replaces could fill the 1 GiB and leave the
    // patch's own archive, the one the game reads, uncached.
    std::map<std::string, size_t> current;
    for (size_t i = 0; i < g_fileEntries.size(); ++i) {
        current[DvdFstContract::NormalizeLookupPath(g_fileEntries[i].dvdPath)] = i;
    }
    std::vector<fs::path> paths;
    for (size_t i = 0; i < g_fileEntries.size(); ++i) {
        const DVDFileEntry& entry = g_fileEntries[i];
        if (!entry.isDirectory && entry.size > 0 &&
            current[DvdFstContract::NormalizeLookupPath(entry.dvdPath)] == i) {
            // A pieced archive (mods' members) reads most of its bytes from the file it goes over.
            const PiecedFile* pieced = FindPiecedFile(entry.hostPath);
            while (pieced != nullptr && FindPiecedFile(pieced->base) != nullptr) {
                pieced = FindPiecedFile(pieced->base);
            }
            paths.push_back(pieced != nullptr ? pieced->base : entry.hostPath);
        }
    }
    std::thread([paths = std::move(paths)] {
#if defined(_WIN32)
        ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#else
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 19);  // the lowest: never ahead of the game
#endif
        const auto start = std::chrono::steady_clock::now();
        uint64_t total = 0;
        size_t files = 0;
        for (const fs::path& path : paths) {
            std::error_code ec;
            const uint64_t size = fs::file_size(path, ec);
            if (ec || size == 0 || total + size > kCacheLimitBytes || CachedFile(path)) {
                continue;
            }
            auto bytes = std::make_shared<CachedBytes>();
            bytes->size = static_cast<size_t>(size);
#if defined(__ANDROID__)
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                continue;
            }
            void* map = ::mmap(nullptr, bytes->size, PROT_READ, MAP_SHARED, fd, 0);
            ::close(fd);
            if (map == MAP_FAILED) {
                continue;
            }
            ::madvise(map, bytes->size, MADV_WILLNEED);
            // Touch every page here, at the lowest priority, so the game's reads find them resident.
            const long page = sysconf(_SC_PAGE_SIZE) > 0 ? sysconf(_SC_PAGE_SIZE) : 4096;
            volatile uint8_t sink = 0;
            for (size_t at = 0; at < bytes->size; at += static_cast<size_t>(page)) {
                sink = sink + static_cast<const volatile uint8_t*>(map)[at];
            }
            (void)sink;
            bytes->map = map;
            bytes->data = static_cast<const uint8_t*>(map);
#else
            std::ifstream file(path, std::ios::binary);
            bytes->owned.resize(bytes->size);
            if (!file.read(reinterpret_cast<char*>(bytes->owned.data()), static_cast<std::streamsize>(size))) {
                continue;
            }
            bytes->data = bytes->owned.data();
#endif
            {
                std::lock_guard lock(g_readCacheMutex);
                g_readCache.emplace(path.native(), FileBytes(std::move(bytes)));
            }
            total += size;
            ++files;
            g_preloadBytes.store(static_cast<int64_t>(total), std::memory_order_relaxed);
        }
#if defined(_WIN32)
        ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
#endif
        RT_LOG(RT_TAG_DVD) << "read cache: " << files << " file(s), " << (total >> 20) << " MiB in "
                           << std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - start)
                                  .count()
                           << " ms" << std::endl;
    }).detach();
#endif
}

}  // namespace

// Time spent in the game's disc reads since start, and how many (slow-frame breakdowns take deltas).
uint64_t DvdReadNanosTotal() { return g_dvdReadNanos.load(std::memory_order_relaxed); }
uint32_t DvdReadCount() { return g_dvdReads.load(std::memory_order_relaxed); }
int64_t DvdPreloadBytes() { return g_preloadBytes.load(std::memory_order_relaxed); }

// Basara: the three archives' sizes on the original RBSJ08 disc. Images that differ (patched, or
// converted badly) stall after the first frame or crash later, so the log says so at boot and in
// every watchdog line; the launcher warns the player but still lets them play.
namespace {
std::atomic<bool> g_discChanged{false};

void CheckDiscArchives() {
    static constexpr struct { const char* path; uint64_t size; } kArchives[] = {
        {"/linkData.afs", 944601088ull}, {"/linkDt01.afs", 1454065664ull}, {"/linkDt02.afs", 1879459840ull}};
    std::ostringstream diff;
    for (const auto& archive : kArchives) {
        int64_t size = -1;
        for (const DVDFileEntry& entry : g_fileEntries) {
            if (!entry.isDirectory && entry.dvdPath == archive.path) {
                if (const ImageFile* image = FindImageFile(entry.hostPath)) {
                    size = static_cast<int64_t>(image->size);
                    break;
                }
                std::error_code ec;
                const uint64_t bytes = fs::file_size(entry.hostPath, ec);
                size = ec ? -1 : static_cast<int64_t>(bytes);
                break;
            }
        }
        if (size != static_cast<int64_t>(archive.size)) {
            diff << " " << (archive.path + 1) << "=" << size << " (original " << archive.size << ")";
        }
    }
    const std::string text = diff.str();
    g_discChanged.store(!text.empty(), std::memory_order_relaxed);
    if (text.empty()) {
        RT_LOG(RT_TAG_DVD) << "disc check: original RBSJ08 archives" << std::endl;
    } else {
        RT_LOG(RT_TAG_DVD) << "disc check: NOT THE ORIGINAL DISC, archives differ:" << text << std::endl;
    }
}
}  // namespace

bool DvdDiscChanged() { return g_discChanged.load(std::memory_order_relaxed); }
static std::map<std::string, int32_t> g_pathToEntry;
// Maps each published file's disc range back to its runtime entry.
struct PublishedExtent {
    uint64_t startBytes = 0;
    uint64_t endBytes = 0;
    int32_t entryIndex = -1;
};
static std::vector<PublishedExtent> g_publishedExtents;
static bool g_dvdInitialized = false;
static std::vector<FstFileEntry> g_fstFiles;
static bool g_fstLoaded = false;
static std::unordered_set<std::string> g_loggedReadErrors;
static constexpr int32_t kDvdFatalError = -3;

extern "C" void DVDInit_8015EA1C();

// This MEM2 region is reserved at startup for the published FST.
extern "C" uint32_t g_dvdFstReservedBase;
extern "C" uint32_t g_dvdFstReservedSize;

// Byte-wise copy into guest RAM plus the DMA notification the GX caches need.
// A fully writable 1 MiB page takes the bytes in one copy: Write8's fast path there is a plain
// store with nothing tracked, and a scene's archives (hundreds of KB each) were a quarter of a
// level's load frame on a Galaxy S26 Ultra byte by byte. Any other page (code, guarded sub-pages)
// keeps Write8 for each byte.
static void CopyToGuestAsDma(uint32_t dest, const uint8_t* data, size_t size) {
    size_t done = 0;
    while (done < size) {
        const uint32_t address = dest + static_cast<uint32_t>(done);
        const uint32_t page = address >> MemoryInline::kPageShift;
        const size_t pageLeft = (size_t{1} << MemoryInline::kPageShift) - (address & MemoryInline::kPageMask);
        const size_t chunk = std::min(size - done, pageLeft);
        if (const uintptr_t bias = MemoryInline::g_fullWritablePageBias[page]; bias != 0) {
            std::memcpy(reinterpret_cast<uint8_t*>((bias - 1u) + address), data + done, chunk);
        } else {
            for (size_t i = 0; i < chunk; ++i) {
                Memory::Write8(address + static_cast<uint32_t>(i), data[done + i]);
            }
        }
        done += chunk;
    }
    GxNotifyGuestRamDmaWrite(dest, static_cast<uint32_t>(size));
}

// Host path strings only ever leave this module as UTF-8 display text.
static std::string HostPathText(const fs::path& path) {
    return RuntimeConfigFile::PathToUtf8(path);
}

static bool IsDvdDataRoot(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(path, ec) && !ec &&
           fs::is_directory(path / "files", ec) && !ec &&
           fs::is_regular_file(path / "sys" / "fst.bin", ec) && !ec;
}

// Single fatal idiom for this module: crash artifacts under `reason`, the same
// text in the popup, a non-zero exit code, and no second generic report from
// the atexit handler.
[[noreturn]] static void FailDvd(const char* reason, const char* category,
                                 const std::string& details) {
    RuntimeCrash::WriteCrashArtifacts(reason, details);
    SetRuntimeExitCode(EXIT_FAILURE);
    ShowRuntimeFatalPopup(category, details);
    MarkFatalErrorReported();
    std::exit(EXIT_FAILURE);
}

[[noreturn]] static void FailDvdRoot(const char* source, const fs::path& path = {}) {
    RT_LOGF(RT_TAG_DVD, "ERROR: %s", source);
    if (!path.empty()) {
        std::fprintf(stderr, ": %s", HostPathText(path).c_str());
    }
    std::fprintf(stderr,
                 "\n[dvd] Set [paths] dvd_root in Config.toml to your Sengoku Basara 2 Heroes, "
                 "extracted with Dolphin's Extract Entire Disc.\n");
    std::string details = source ? source : "The configured DVD root could not be opened.";
    if (!path.empty()) {
        details += "\n\nPath: ";
        details += HostPathText(path);
    }
    details += "\n\nSet [paths] dvd_root in Config.toml to your Sengoku Basara 2 Heroes "
               "(RBSJ08), extracted with Dolphin's Extract Entire Disc.";
    FailDvd("dvd_root", "DVD data is unavailable", details);
}

// Read mode's failures: about the player's ISO or RVZ, not a folder to configure.
[[noreturn]] static void FailGameFile(const std::string& reason, const fs::path& path) {
    RT_LOGF(RT_TAG_DVD, "ERROR: %s: %s\n", reason.c_str(), HostPathText(path).c_str());
    FailDvd("dvd_root", "The game file can't be read", reason + "\n\nChoose the game file again in the app.");
}

// Read mode: opens the image at `path` and lists its files.
static void OpenDiscImage(const fs::path& path) {
    disc::ReadAt read = disc::OpenFile(path);
    if (!read) {
        FailGameFile("Couldn't open the game file. It may have been moved, renamed or deleted.", path);
    }
    std::string message;
    g_discImage = disc::GameDisc::Open(std::move(read), message);
    if (!g_discImage) {
        FailGameFile("Couldn't read the game file: " + message, path);
    }
    for (const disc::DiscFile& file : g_discImage->Files()) {
        g_imageFiles[ImageHostPath(path, file.path).native()] = {file.offset, file.size};
    }
    RT_LOGF(RT_TAG_DVD, "reading the game in place from %s (%zu files)\n", HostPathText(path).c_str(),
            g_discImage->Files().size());
    RT_LOGF(RT_TAG_DVD, "image: %s\n", g_discImage->Settings().c_str());
}

static const fs::path& GetDvdRoot() {
    std::call_once(g_dvdRootOnce, []() {
        fs::path path = RuntimeConfigFile::ResolvedDvdRoot();
        if (path.empty()) {
            // Config.toml without [paths] (the app could not write it this start): the app's own
            // unpacked game sits in "game" beside it.
            const fs::path beside = RuntimeConfigFile::ResolveConfigPath().parent_path() / "game";
            if (IsDvdDataRoot(beside)) {
                RT_LOGF(RT_TAG_DVD, "no dvd_root configured; using %s\n", HostPathText(beside).c_str());
                path = beside;
            }
        }
        if (path.empty()) {
            FailDvdRoot("No DVD root is configured");
        }
        std::error_code ec;
        if (disc::IsOpenedFile(path) || fs::is_regular_file(path, ec)) {
            OpenDiscImage(path);
            g_dvdRoot = path;
            return;
        }
        if (!IsDvdDataRoot(path)) {
            FailDvdRoot("Configured DVD root is not an extracted DATA directory", path);
        }
        g_dvdRoot = path;
    });

    return g_dvdRoot;
}

// The game's bytes could not be read: the ISO, RVZ or WBFS read in place is damaged or cut short there, or a file
// of the unpacked game, of the translation patch or of a mod is missing or shorter than listed. The game only got
// an error back and could retry for ever, a frozen screen (SB3 Utage's Infinix X6728 read a damaged RVZ 44,042
// times). A note for the launcher, which names the file and offers Verify Game File (BASARA_DAMAGED_FILE_NOTE,
// DamagedFile.java), then the game ends. As SB3 Utage ef5e0ce.
[[noreturn]] static void FailDamagedGameFile(const DVDFileEntry& entry, DvdReadContract::HostReadFailure failure) {
    const bool pieced = FindPiecedFile(entry.hostPath) != nullptr;
    const bool image = !tl_imageReadError.empty() || (!pieced && FindImageFile(entry.hostPath) != nullptr);
    const std::string error = !tl_imageReadError.empty() ? tl_imageReadError : std::string(DvdReadContract::Describe(failure));
    const std::string host = HostPathText(entry.hostPath);
    RT_LOGF(RT_TAG_DVD, "ERROR: damaged game file %s (%s): %s\n", entry.dvdPath.c_str(), host.c_str(), error.c_str());
    if (const char* note = std::getenv("BASARA_DAMAGED_FILE_NOTE"); note != nullptr && note[0] != '\0') {
        if (std::FILE* out = std::fopen(note, "w")) {
            std::fprintf(out, "file: %s\nhost: %s\nsource: %s\nerror: %s\n", entry.dvdPath.c_str(), host.c_str(),
                         image ? "image" : pieced ? "mod" : "folder", error.c_str());
            std::error_code ec;
            const uintmax_t size = image && g_discImage ? fs::file_size(GetDvdRoot(), ec) : 0;
            if (image && g_discImage && !ec) {
                std::fprintf(out, "image size: %llu\n", static_cast<unsigned long long>(size));
            }
            std::fclose(out);
        }
    }
    FailDvd("damaged_game_file", "A game file is damaged", entry.dvdPath + ": " + error);
}

static std::string NormalizePath(const std::string& path);
static fs::path ResolveDvdMappedHostPath(const std::string& dvdPath, const fs::path& fallbackHostPath);

static void InvokeDvdCallback(uint32_t callbackPtr, int32_t result, uint32_t fileInfoPtr) {
    if (callbackPtr == 0) {
        return;
    }
    if (!TranslatedFunctionRegistry::FindByAddressPtr(callbackPtr)) {
        return;
    }
    auto& cpu = GetPersistentCpuContext();
    cpu.gpr[3] = static_cast<uint32_t>(result);
    cpu.gpr[4] = fileInfoPtr;
    InvokeIndirectCpu(callbackPtr, &cpu);
}

// Same shape as InvokeDvdCallback minus the command block: the DVDLow callbacks
// take only a result, so r4 is deliberately left untouched here.
static void InvokeDvdLowCallback(uint32_t callbackPtr, int32_t result) {
    if (callbackPtr == 0) {
        return;
    }
    if (!TranslatedFunctionRegistry::FindByAddressPtr(callbackPtr)) {
        return;
    }
    auto& cpu = GetPersistentCpuContext();
    cpu.gpr[3] = static_cast<uint32_t>(result);
    InvokeIndirectCpu(callbackPtr, &cpu);
}

static void ReportDvdReadError(const std::string& hostPath,
                               int64_t offset,
                               uint32_t length,
                               const char* reason) {
    const std::string key = hostPath + "\n" + std::to_string(offset);
    if (!g_loggedReadErrors.insert(key).second) {
        return;
    }

    RT_LOGF(RT_TAG_DVD,
                 "ERROR: DVD read failed: host=\"%s\" offset=%lld (0x%llx) "
                 "length=%u: %s\n",
                 hostPath.c_str(),
                 static_cast<long long>(offset),
                 static_cast<unsigned long long>(offset),
                 length,
                 reason ? reason : "unknown read error");
}

static int32_t DvdReadFatal(uint32_t fileInfoPtr,
                            const std::string& hostPath,
                            int64_t offset,
                            uint32_t length,
                            const char* reason) {
    ReportDvdReadError(hostPath, offset, length, reason);
    try {
        Memory::Write32(fileInfoPtr + DVD_CB_OFFSET_STATE,
                        static_cast<uint32_t>(DVD_STATE_FATAL_ERROR));
        Memory::Write32(fileInfoPtr + DVD_CB_OFFSET_TRANSFERRED, 0);
    } catch (const Memory::AccessViolation&) {
    }
    return kDvdFatalError;
}

static void LoadFstIndex() {
    if (g_fstLoaded) {
        return;
    }
    g_fstLoaded = true;

    std::vector<uint8_t> data;
    if (const ImageFile* image = FindImageFile(ImageHostPath(GetDvdRoot(), "sys/fst.bin"))) {
        data.resize(static_cast<size_t>(image->size));
        if (data.size() < 12 || !g_discImage->Read(image->offset, data.data(), data.size())) {
            return;
        }
    } else {
        const fs::path fstPath = GetDvdRoot() / "sys" / "fst.bin";
        std::ifstream fstFile(fstPath, std::ios::binary);
        if (!fstFile.is_open()) {
            return;
        }

        fstFile.seekg(0, std::ios::end);
        const std::streamsize size = fstFile.tellg();
        fstFile.seekg(0, std::ios::beg);
        if (size < 12) {
            return;
        }

        data.resize(static_cast<size_t>(size));
        fstFile.read(reinterpret_cast<char*>(data.data()), size);
        if (!fstFile) {
            return;
        }
    }

    const uint32_t entryCount = BigEndian::Read32(&data[8]);
    if (entryCount == 0 || entryCount > 0x10000) {
        return;
    }

    const size_t entriesSize = static_cast<size_t>(entryCount) * 12;
    if (entriesSize >= data.size()) {
        return;
    }

    const size_t stringBase = entriesSize;

    struct DirFrame {
        uint32_t endIndex;
        std::string path;
    };

    std::vector<DirFrame> stack;
    stack.push_back({entryCount, std::string()});

    g_fstFiles.clear();
    g_fstFiles.reserve(entryCount / 2);

    for (uint32_t i = 1; i < entryCount; ++i) {
        while (!stack.empty() && i >= stack.back().endIndex) {
            stack.pop_back();
        }
        if (stack.empty()) {
            break;
        }

        const size_t entryOff = static_cast<size_t>(i) * 12;
        const uint32_t nameWord = BigEndian::Read32(&data[entryOff]);
        const uint8_t type = static_cast<uint8_t>(nameWord >> 24);
        const uint32_t nameOffset = nameWord & 0x00FFFFFFu;
        if (stringBase + nameOffset >= data.size()) {
            break;
        }

        const char* namePtr = reinterpret_cast<const char*>(&data[stringBase + nameOffset]);
        std::string name(namePtr);

        if (type != 0) {
            const uint32_t nextIndex = BigEndian::Read32(&data[entryOff + 8]);
            std::string dirPath = stack.back().path;
            if (!dirPath.empty()) {
                dirPath += "/";
            }
            dirPath += name;
            stack.push_back({nextIndex, dirPath});
            continue;
        }

        const uint32_t fileOffset = BigEndian::Read32(&data[entryOff + 4]);
        const uint32_t fileSize = BigEndian::Read32(&data[entryOff + 8]);

        std::string relPath = stack.back().path;
        if (!relPath.empty()) {
            relPath += "/";
        }
        relPath += name;

        const uint64_t startBytes64 = static_cast<uint64_t>(fileOffset) * 4ull;
        if (startBytes64 > 0xFFFFFFFFu) {
            continue;
        }
        const uint32_t startBytes = static_cast<uint32_t>(startBytes64);
        const uint32_t endBytes = startBytes + fileSize;

        FstFileEntry entry;
        entry.start = startBytes;
        entry.end = endBytes;
        entry.size = fileSize;
        entry.dvdPath = "/" + relPath;
        const fs::path baseHostPath = GetDvdRoot() / "files" / fs::path(relPath);
        entry.hostPath = ResolveDvdMappedHostPath(entry.dvdPath, baseHostPath);
        g_fstFiles.push_back(std::move(entry));
    }

    std::sort(g_fstFiles.begin(), g_fstFiles.end(),
              [](const FstFileEntry& a, const FstFileEntry& b) { return a.start < b.start; });

}

static const PublishedExtent* FindPublishedExtentForByteOffset(uint64_t offset) {
    if (g_publishedExtents.empty()) {
        return nullptr;
    }

    auto it = std::upper_bound(
        g_publishedExtents.begin(), g_publishedExtents.end(), offset,
        [](uint64_t value, const PublishedExtent& extent) { return value < extent.startBytes; });
    if (it == g_publishedExtents.begin()) {
        return nullptr;
    }
    --it;
    if (offset >= it->startBytes && offset < it->endBytes) {
        return &(*it);
    }
    return nullptr;
}

struct AbsReadResult {
    const DVDFileEntry* entry = nullptr;
    uint32_t fileOffset = 0;
    uint32_t readLength = 0;
};

static bool ResolveAbsRead(uint32_t offset, uint32_t length, AbsReadResult& out) {
    // The extent table is available after DVDInit publishes the FST.
    DVDInit_8015EA1C();
    const PublishedExtent* extent = FindPublishedExtentForByteOffset(offset);
    uint64_t effectiveOffset = offset;

    if (!extent) {
        // Accept both byte offsets and the FST's four-byte word offsets.
        const uint64_t scaledOffset = static_cast<uint64_t>(offset) * 4ull;
        extent = FindPublishedExtentForByteOffset(scaledOffset);
        if (extent) {
            effectiveOffset = scaledOffset;
        }
    }

    if (!extent) {
        return false;
    }

    const DVDFileEntry& entry = g_fileEntries[extent->entryIndex];
    const uint32_t fileOffset = static_cast<uint32_t>(effectiveOffset - extent->startBytes);
    uint32_t readLength = length;
    if (readLength == 0 || fileOffset + readLength > entry.size) {
        readLength = entry.size - fileOffset;
    }

    out.entry = &entry;
    out.fileOffset = fileOffset;
    out.readLength = readLength;
    return true;
}

// Helper: Normalize paths (Windows backslash -> forward slash, lowercase for lookup)
static std::string NormalizePath(const std::string& path) {
    return DvdFstContract::NormalizeLookupPath(path);
}

static void RegisterFileEntry(std::string dvdPath, const fs::path& hostPath, uint32_t size) {
    dvdPath = DvdFstContract::CanonicalizePath(dvdPath);

    DVDFileEntry fileEntry;
    fileEntry.hostPath = hostPath;
    fileEntry.dvdPath = dvdPath;
    fileEntry.size = size;

    const int32_t entryNum = static_cast<int32_t>(g_fileEntries.size());
    g_fileEntries.push_back(std::move(fileEntry));
    g_pathToEntry[NormalizePath(dvdPath)] = entryNum;
}

// True when a disc path already has an entry (vanilla disc or an earlier
// overlay registration). Uses the same canonicalization as RegisterFileEntry.
static bool DvdEntryExists(const std::string& dvdPath) {
    return g_pathToEntry.find(NormalizePath(DvdFstContract::CanonicalizePath(dvdPath))) !=
           g_pathToEntry.end();
}

// Walk `root` and hand every entry to `visit`. Uses the error_code iterator forms so an
// unreadable entry doesn't abort the rest of the overlay. `announceErrors` keeps the
// disc-index scan noisy and the by-name mapping quiet, matching each caller's old behavior.
template <typename Visit>
static void WalkDirectory(const fs::path& root, bool recursive, bool announceErrors, Visit&& visit) {
    std::error_code ec;

    if (!recursive) {
        for (const auto& entry : fs::directory_iterator(
                 root, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) {
                break;
            }
            visit(entry);
        }
        return;
    }

    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        if (announceErrors) {
            RT_LOG(RT_TAG_DVD) << "WARNING: cannot enumerate " << HostPathText(root) << ": "
                      << ec.message() << std::endl;
        }
        return;
    }

    const fs::recursive_directory_iterator end;
    while (it != end) {
        const fs::directory_entry entry = *it;

        it.increment(ec);
        if (ec) {
            if (announceErrors) {
                RT_LOG(RT_TAG_DVD) << "WARNING: stopped enumerating " << HostPathText(root) << ": "
                          << ec.message() << std::endl;
                return;
            }
            visit(entry);
            return;
        }

        visit(entry);
    }
}

// Helper: Scan directory and build file index.
// addNewFiles=false is Riivolution's create="false": only files already on
// the disc may be replaced, nothing new is added.
static void ScanDirectory(const fs::path& root, const std::string& virtualPrefix,
                          bool recursive = true, bool addNewFiles = true, bool skipPieceMaps = false) {
    std::error_code ec;
    if (!fs::exists(root, ec)) {
        return;
    }

    const auto registerEntry = [&](const fs::directory_entry& entry) {
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc) || entryEc) {
            return;
        }

        const std::uintmax_t size = fs::file_size(entry.path(), entryEc);
        if (entryEc) {
            RT_LOG(RT_TAG_DVD) << "WARNING: skipping " << HostPathText(entry.path()) << ": "
                      << entryEc.message() << std::endl;
            return;
        }

        const fs::path relative = fs::relative(entry.path(), root, entryEc);
        if (entryEc) {
            return;
        }
        if (skipPieceMaps && !relative.empty() && *relative.begin() == fs::path(".afs")) {
            return;  // ApplyPieceMaps reads them
        }

        std::string prefix = virtualPrefix.empty() ? "/" : virtualPrefix;
        if (prefix.back() != '/' && prefix.back() != '\\') {
            prefix += "/";
        }
        std::string dvdPath = prefix + HostPathText(relative);
        if (!addNewFiles && !DvdEntryExists(dvdPath)) {
            return;
        }
        RegisterFileEntry(std::move(dvdPath), entry.path(), static_cast<uint32_t>(size));
    };

    WalkDirectory(root, recursive, /*announceErrors=*/true, registerEntry);
}

// Riivolution <folder> without a disc path: replace disc files that share a
// filename with a file in the external folder (Dolphin's
// FindFilenameNodeInFST behavior, applied across the whole index).
static void ApplyFolderByNameMapping(const RuntimeRiivolution::Mapping& mapping) {
    // Snapshot the current index: matches by filename may only target entries
    // that exist before this mapping, and RegisterFileEntry appends.
    std::map<std::string, std::vector<std::string>> discPathsByName;
    const size_t entryCount = g_fileEntries.size();
    for (size_t i = 0; i < entryCount; ++i) {
        const std::string& dvdPath = g_fileEntries[i].dvdPath;
        const size_t lastSlash = dvdPath.rfind('/');
        std::string name = lastSlash == std::string::npos ? dvdPath : dvdPath.substr(lastSlash + 1);
        RuntimeHle::LowerInPlace(name);
        if (!name.empty()) {
            discPathsByName[name].push_back(dvdPath);
        }
    }

    uint32_t replaced = 0;
    const auto applyEntry = [&](const fs::directory_entry& entry) {
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc) || entryEc) {
            return;
        }
        std::string name = HostPathText(entry.path().filename());
        RuntimeHle::LowerInPlace(name);
        const auto matches = discPathsByName.find(name);
        if (matches == discPathsByName.end()) {
            return;
        }
        const std::uintmax_t size = fs::file_size(entry.path(), entryEc);
        if (entryEc) {
            return;
        }
        for (const std::string& dvdPath : matches->second) {
            RegisterFileEntry(dvdPath, entry.path(), static_cast<uint32_t>(size));
            ++replaced;
        }
    };

    WalkDirectory(mapping.hostPath, mapping.recursive, /*announceErrors=*/false, applyEntry);

    RT_LOG(RT_TAG_DVD) << HostPathText(mapping.hostPath) << ": replaced " << replaced
              << " disc file(s) by filename" << std::endl;
}

// One line of a piece map: "<word> <decimal> ..." (ParseMapNumber reads the numbers).
static bool ParseMapNumber(const std::string& text, uint64_t& out) {
    if (text.empty() || text.size() > 20 || text.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text.c_str(), &end, 10);
    if (errno != 0 || end == nullptr || *end != '\0') {
        return false;
    }
    out = static_cast<uint64_t>(value);
    return true;
}

// Reads `map` (ModLayer.java writes it) for a base of `baseSize` bytes. False with `why` when it can't be used:
//   base_size <bytes of the file it was made over>
//   size <bytes of the pieced file>
//   piece <start> <length> base <offset in the base file>
//   piece <start> <length> file <offset> <file beside the map, the rest of the line>
//   also <disc file name> <file beside the map, the rest of the line>
static bool ReadPieceMap(const fs::path& map, uint64_t baseSize, PiecedFile& out, std::string& why) {
    std::ifstream in(map, std::ios::binary);
    if (!in) {
        why = "cannot read the map";
        return false;
    }
    bool haveBase = false, haveSize = false;
    std::string line;
    uint32_t lineNumber = 0;
    while (std::getline(in, line)) {
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::istringstream words(line);
        std::string word, a, b, kind, c;
        words >> word;
        const std::string at = "line " + std::to_string(lineNumber) + ": ";
        if (word == "base_size" || word == "size") {
            uint64_t value = 0;
            if (!(words >> a) || !ParseMapNumber(a, value)) {
                why = at + "bad number";
                return false;
            }
            if (word == "base_size") {
                if (value != baseSize) {
                    why = "made over a " + std::to_string(value) + "-byte file, this one has " + std::to_string(baseSize);
                    return false;
                }
                haveBase = true;
            } else {
                if (value == 0 || value > 0xFFFFFFFFull) {
                    why = at + "size outside 1..4 GiB";
                    return false;
                }
                out.size = value;
                haveSize = true;
            }
            continue;
        }
        if (word == "also") {
            std::string disc, name;
            words >> disc;
            std::getline(words, name);
            while (!name.empty() && name.front() == ' ') {
                name.erase(name.begin());
            }
            const fs::path relative = fs::path(name).lexically_normal();
            if (disc.empty() || disc.find_first_of("/\\:") != std::string::npos || name.empty() ||
                relative.is_absolute() || relative.has_root_name() ||
                (!relative.empty() && *relative.begin() == fs::path(".."))) {
                why = at + "bad also line";
                return false;
            }
            std::error_code ec;
            if (!fs::is_regular_file(map.parent_path() / relative, ec)) {
                why = at + HostPathText(relative) + " is missing";
                return false;
            }
            out.also.emplace_back("/" + disc, map.parent_path() / relative);
            continue;
        }
        if (word != "piece") {
            why = at + "unknown line";
            return false;
        }
        FilePiece piece;
        if (!(words >> a >> b >> kind >> c) || !ParseMapNumber(a, piece.start) || !ParseMapNumber(b, piece.length) ||
            !ParseMapNumber(c, piece.offset) || piece.length == 0) {
            why = at + "bad piece";
            return false;
        }
        if (kind == "base") {
            if (piece.offset > baseSize || piece.length > baseSize - piece.offset) {
                why = at + "outside the base file";
                return false;
            }
        } else if (kind == "file") {
            std::string name;
            std::getline(words, name);
            while (!name.empty() && name.front() == ' ') {
                name.erase(name.begin());
            }
            const fs::path relative = fs::path(name).lexically_normal();
            if (name.empty() || relative.is_absolute() || relative.has_root_name() ||
                (!relative.empty() && *relative.begin() == fs::path(".."))) {
                why = at + "bad file name";
                return false;
            }
            piece.fromBase = false;
            piece.host = map.parent_path() / relative;
            std::error_code ec;
            const uint64_t hostSize = fs::file_size(piece.host, ec);
            if (ec || piece.offset > hostSize || piece.length > hostSize - piece.offset) {
                why = at + HostPathText(relative) + " is missing or too short";
                return false;
            }
        } else {
            why = at + "unknown piece kind";
            return false;
        }
        out.pieces.push_back(std::move(piece));
    }
    if (!haveBase || !haveSize) {
        why = "no base_size or size";
        return false;
    }
    std::sort(out.pieces.begin(), out.pieces.end(),
              [](const FilePiece& x, const FilePiece& y) { return x.start < y.start; });
    uint64_t covered = 0;
    for (const FilePiece& piece : out.pieces) {
        if (piece.start < covered || piece.start > out.size || piece.length > out.size - piece.start) {
            why = "pieces overlap or run past the end";
            return false;
        }
        covered = piece.start + piece.length;
    }
    return true;
}

// An overlay root's .afs folder: one "<disc file name>.map" per pieced file (ModLayer.java: the mods' AFS members).
// Each is applied over what its disc path resolves to now, the roots below this one and the disc registered first,
// so a mod's members go over the translation patch's archive as they go over the disc's. A map made over another
// base (the patch changed since; its base_size differs) is left out and the log says so: the game then plays that
// archive without the mods' members rather than with members in the wrong places.
static void ApplyPieceMaps(const fs::path& root) {
    std::error_code ec;
    const fs::path dir = root / ".afs";
    if (!fs::is_directory(dir, ec)) {
        return;
    }
    std::vector<fs::path> maps;
    for (const auto& item : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        std::error_code itemEc;
        if (item.is_regular_file(itemEc) && item.path().extension() == ".map") {
            maps.push_back(item.path());
        }
    }
    std::sort(maps.begin(), maps.end());
    for (const fs::path& map : maps) {
        const std::string dvdPath = DvdFstContract::CanonicalizePath("/" + HostPathText(map.stem()));
        const auto found = g_pathToEntry.find(NormalizePath(dvdPath));
        if (found == g_pathToEntry.end() || found->second < 0 ||
            found->second >= static_cast<int32_t>(g_fileEntries.size()) || g_fileEntries[found->second].isDirectory) {
            RT_LOG(RT_TAG_DVD) << HostPathText(map) << ": no " << dvdPath << " to piece, skipped" << std::endl;
            continue;
        }
        const DVDFileEntry base = g_fileEntries[found->second];
        PiecedFile pieced;
        pieced.base = base.hostPath;
        std::string why;
        if (!ReadPieceMap(map, base.size, pieced, why)) {
            RT_LOG(RT_TAG_DVD) << dvdPath << ": the mods' map is not used (" << why << "), the archive plays without "
                               << "their members" << std::endl;
            continue;
        }
        const size_t pieces = pieced.pieces.size();
        const uint64_t size = pieced.size;
        for (const auto& [discPath, host] : pieced.also) {
            std::error_code sizeEc;
            const uint64_t bytes = fs::file_size(host, sizeEc);
            if (!sizeEc && bytes <= 0xFFFFFFFFull) {
                RegisterFileEntry(discPath, host, static_cast<uint32_t>(bytes));
            }
        }
        g_piecedFiles[map.native()] = std::move(pieced);
        RegisterFileEntry(base.dvdPath, map, static_cast<uint32_t>(size));
        RT_LOG(RT_TAG_DVD) << dvdPath << ": " << pieces << " pieces from " << HostPathText(map) << ", " << size
                           << " bytes (was " << base.size << ")" << std::endl;
    }
}

static void ScanOverlayRoot(const RuntimeRiivolution::Overlay& overlay) {
    if (!overlay.patches) {
        // Fallback for mod roots that mirror the disc filesystem directly (not a
        // Riivolution pack, which wouldn't map anything useful this way).
        RT_LOG(RT_TAG_DVD) << HostPathText(overlay.root)
                  << ": no Riivolution XML found, treating the root as a disc-shaped overlay"
                  << std::endl;
        ScanDirectory(overlay.root, "/", true, true, /*skipPieceMaps=*/true);
        ApplyPieceMaps(overlay.root);
        return;
    }

    for (const auto& mapping : overlay.patches->mappings) {
        switch (mapping.kind) {
        case RuntimeRiivolution::Mapping::Kind::File: {
            if (!mapping.create && !DvdEntryExists(mapping.discPath)) {
                break;
            }
            std::error_code ec;
            const std::uintmax_t size = fs::file_size(mapping.hostPath, ec);
            if (!ec) {
                RegisterFileEntry(mapping.discPath, mapping.hostPath, static_cast<uint32_t>(size));
            }
            break;
        }
        case RuntimeRiivolution::Mapping::Kind::Folder:
            ScanDirectory(mapping.hostPath, mapping.discPath, mapping.recursive, mapping.create);
            break;
        case RuntimeRiivolution::Mapping::Kind::FolderByName:
            ApplyFolderByNameMapping(mapping);
            break;
        }
    }
}

static fs::path ResolveDvdMappedHostPath(const std::string& dvdPath, const fs::path& fallbackHostPath) {
    const std::string normalized = NormalizePath(dvdPath);
    const auto it = g_pathToEntry.find(normalized);
    if (it != g_pathToEntry.end() && it->second >= 0 &&
        it->second < static_cast<int32_t>(g_fileEntries.size())) {
        return g_fileEntries[it->second].hostPath;
    }

    for (const auto& overlay : RuntimeRiivolution::Overlays()) {
        const fs::path candidate = overlay.root / fs::path(normalized.substr(1));
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }

    return fallbackHostPath;
}

[[noreturn]] static void FailRuntimeFst(const std::string& reason) {
    RT_LOGF(RT_TAG_DVD, "ERROR: cannot publish the runtime FST: %s\n", reason.c_str());
    FailDvd("dvd_fst", "DVD file table is unavailable", reason);
}

static void BuildAndPublishRuntimeFst() {
    // Preserve real disc offsets where a runtime entry replaces a file from the
    // extracted image. Created Riivolution paths have no physical disc extent;
    // they are opened by their shared FST/SDK entry number instead.
    for (const FstFileEntry& fstFile : g_fstFiles) {
        const auto mapped = g_pathToEntry.find(NormalizePath(fstFile.dvdPath));
        if (mapped == g_pathToEntry.end() || mapped->second < 0 ||
            mapped->second >= static_cast<int32_t>(g_fileEntries.size())) {
            continue;
        }
        DVDFileEntry& entry = g_fileEntries[mapped->second];
        // A replacement larger than the disc's file would run into the files after it, and reads find
        // their file by disc offset (DVDReadPrio below, from a startAddr that may point inside the file):
        // the translation patch's linkDt01.afs is 14 MB larger than the disc's, so reads in its last 14 MB
        // would find linkDt01.alg and linkDt02.afs (the ID edition's in-place patch laid sys/fst.bin out
        // again for the same reason). It gets a range of its own after every other file instead, as a
        // created file does.
        if (entry.size > fstFile.size) {
            RT_LOG(RT_TAG_DVD) << entry.dvdPath << ": " << entry.size << " bytes, larger than the disc's "
                               << fstFile.size << ", read from a new disc range" << std::endl;
            continue;
        }
        entry.discOffsetWords = fstFile.start / 4u;
    }

    // Give runtime-added files unique synthetic disc ranges so reads can find them.
    uint64_t nextFreeBytes = 0;
    for (const FstFileEntry& fstFile : g_fstFiles) {
        nextFreeBytes = std::max(nextFreeBytes, static_cast<uint64_t>(fstFile.end));
    }
    for (const DVDFileEntry& entry : g_fileEntries) {
        if (entry.discOffsetWords != 0) {
            nextFreeBytes = std::max(
                nextFreeBytes, static_cast<uint64_t>(entry.discOffsetWords) * UINT64_C(4) +
                                   static_cast<uint64_t>(entry.size));
        }
    }
    for (DVDFileEntry& entry : g_fileEntries) {
        if (entry.isDirectory || entry.discOffsetWords != 0) {
            continue;
        }
        nextFreeBytes = (nextFreeBytes + 31ull) & ~31ull;
        if (nextFreeBytes / 4ull > 0xFFFFFFFFull) {
            FailRuntimeFst("synthetic disc extents exceed the 32-bit FST word offset range");
        }
        entry.discOffsetWords = static_cast<uint32_t>(nextFreeBytes / 4ull);
        nextFreeBytes += std::max<uint32_t>(entry.size, 4u);
    }

    std::vector<DvdFstContract::RegisteredFile> registrations;
    registrations.reserve(g_fileEntries.size());
    for (const DVDFileEntry& entry : g_fileEntries) {
        registrations.push_back({entry.hostPath, entry.dvdPath, entry.size, entry.discOffsetWords});
    }

    DvdFstContract::Image image;
    try {
        image = DvdFstContract::BuildImage(registrations);
    } catch (const std::exception& error) {
        FailRuntimeFst(error.what());
    }

    std::vector<DVDFileEntry> indexedEntries;
    indexedEntries.reserve(image.entries.size());
    for (const DvdFstContract::IndexedEntry& entry : image.entries) {
        indexedEntries.push_back({entry.hostPath, entry.dvdPath, entry.size,
                                  entry.discOffsetWords, entry.isDirectory});
    }
    g_fileEntries = std::move(indexedEntries);
    g_pathToEntry = std::move(image.pathToEntry);

    g_publishedExtents.clear();
    g_publishedExtents.reserve(g_fileEntries.size());
    for (size_t i = 0; i < g_fileEntries.size(); ++i) {
        const DVDFileEntry& entry = g_fileEntries[i];
        if (entry.isDirectory || entry.discOffsetWords == 0) {
            continue;
        }
        const uint64_t startBytes = static_cast<uint64_t>(entry.discOffsetWords) * 4ull;
        // Give empty files a one-byte range so their handles still resolve.
        const uint64_t endBytes = startBytes + std::max<uint32_t>(entry.size, 1u);
        g_publishedExtents.push_back({startBytes, endBytes, static_cast<int32_t>(i)});
    }
    std::sort(g_publishedExtents.begin(), g_publishedExtents.end(),
              [](const PublishedExtent& a, const PublishedExtent& b) {
                  return a.startBytes < b.startBytes;
              });

    // Use the FST memory reserved before guest code can allocate over it.
    if (g_dvdFstReservedBase == 0 || image.bytes.size() > g_dvdFstReservedSize ||
        !Memory::Contains(g_dvdFstReservedBase, g_dvdFstReservedSize)) {
        std::ostringstream reason;
        reason << "The " << image.bytes.size() << "-byte runtime FST does not fit the "
               << g_dvdFstReservedSize << "-byte guest reservation at 0x" << std::hex
               << g_dvdFstReservedBase << ".";
        FailRuntimeFst(reason.str());
    }

    const uint32_t fstAddress = g_dvdFstReservedBase;
    for (size_t i = 0; i < image.bytes.size(); ++i) {
        Memory::Write8(fstAddress + static_cast<uint32_t>(i), image.bytes[i]);
    }

    Memory::Write32(0x80000038u, fstAddress);
    Memory::Write32(0x8000003Cu, static_cast<uint32_t>(image.bytes.size()));

    RT_LOG(RT_TAG_DVD) << "published " << image.entries.size() << " FST entries ("
              << image.bytes.size() << " bytes) at 0x" << std::hex << fstAddress
              << " inside the boot-time MEM2 reservation" << std::dec << std::endl;

    if (const char* dumpPath = std::getenv("MKW_DUMP_FST")) {
        std::ofstream dump(dumpPath, std::ios::binary);
        dump.write(reinterpret_cast<const char*>(image.bytes.data()),
                   static_cast<std::streamsize>(image.bytes.size()));
        RT_LOG(RT_TAG_DVD) << "dumped published FST to " << dumpPath << std::endl;
    }
}

extern "C" const char* DVDResolveHostPathForTest(const char* dvdPath)
{
    static std::string resolved;
    resolved.clear();

    if (!dvdPath || dvdPath[0] == '\0') {
        return nullptr;
    }

    DVDInit_8015EA1C();
    const std::string normalized = NormalizePath(dvdPath);
    const auto it = g_pathToEntry.find(normalized);
    if (it == g_pathToEntry.end() ||
        it->second < 0 ||
        it->second >= static_cast<int32_t>(g_fileEntries.size()) ||
        g_fileEntries[it->second].isDirectory) {
        return nullptr;
    }

    resolved = HostPathText(g_fileEntries[it->second].hostPath);
    return resolved.c_str();
}

// ============================================================================
// High-Level DVD API
// ============================================================================

static void InitDvdWaitingQueues()
{
    constexpr uint32_t kQueueBase = 0x805A6810;  // WaitingQueue[4] (Basara)
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t queue = kQueueBase + (i * 8);
        Memory::Write32(queue + 0, queue);
        Memory::Write32(queue + 4, queue);
    }
}

static void CompleteDvdCancelState()
{
    InitDvdWaitingQueues();

    // These are the SDK DVD globals used by DVDCancelAll/__DVDPrepareReset.
    // The actual drive work is HLE'd, so complete pending cancel/reset waits.
    // (MKW also set CancelAllSyncComplete; NSMBW does not link DVDCancelAll, so it has no such flag.)
    Memory::Write32(0x80662AA8, 0); // executing (Basara)
}

// Save states (hle/savestate): the disc as the game sees it, for a state's header. The entry order is the
// guest's entry numbers, and the sizes and disc offsets are what the DVDFileInfo blocks in guest RAM hold, so a
// state is only loaded over the same published table: the same game files laid out the same way, with the same
// translation patch over them (an overlay's files get offsets of their own). Read on the game thread after
// DVDInit built the table, which never changes after that; 0 before.
uint64_t DVD_SaveStateFingerprint() {
    if (!g_dvdInitialized) return 0;
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    for (const DVDFileEntry& e : g_fileEntries) {
        const std::string path = DvdFstContract::NormalizeLookupPath(e.dvdPath);
        mix(path.data(), path.size());
        const uint32_t words[3] = {e.size, e.discOffsetWords, e.isDirectory ? 1u : 0u};
        mix(words, sizeof(words));
    }
    return h;
}

// 0x801CAD30 -> DVDInit
extern "C" void DVDInit_8015EA1C()
{
    if (g_dvdInitialized) return;
    RT_LOG(RT_TAG_RUNTIME) << "JT@dvdinit: " << std::hex << Memory::Read32(0x804EB870u) << std::dec << std::endl;
    // The scan below builds g_fileEntries incrementally, so a re-entrant call
    // must not start a second scan on top of a half-built index and duplicate
    // every entry.
    static bool initializing = false;
    if (initializing) return;
    initializing = true;


    // 1. Initialize Global Flags (Emulate OS state)
    // These addresses are standard OS globals for DVD context
    Memory::Write32(0x80662A64, 1);  // DVDInitialized (Basara)
    CompleteDvdCancelState();

    // 2. Initialize DVD Context structures (prevent crashes in callbacks)
    // Basara: 4 DVDLow contexts at 0x805A6A20 (stride 0x20). newContext (0x8036D384 path)
    // spins unless +0x0C holds the magic 0xFEEBDAED; +0x08 = inUse.
    for (uint32_t i = 0; i < 4; ++i) {
        Memory::Write32(0x805A6A20u + i * 0x20u + 0x08u, 0);
        Memory::Write32(0x805A6A20u + i * 0x20u + 0x0Cu, 0xFEEBDAEDu);
    }

    // 3. Set Low Memory Globals (The "Magic" Identification)
    // This tells the game "Yes, I am Mario Kart Wii"
    uint32_t diskHeader = 0x80000000;
    Memory::Write32(diskHeader + 0x00, CurrentDiscGameCode());
    Memory::Write16(diskHeader + 0x04, 0x3031);     // '01' (Maker)
    Memory::Write8(diskHeader + 0x06, 0x01);        // Disk #1
    // 4. Scan Files
    const fs::path& rootPath = GetDvdRoot();
    
    if (g_discImage) {
        // The image's files/ and sys/, mapped as the folders are below.
        for (const disc::DiscFile& file : g_discImage->Files()) {
            const bool sys = file.path.rfind("sys/", 0) == 0;
            const std::string dvdPath = sys ? "/" + file.path : file.path.substr(file.path.find('/'));
            RegisterFileEntry(dvdPath, ImageHostPath(rootPath, file.path), static_cast<uint32_t>(file.size));
        }
    } else {
        // Map "<dvd_root>/files" -> "/"
        ScanDirectory(rootPath / "files", "/");

        // Map "<dvd_root>/sys" -> "/sys/" (e.g. main.dol, bi2.bin)
        ScanDirectory(rootPath / "sys", "/sys/");
    }

    const auto& overlays = RuntimeRiivolution::Overlays();
    if (overlays.empty() && RuntimeProduct::IsRetroRewind()) {
        RT_LOG(RT_TAG_DVD) << "WARNING: no Retro Rewind overlay root was found. "
                     "File replacements (menu archives, karts, drivers, courses) will not apply "
                     "and the game will look and play like the unmodded disc. Set "
                     "[paths] retro_rewind_root in Config.toml "
                     "with the RetroRewind6 folder."
                  << std::endl;
    }
    // RegisterFileEntry lets the last registration win, so apply the roots in
    // reverse discovery order: the explicitly configured root outranks the mod
    // manifest.
    const size_t vanillaEntryCount = g_fileEntries.size();
    for (auto overlay = overlays.rbegin(); overlay != overlays.rend(); ++overlay) {
        ScanOverlayRoot(*overlay);
    }
    RT_LOG(RT_TAG_DVD) << "disc index: " << vanillaEntryCount << " disc file(s), "
              << (g_fileEntries.size() - vanillaEntryCount) << " overlay registration(s) from "
              << overlays.size() << " root(s)" << std::endl;
    CheckDiscArchives();

    StartReadCachePreload();

    // Load FST mapping so real files keep their physical disc extents.
    LoadFstIndex();
    BuildAndPublishRuntimeFst();

    // Initialize the translated DVD filesystem so it can use the published FST.
    constexpr uint32_t kDvdFsInitAddress = 0x803663F0;
    if (TranslatedFunctionRegistry::FindByAddressPtr(kDvdFsInitAddress)) {
        InvokeIndirectCpu(kDvdFsInitAddress, &GetPersistentCpuContext());
    }

    g_dvdInitialized = true;
    initializing = false;
}
PPC_NATIVE_OVERRIDE_VOID(80366F48, DVDInit_8015EA1C, (), ());

// FST-only DVD functions run translated so mods can override them safely.

// 0x801CAB20 -> DVDReadPrio
extern "C" int32_t DVDReadPrio_8015E834(uint32_t fileInfoPtr, uint32_t bufferPtr, int32_t length, int32_t offset, int32_t prio)
{
    (void)prio;

    uint32_t startWords = 0;
    try {
        startWords = Memory::Read32(fileInfoPtr + DVD_FILEINFO_OFFSET_ADDR);
    } catch (const Memory::AccessViolation&) {
        return DvdReadFatal(fileInfoPtr, "<invalid DVD file info>", offset,
                            length > 0 ? static_cast<uint32_t>(length) : 0,
                            "DVD file info is outside guest memory");
    }

    // Treat startAddr as an FST offset, including offsets inside a file.
    const uint64_t startBytes = static_cast<uint64_t>(startWords) * 4ull;
    const PublishedExtent* extent = FindPublishedExtentForByteOffset(startBytes);
    if (!extent) {
        return DvdReadFatal(fileInfoPtr, "<unresolved DVD file handle>", offset,
                            length > 0 ? static_cast<uint32_t>(length) : 0,
                            "DVD file info does not reference a published FST extent");
    }

    const DVDFileEntry& entry = g_fileEntries[extent->entryIndex];

    if (offset < 0 || length < 0) {
        return DvdReadFatal(fileInfoPtr, HostPathText(entry.hostPath), offset,
                            length > 0 ? static_cast<uint32_t>(length) : 0,
                            "negative DVD read offset or length");
    }

    const uint64_t extentBias = startBytes - extent->startBytes;
    const uint64_t requestedOffset = extentBias + static_cast<uint32_t>(offset);
    uint32_t uLength = (uint32_t)length;

    if (requestedOffset >= entry.size) {
        return DvdReadFatal(fileInfoPtr, HostPathText(entry.hostPath), offset, uLength,
                            "read offset is outside the indexed DVD file");
    }
    const uint32_t uOffset = static_cast<uint32_t>(requestedOffset);

    if (uLength > entry.size - uOffset) {
        uLength = entry.size - uOffset;
    }

    if (uLength != 0 && !Memory::Contains(bufferPtr, uLength)) {
        return DvdReadFatal(fileInfoPtr, HostPathText(entry.hostPath), offset, uLength,
                            "DVD read destination is outside guest memory");
    }

    std::vector<uint8_t> tempBuf;
    DvdReadContract::HostReadFailure failure;
    if (!ReadHostFile(entry.hostPath, uOffset, uLength, tempBuf, failure)) {
        ReportDvdReadError(HostPathText(entry.hostPath), offset, uLength, DvdReadContract::Describe(failure));
        FailDamagedGameFile(entry, failure);
    }

    CopyToGuestAsDma(bufferPtr, tempBuf.data(), uLength);

    Memory::Write32(fileInfoPtr + DVD_CB_OFFSET_TRANSFERRED, uLength);
    Memory::Write32(fileInfoPtr + DVD_CB_OFFSET_STATE, DVD_STATE_END);
    CompleteDvdCancelState();

    return static_cast<int32_t>(uLength);
}
PPC_NATIVE_OVERRIDE(80366D08, DVDReadPrio_8015E834, int32_t, (uint32_t f, uint32_t b, int32_t l, int32_t o, int32_t p), (f, b, l, o, p));

// 0x801CAA30 -> DVDReadAsyncPrio (internal)
// HLE: perform synchronous read and invoke callback immediately.
extern "C" int32_t DVD__ReadAsyncPrio_HLE_8015e74c(uint32_t fileInfoPtr,
                                                   uint32_t bufferPtr,
                                                   int32_t length,
                                                   int32_t offset,
                                                   uint32_t callbackPtr,
                                                   int32_t prio)
{
    const int32_t bytesRead = DVDReadPrio_8015E834(fileInfoPtr, bufferPtr, length, offset, prio);

    InvokeDvdCallback(callbackPtr, bytesRead, fileInfoPtr);
    CompleteDvdCancelState();
    return bytesRead >= 0 ? 1 : 0;
}
PPC_NATIVE_OVERRIDE(80366C20, DVD__ReadAsyncPrio_HLE_8015e74c, int32_t,
         (uint32_t f, uint32_t b, int32_t l, int32_t o, uint32_t cb, int32_t p),
         (f, b, l, o, cb, p));

// 0x801CECC0 -> DVDReadAbsAsyncPrio (internal)
// HLE: resolve the absolute disc offset to a host file and read it.
extern "C" int32_t DVD__ReadAbsAsyncPrio_HLE_801628cc(uint32_t cmdBlockPtr,
                                                      uint32_t bufferPtr,
                                                      int32_t length,
                                                      int32_t offset,
                                                      uint32_t callbackPtr,
                                                      int32_t prio)
{
    (void)prio;
    int32_t bytesRead = -1;
    {
        AbsReadResult readInfo;
        const uint32_t requestedLength = length > 0 ? static_cast<uint32_t>(length) : 0;
        const uint32_t absoluteOffset = static_cast<uint32_t>(offset);
        if (length < 0) {
            bytesRead = DvdReadFatal(cmdBlockPtr, "<unmapped DVD offset>", absoluteOffset, 0,
                                     "negative absolute DVD read length");
        } else if (!ResolveAbsRead(absoluteOffset, requestedLength, readInfo)) {
            bytesRead = DvdReadFatal(cmdBlockPtr, "<unmapped DVD offset>", absoluteOffset,
                                     requestedLength,
                                     "absolute DVD read offset is not mapped to a host file");
        } else if (requestedLength != 0 && readInfo.readLength != requestedLength) {
            bytesRead = DvdReadFatal(cmdBlockPtr, HostPathText(readInfo.entry->hostPath),
                                     readInfo.fileOffset, requestedLength,
                                     "requested range extends beyond the indexed DVD file");
        } else if (requestedLength != 0 && !Memory::Contains(bufferPtr, requestedLength)) {
            bytesRead = DvdReadFatal(cmdBlockPtr, HostPathText(readInfo.entry->hostPath),
                                     readInfo.fileOffset, requestedLength,
                                     "DVD read destination is outside guest memory");
        } else {
            std::vector<uint8_t> tempBuf;
            DvdReadContract::HostReadFailure failure;
            if (!ReadHostFile(readInfo.entry->hostPath,
                                            readInfo.fileOffset,
                                            readInfo.readLength,
                                            tempBuf,
                                            failure)) {
                ReportDvdReadError(HostPathText(readInfo.entry->hostPath), readInfo.fileOffset,
                                   readInfo.readLength, DvdReadContract::Describe(failure));
                FailDamagedGameFile(*readInfo.entry, failure);
            } else {
                CopyToGuestAsDma(bufferPtr, tempBuf.data(), tempBuf.size());
                bytesRead = static_cast<int32_t>(tempBuf.size());
            }
        }

        if (bytesRead >= 0) {
            try {
                Memory::Write32(cmdBlockPtr + DVD_CB_OFFSET_STATE, DVD_STATE_END);
                Memory::Write32(cmdBlockPtr + DVD_CB_OFFSET_TRANSFERRED,
                                static_cast<uint32_t>(bytesRead));
            } catch (const Memory::AccessViolation&) {
            }
        }
    }

    InvokeDvdCallback(callbackPtr, bytesRead, cmdBlockPtr);
    CompleteDvdCancelState();
    return bytesRead >= 0 ? 1 : 0;
}
PPC_NATIVE_OVERRIDE(8036A878, DVD__ReadAbsAsyncPrio_HLE_801628cc, int32_t,
         (uint32_t cb, uint32_t b, int32_t l, int32_t o, uint32_t cbfn, int32_t p),
         (cb, b, l, o, cbfn, p));


// ============================================================================
// Low-Level / Core DVD (The "Magic" Handlers)
// ============================================================================

// 0x801D1230 -> DVDLowInit
extern "C" int32_t DVDLowInit_80164848() {
    // Just ensure init is done
    DVDInit_8015EA1C(); 
    return 1;
}
PPC_NATIVE_OVERRIDE(8036BC78, DVDLowInit_80164848, int32_t, (), ());

extern "C" int32_t DVDLowInquiry_80165A30(uint32_t cmdBlockPtr, uint32_t callback)
{
    // HLE: acknowledge the drive is present. Must mark the command block complete
    // (State = 0) or callers polling this address hang waiting for "Busy" to clear.
    if (cmdBlockPtr) {
        Memory::Write32(cmdBlockPtr + DVD_CB_OFFSET_STATE, DVD_STATE_END);
    }
    CompleteDvdCancelState();

    return 1; // Return 1 to indicate the command was successfully issued.
}
PPC_NATIVE_OVERRIDE(8036C758, DVDLowInquiry_80165A30, int32_t, (uint32_t b, uint32_t c), (b, c));

// 0x801D14A0 -> DVDLowReadDiskID
extern "C" int32_t DVDLowReadDiskID_80164AAC(uint32_t diskIdPtr, uint32_t callback) {
    if (diskIdPtr) {
        Memory::Write32(diskIdPtr + 0x00, CurrentDiscGameCode());
        Memory::Write16(diskIdPtr + 0x04, 0x3031);
        Memory::Write8 (diskIdPtr + 0x06, 0x01);
    }
    CompleteDvdCancelState();
    return 1; // Success
}
PPC_NATIVE_OVERRIDE(8036BEDC, DVDLowReadDiskID_80164AAC, int32_t, (uint32_t p, uint32_t c), (p, c));

// 0x801D2F20 -> DVDLowRead (And 0x801D2130 UnencryptedRead)
// The game calls this to read the Disk Header (offset 0) or raw data.
extern "C" int32_t DVDLowRead_80166330(uint32_t buffer, uint32_t length, uint32_t offset, uint32_t callback)
{
    const auto finish = [callback](bool succeeded) {
        const auto completion = DvdReadContract::CompletionFor(succeeded);
        InvokeDvdLowCallback(callback, completion.callbackResult);
        CompleteDvdCancelState();
        return completion.returnValue;
    };

    if (length == 0) {
        return finish(true);
    }

    if (offset == 0 && length >= 0x20) {
        if (!Memory::Contains(buffer, length)) {
            ReportDvdReadError("<synthetic disc header>", offset, length,
                               "DVD read destination is outside guest memory");
            return finish(false);
        }
        Memory::Write32(buffer + 0x00, CurrentDiscGameCode());
        Memory::Write16(buffer + 0x04, 0x3031);     // 01
        GxNotifyGuestRamDmaWrite(buffer, length);
        return finish(true);
    }

    AbsReadResult readInfo;
    if (!ResolveAbsRead(offset, length, readInfo)) {
        ReportDvdReadError("<unmapped DVD offset>", offset, length,
                           "absolute DVD read offset is not mapped to a host file");
        return finish(false);
    }
    if (readInfo.readLength != length) {
        ReportDvdReadError(HostPathText(readInfo.entry->hostPath), readInfo.fileOffset, length,
                           "requested range extends beyond the indexed DVD file");
        return finish(false);
    }
    if (!Memory::Contains(buffer, length)) {
        ReportDvdReadError(HostPathText(readInfo.entry->hostPath), readInfo.fileOffset, length,
                           "DVD read destination is outside guest memory");
        return finish(false);
    }

    std::vector<uint8_t> tempBuf;
    DvdReadContract::HostReadFailure failure;
    if (!ReadHostFile(readInfo.entry->hostPath,
                                    readInfo.fileOffset,
                                    readInfo.readLength,
                                    tempBuf,
                                    failure)) {
        ReportDvdReadError(HostPathText(readInfo.entry->hostPath), readInfo.fileOffset,
                           readInfo.readLength, DvdReadContract::Describe(failure));
        FailDamagedGameFile(*readInfo.entry, failure);
    }

    CopyToGuestAsDma(buffer, tempBuf.data(), tempBuf.size());
    return finish(true);
}
PPC_NATIVE_OVERRIDE(8036CEC4, DVDLowRead_80166330, int32_t, (uint32_t b, uint32_t l, uint32_t o, uint32_t c), (b, l, o, c));

// UnencryptedRead has the same completion and failure contract as DVDLowRead.
extern "C" int32_t DVDLowUnencryptedRead_80165708(uint32_t b, uint32_t l, uint32_t o, uint32_t c) {
    return DVDLowRead_80166330(b, l, o, c);
}
PPC_NATIVE_OVERRIDE(8036C430, DVDLowUnencryptedRead_80165708, int32_t, (uint32_t b, uint32_t l, uint32_t o, uint32_t c), (b, l, o, c));

// ============================================================================
// Other Necessary Stubs
// ============================================================================

extern "C" int32_t DVDCheckDevice_801643FC() { return 1; } // Ready
#if 0
PPC_NATIVE_OVERRIDE(801D0980, DVDCheckDevice_801643FC, int32_t, (), ());
#endif

extern "C" int32_t DVDLowClearCoverInterrupt_80166964(uint32_t cb) { return 1; }
PPC_NATIVE_OVERRIDE(8036C2CC, DVDLowClearCoverInterrupt_80166964, int32_t, (uint32_t cb), (cb));
// Basara: second function with the same DSY hash (called from stateReady with cb=0).
PPC_NATIVE_OVERRIDE(8036D384, DVDLowClearCoverInterrupt_80166964, int32_t, (uint32_t cb), (cb));

