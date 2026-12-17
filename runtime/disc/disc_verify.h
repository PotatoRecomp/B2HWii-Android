// disc_verify.h - Verify Game File: whether a Wii disc image (ISO, WBFS, RVZ, NKit) is whole and undamaged.
// It is about integrity, not about being the original disc: a translated image rebuilt with new hashes (as WIT
// and the translation's own tool do) is intact. Built into the launcher's libbasara_disc only.
#pragma once

#include "disc_extract.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace disc {

struct VerifyReport {
    enum class Status {
        Intact,           // every block of the game's files matches its hashes (or, without hashes, reads)
        Damaged,          // some don't: bad bytes, zeros, a read error
        CutShort,         // the file ends before the game's data does
        ModifiedUnhashed, // many blocks differ from their hashes and nothing else is wrong: changed without new
                          // hashes (some patch tools), where damage can't be told from the change
        Unreadable,       // not an image this can read (message says why)
        Cancelled,
    };
    Status status = Status::Intact;
    std::string id;       // the disc header's game ID ("RBSJ08")
    int revision = 0;
    std::string kind;     // "ISO", "WBFS", "RVZ (Zstandard, 128 KiB chunks)", "ISO (no hashes: NKit)"
    bool hashed = false;  // the hash tree was checked; false: every file was read, nothing more can be checked
    std::string h3Sha1;   // SHA-1 of the partition's H3 table (hex): one value for one game partition's contents
    std::string tmd;      // "ok" when the TMD's content hash is that SHA-1, "differs", or "" (not read)
    uint64_t files = 0, fileBytes = 0;          // the game's files (sys/ and files/) and their bytes
    uint64_t blocks = 0, badBlocks = 0;         // 0x8000-byte blocks holding the files' data: checked, damaged
    uint64_t zeroBlocks = 0, readErrors = 0;    // of the damaged: all zeros, unreadable or past the end
    uint64_t h3Mismatches = 0;  // ISO/WBFS blocks whose data matches their own hashes but not the H3 table
    // The first damage: what failed ("data", "H1", "H2", "H3", "zeros", "read", "missing", "outside"), the game's
    // file it is in ("files/linkDt01.afs"), where in that file, and where in the image file (~0: unknown).
    std::string level, file, detail;
    uint64_t fileOffset = 0, imageOffset = ~uint64_t{0};
    std::vector<std::string> badFiles;  // every file with damage, in disc order (16 at most)
    uint64_t imageSize = 0, neededSize = 0;  // CutShort: the image file's size, and how big it must be
    std::string message;  // Unreadable (and a read error): the reader's words
    std::vector<DiscFile> list;  // the game's files with their sizes
    double seconds = 0;
};

// Bytes checked so far, in all, and the game's file being checked; false stops the check.
using VerifyProgress = std::function<bool(uint64_t done, uint64_t total, const std::string& file)>;

// Checks the image `read` reads: its game partition's hash tree (H0 for every 1 KiB of each block holding the
// game's files, H1, H2 and the H3 table) and every file read whole. `imageSize` is the image file's size (0:
// unknown), to tell a file cut short from a damaged one. Uses a few threads; `progress` is called on this one.
VerifyReport Verify(const ReadAt& read, uint64_t imageSize, const VerifyProgress& progress);

// `report` as "key: value" lines, for the launcher (DiscImport.verify) and the log.
std::string ReportText(const VerifyReport& report);

}  // namespace disc
