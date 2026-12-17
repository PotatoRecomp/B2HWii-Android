// disc_verify.cpp - see disc_verify.h. Built into libbasara_disc in place of disc_extract.cpp, which it includes:
// the check needs the image readers' insides (the blocks as stored, RVZ's hash exceptions), and the game's
// libmain, which builds disc_extract.cpp alone, has no use for it. The blocks are checked as Dolphin's
// VolumeWii::CheckBlockIntegrity does; RVZ's hashes are made again and its exceptions applied as
// docs/WiaAndRvz.md describes, so an RVZ is checked against the same H3 table as the ISO it came from.
#include "disc_verify.h"

#include "disc_extract.cpp"

namespace disc {
namespace {

// --- SHA-1 -------------------------------------------------------------------------------------

u32 Rol(u32 v, int n) { return v << n | v >> (32 - n); }

void Sha1BlocksPortable(u32 state[5], const u8* data, size_t count) {
    for (; count != 0; --count, data += 64) {
        u32 w[80];
        for (int i = 0; i < 16; ++i) w[i] = Be32(data + i * 4);
        for (int i = 16; i < 80; ++i) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        u32 a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        for (int i = 0; i < 80; ++i) {
            u32 f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            const u32 t = Rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = Rol(b, 30);
            b = a;
            a = t;
        }
        state[0] += a, state[1] += b, state[2] += c, state[3] += d, state[4] += e;
    }
}

#if defined(__aarch64__) && defined(__linux__)
// The ARMv8 SHA-1 instructions, four rounds at a time: nearly every 64-bit phone has them, and the check hashes
// every byte of the game (4 GB) at least once.
__attribute__((target("sha2"))) void Sha1BlocksArm(u32 state[5], const u8* data, size_t count) {
    static constexpr u32 kK[4] = {0x5A827999, 0x6ED9EBA1, 0x8F1BBCDC, 0xCA62C1D6};
    uint32x4_t abcd = vld1q_u32(state);
    u32 e = state[4];
    for (; count != 0; --count, data += 64) {
        const uint32x4_t abcdStart = abcd;
        const u32 eStart = e;
        uint32x4_t w[4];
        for (int i = 0; i < 4; ++i) w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + i * 16)));
        for (int r = 0; r < 20; ++r) {
            const uint32x4_t wk = vaddq_u32(w[r % 4], vdupq_n_u32(kK[r / 5]));
            const u32 next = vsha1h_u32(vgetq_lane_u32(abcd, 0));
            if (r < 5) {
                abcd = vsha1cq_u32(abcd, e, wk);
            } else if (r < 10 || r >= 15) {
                abcd = vsha1pq_u32(abcd, e, wk);
            } else {
                abcd = vsha1mq_u32(abcd, e, wk);
            }
            e = next;
            // The words four rounds on: W[r+4] from W[r], W[r+1], W[r+2] and W[r+3].
            if (r < 16) w[r % 4] = vsha1su1q_u32(vsha1su0q_u32(w[r % 4], w[(r + 1) % 4], w[(r + 2) % 4]), w[(r + 3) % 4]);
        }
        abcd = vaddq_u32(abcd, abcdStart);
        e += eStart;
    }
    vst1q_u32(state, abcd);
    state[4] = e;
}

bool HasArmSha1() {
#ifndef HWCAP_SHA1
    constexpr unsigned long HWCAP_SHA1 = 1ul << 5;
#endif
    return (getauxval(AT_HWCAP) & HWCAP_SHA1) != 0;
}

// The instructions are used only once they hash like the portable code.
bool ArmSha1MatchesPortable() {
    if (!HasArmSha1()) return false;
    u8 data[64 * 7];
    for (size_t i = 0; i < sizeof(data); ++i) data[i] = static_cast<u8>(i * 151 + 7);
    u32 a[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}, b[5];
    std::memcpy(b, a, sizeof(a));
    Sha1BlocksPortable(a, data, 7);
    Sha1BlocksArm(b, data, 7);
    return std::memcmp(a, b, sizeof(a)) == 0;
}
#endif

void Sha1Blocks(u32 state[5], const u8* data, size_t count) {
#if defined(__aarch64__) && defined(__linux__)
    static const bool arm = ArmSha1MatchesPortable();
    if (arm) {
        Sha1BlocksArm(state, data, count);
        return;
    }
#endif
    Sha1BlocksPortable(state, data, count);
}

class Sha1 {
public:
    void Update(const u8* data, size_t size) {
        length_ += size;
        if (used_ != 0) {
            const size_t take = std::min(size, sizeof(buffer_) - used_);
            std::memcpy(buffer_ + used_, data, take);
            used_ += take;
            data += take;
            size -= take;
            if (used_ < sizeof(buffer_)) return;
            Sha1Blocks(state_, buffer_, 1);
            used_ = 0;
        }
        if (size >= 64) {
            Sha1Blocks(state_, data, size / 64);
            data += size / 64 * 64;
            size %= 64;
        }
        std::memcpy(buffer_, data, size);
        used_ = size;
    }

    void Final(u8 out[20]) {
        const u64 bits = length_ * 8;
        u8 pad[64] = {0x80};
        Update(pad, (used_ < 56 ? 56 : 120) - used_);
        u8 length[8];
        for (int i = 0; i < 8; ++i) length[i] = static_cast<u8>(bits >> (56 - 8 * i));
        Update(length, sizeof(length));
        for (int i = 0; i < 5; ++i) {
            out[i * 4] = static_cast<u8>(state_[i] >> 24);
            out[i * 4 + 1] = static_cast<u8>(state_[i] >> 16);
            out[i * 4 + 2] = static_cast<u8>(state_[i] >> 8);
            out[i * 4 + 3] = static_cast<u8>(state_[i]);
        }
    }

    static void Of(const u8* data, size_t size, u8 out[20]) {
        Sha1 sha;
        sha.Update(data, size);
        sha.Final(out);
    }

private:
    u32 state_[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    u64 length_ = 0;
    u8 buffer_[64] = {};
    size_t used_ = 0;
};

std::string Hex(const u8* bytes, size_t size) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    for (size_t i = 0; i < size; ++i) {
        text += kDigits[bytes[i] >> 4];
        text += kDigits[bytes[i] & 15];
    }
    return text;
}

// --- the hash tree -----------------------------------------------------------------------------

// A block's hash area: H0 (one SHA-1 for each 1 KiB of its data), H1 (one for each block's H0 in its subgroup
// of 8), H2 (one for each subgroup's H1 in its group of 64), the padding between them zeros.
constexpr size_t kH0 = 0x000, kH1 = 0x280, kH2 = 0x340;
constexpr size_t kH0Size = 31 * 20, kTableSize = 8 * 20;
constexpr size_t kPiece = 0x400;
constexpr u64 kH3Size = 0x18000;
constexpr u64 kGroupBlocks = kBlocksPerGroup;

// What failed in a block, worst last.
enum Level : u8 { kOk, kData, kH1Bad, kH2Bad, kH3Bad, kZeros, kRead, kMissing, kOutside };

const char* LevelName(u8 level) {
    switch (level) {
        case kData: return "data";
        case kH1Bad: return "H1";
        case kH2Bad: return "H2";
        case kH3Bad: return "H3";
        case kZeros: return "zeros";
        case kRead: return "read";
        case kMissing: return "missing";
        case kOutside: return "outside";
        default: return "ok";
    }
}

// Block `block` of the partition: its data against its own hashes and the H3 table. kData sets `piece`, the
// 1 KiB whose hash differs.
u8 CheckBlock(const u8* hashes, const u8* data, u64 block, const u8* h3, u8& piece) {
    u8 sha[20];
    for (int i = 0; i < 31; ++i) {
        Sha1::Of(data + i * kPiece, kPiece, sha);
        if (std::memcmp(sha, hashes + kH0 + i * 20, 20) != 0) {
            piece = static_cast<u8>(i);
            return kData;
        }
    }
    Sha1::Of(hashes + kH0, kH0Size, sha);
    if (std::memcmp(sha, hashes + kH1 + (block % 8) * 20, 20) != 0) return kH1Bad;
    Sha1::Of(hashes + kH1, kTableSize, sha);
    if (std::memcmp(sha, hashes + kH2 + (block / 8 % 8) * 20, 20) != 0) return kH2Bad;
    Sha1::Of(hashes + kH2, kTableSize, sha);
    if (std::memcmp(sha, h3 + (block / kGroupBlocks) * 20, 20) != 0) return kH3Bad;
    return kOk;
}

// A group's hash areas made from its 64 blocks of data, as a disc is mastered (an RVZ keeps none).
void HashGroup(const u8* data, u8* hashes) {
    std::memset(hashes, 0, kGroupBlocks * kBlockHeader);
    for (u64 b = 0; b < kGroupBlocks; ++b) {
        for (int i = 0; i < 31; ++i) Sha1::Of(data + b * kBlockData + i * kPiece, kPiece, hashes + b * kBlockHeader + i * 20);
    }
    u8 h1[8][kTableSize], h2[kTableSize];
    for (int s = 0; s < 8; ++s) {
        for (int j = 0; j < 8; ++j) Sha1::Of(hashes + (s * 8 + j) * kBlockHeader + kH0, kH0Size, h1[s] + j * 20);
        Sha1::Of(h1[s], kTableSize, h2 + s * 20);
    }
    for (u64 b = 0; b < kGroupBlocks; ++b) {
        std::memcpy(hashes + b * kBlockHeader + kH1, h1[b / 8], kTableSize);
        std::memcpy(hashes + b * kBlockHeader + kH2, h2, kTableSize);
    }
}

bool AllZero(const u8* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (bytes[i] != 0) return false;
    }
    return true;
}

// One damaged block.
struct Fault {
    u64 block = 0;          // in the partition (0x7C00 bytes of data each)
    u8 level = kOk;
    u8 piece = 0;           // kData: which 1 KiB
    u64 image = ~u64{0};    // where it lies in the image file
    std::string message;    // kRead: the reader's words
    u64 data = ~u64{0};     // where in the partition's data, when known closer than the block
};

struct GroupOutcome {
    u64 checked = 0;
    std::vector<Fault> faults;
};

// What the workers share, read-only while they run.
struct Plan {
    const IsoImage* iso = nullptr;    // ISO or WBFS with hashes: the blocks as stored
    const WbfsImage* wbfs = nullptr;  // a WBFS: where its disc's offsets are in the file
    const RvzImage* rvz = nullptr;    // RVZ: the data, its hashes made again
    u64 blocks = 0;                   // the partition's
    std::vector<u8> used;             // for each block: holds data of a file
    std::vector<u8> h3;
    u64 presentBlocks = ~u64{0};      // a plain ISO cut short: the blocks its file still has
};

// A worker's buffers, kept from group to group.
struct Buffers {
    std::vector<u8> raw, data, hashes, chunk, stored;
    std::vector<u64> position;  // RVZ: each block's chunk in the file
    Scratch scratch;
};

u64 IsoPosition(const Plan& plan, u64 block, u8 level, u8 piece) {
    u64 offset = plan.iso->DataStart() + block * kBlockTotal;
    if (level == kData) offset += kBlockHeader + u64{piece} * kPiece;
    return plan.wbfs != nullptr ? plan.wbfs->FilePosition(offset) : offset;
}

// An ISO or WBFS group: each used block's stored hashes against its data and the H3 table.
GroupOutcome CheckStoredGroup(const Plan& plan, u64 group, Buffers& b) {
    GroupOutcome out;
    const u64 first = group * kGroupBlocks;
    const u64 count = std::min<u64>(kGroupBlocks, plan.blocks - first);
    const u64 present = plan.presentBlocks > first ? std::min(count, plan.presentBlocks - first) : 0;
    b.raw.resize(static_cast<size_t>(kGroupBlocks * kBlockTotal));
    b.data.resize(static_cast<size_t>(kBlockData));
    b.hashes.resize(static_cast<size_t>(kBlockHeader));
    const ReadAt& disc = plan.iso->Disc();
    const u64 start = plan.iso->DataStart() + first * kBlockTotal;
    // The group in one read; block by block when that fails, to find the blocks that can't be read.
    const bool whole = present != 0 && disc(start, b.raw.data(), static_cast<size_t>(present * kBlockTotal));
    for (u64 j = 0; j < count; ++j) {
        const u64 block = first + j;
        if (plan.used[block] == 0) continue;
        ++out.checked;
        if (j >= present) {
            out.faults.push_back({block, kMissing, 0, start + j * kBlockTotal, {}});
            continue;
        }
        u8* stored = b.raw.data() + j * kBlockTotal;
        if (!whole && !disc(start + j * kBlockTotal, stored, static_cast<size_t>(kBlockTotal))) {
            out.faults.push_back({block, kRead, 0, IsoPosition(plan, block, kRead, 0), kUnreadable});
            continue;
        }
        if (AllZero(stored, static_cast<size_t>(kBlockTotal))) {
            out.faults.push_back({block, kZeros, 0, IsoPosition(plan, block, kZeros, 0), {}});
            continue;
        }
        plan.iso->DecryptBlock(stored, b.hashes.data(), b.data.data());
        u8 piece = 0;
        const u8 level = CheckBlock(b.hashes.data(), b.data.data(), block, plan.h3.data(), piece);
        if (level != kOk) out.faults.push_back({block, level, piece, IsoPosition(plan, block, level, piece), {}});
    }
    return out;
}

// An RVZ group: its data decoded, its hashes made again with the file's exceptions applied, then checked as an
// ISO's. Blocks no exception touched match their own hashes by construction, so for them only the H3 entry is
// compared (once for the group).
GroupOutcome CheckRvzGroup(const Plan& plan, u64 group, Buffers& b) {
    GroupOutcome out;
    const u64 first = group * kGroupBlocks;
    const u64 count = std::min<u64>(kGroupBlocks, plan.blocks - first);
    b.data.assign(static_cast<size_t>(kGroupBlocks * kBlockData), 0);  // past the partition's end: zeros
    b.hashes.resize(static_cast<size_t>(kGroupBlocks * kBlockHeader));
    b.position.assign(static_cast<size_t>(kGroupBlocks), ~u64{0});
    struct Exception {
        u64 block;    // in the partition
        u32 offset;   // in its hash area
        const u8* hash;
    };
    std::vector<Exception> exceptions;
    std::vector<std::vector<u8>> keep;  // the lists' bytes, while their exceptions wait for the hashes
    const u64 groupStart = first * kBlockData, end = groupStart + count * kBlockData;
    u64 offset = groupStart;
    try {
        while (offset < end) {
            PieceInfo piece;
            if (!plan.rvz->Locate(offset, piece)) Fail(kDamaged);
            b.stored.resize(static_cast<size_t>(piece.fileSize));
            if (piece.fileSize != 0) plan.rvz->ReadStored(piece.fileOffset, b.stored.data(), b.stored.size());
            b.chunk.resize(plan.rvz->PieceCapacity());
            const u8* stored = piece.fileSize != 0 ? b.stored.data() : nullptr;
            plan.rvz->Decode(piece, stored, b.chunk.data(), b.scratch);
            const u64 to = std::min(end, piece.dataStart + piece.dataSize);
            if (to <= offset || offset < piece.dataStart) Fail(kDamaged);
            std::memcpy(b.data.data() + (offset - groupStart), b.chunk.data() + (offset - piece.dataStart),
                        static_cast<size_t>(to - offset));
            for (u64 j = (offset - groupStart) / kBlockData; j < count && first + j < (to + kBlockData - 1) / kBlockData; ++j) {
                b.position[static_cast<size_t>(j)] = piece.fileOffset;
            }
            size_t size = 0;
            const u8* lists = plan.rvz->ExceptionLists(piece, stored, b.scratch, size);
            if (lists != nullptr) {
                // A chunk of 2 MiB or more has a list for each 2 MiB, from that group's first block; a smaller
                // chunk has one, from its own first block.
                const bool big = piece.chunk >= kGroupData;
                const u64 index = big ? (groupStart - std::min(groupStart, piece.dataStart)) / kGroupData : 0;
                const u64 base = big ? first : piece.dataStart / kBlockData;
                if (index >= piece.lists) Fail(kDamaged);
                keep.emplace_back(lists, lists + size);
                const u8* list = keep.back().data();
                size_t pos = 0;
                for (u64 i = 0; i < index; ++i) pos += 2 + size_t{Be16(list + pos)} * 22;
                const u16 n = Be16(list + pos);
                pos += 2;
                for (u16 i = 0; i < n; ++i, pos += 22) {
                    const u16 at = Be16(list + pos);
                    if (at % kBlockHeader + 20 > kBlockHeader) Fail(kDamaged);
                    exceptions.push_back({base + at / kBlockHeader, static_cast<u32>(at % kBlockHeader), list + pos + 2});
                }
            }
            offset = to;
        }
    } catch (const Failure& failure) {
        // What can't be read is damaged; the blocks before it read, but without the rest of the group their
        // hashes can't be made.
        const u64 bad = (offset - groupStart) / kBlockData;
        for (u64 j = 0; j < count; ++j) {
            if (plan.used[first + j] == 0) continue;
            ++out.checked;
            if (j >= bad) out.faults.push_back({first + j, kRead, 0, failure.at, Describe(failure)});
        }
        return out;
    }
    HashGroup(b.data.data(), b.hashes.data());
    u8 sha[20];
    Sha1::Of(b.hashes.data() + kH2, kTableSize, sha);
    const bool groupMatches = std::memcmp(sha, plan.h3.data() + group * 20, 20) == 0;
    std::vector<u8> touched(static_cast<size_t>(kGroupBlocks), 0);
    for (const Exception& e : exceptions) {
        if (e.block < first || e.block >= first + kGroupBlocks) continue;  // another group's
        const u64 j = e.block - first;
        std::memcpy(b.hashes.data() + j * kBlockHeader + e.offset, e.hash, 20);
        touched[static_cast<size_t>(j)] = 1;
    }
    for (u64 j = 0; j < count; ++j) {
        const u64 block = first + j;
        if (plan.used[block] == 0) continue;
        ++out.checked;
        u8 piece = 0;
        const u8 level = touched[static_cast<size_t>(j)] != 0
                             ? CheckBlock(b.hashes.data() + j * kBlockHeader, b.data.data() + j * kBlockData, block,
                                          plan.h3.data(), piece)
                             : static_cast<u8>(groupMatches ? kOk : kH3Bad);
        if (level != kOk) out.faults.push_back({block, level, piece, b.position[static_cast<size_t>(j)], {}});
    }
    return out;
}

// The file holding partition data `offset`, else the first one in block `block`; null between files.
const DiscFile* FileAt(const std::vector<DiscFile>& sorted, u64 offset, u64 block) {
    auto it = std::upper_bound(sorted.begin(), sorted.end(), offset,
                               [](u64 value, const DiscFile& file) { return value < file.offset; });
    if (it != sorted.begin() && offset < std::prev(it)->offset + std::prev(it)->size) return &*std::prev(it);
    const u64 start = block * kBlockData, end = start + kBlockData;
    for (const DiscFile& file : sorted) {
        if (file.size != 0 && file.offset < end && file.offset + file.size > start) return &file;
    }
    return nullptr;
}

// RVZ and WBFS name their file's size in their header: a copy that stopped early is cut short.
bool CutShortContainer(const ReadAt& read, u64 imageSize, VerifyReport& report) {
    u8 head[0x48];
    if (imageSize == 0 || !read(0, head, sizeof(head))) return false;
    u64 size = 0;
    if (std::memcmp(head, "RVZ\x01", 4) == 0) {
        size = Be64(head + 0x2C);
        report.kind = "RVZ";
    } else if (std::memcmp(head, "WBFS", 4) == 0 && head[8] >= 9 && head[8] <= 16) {
        size = u64{Be32(head + 4)} << head[8];
        report.kind = "WBFS";
    }
    if (size <= imageSize) return false;
    report.status = VerifyReport::Status::CutShort;
    report.neededSize = size;
    report.level = "missing";
    return true;
}

class Verifier {
public:
    Verifier(const ReadAt& read, u64 imageSize, const VerifyProgress& progress)
        : read_(read), progress_(progress) {
        report_.imageSize = imageSize;
    }

    VerifyReport Run() {
        const auto start = std::chrono::steady_clock::now();
        try {
            if (!CutShortContainer(read_, report_.imageSize, report_) && Open()) Check();
        } catch (const Failure& failure) {
            Unreadable(failure);
        } catch (const std::exception& e) {
            report_.status = VerifyReport::Status::Unreadable;
            report_.message = e.what();
        }
        report_.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        return report_;
    }

private:
    void Unreadable(const Failure& failure) {
        report_.message = Describe(failure);
        // A plain ISO or an RVZ read at its own offsets: a read at or past the file's end is the file cut short.
        if (report_.imageSize != 0 && failure.at != ~u64{0} && failure.at >= report_.imageSize && !wbfs_) {
            report_.status = VerifyReport::Status::CutShort;
            report_.level = "missing";
            report_.neededSize = failure.at + 1;
        } else {
            report_.status = VerifyReport::Status::Unreadable;
        }
    }

    // The image, its game partition and files. False when nothing more can be checked.
    bool Open() {
        u8 magic[4];
        ReadExact(read_, 0, magic, sizeof(magic));
        wbfs_ = std::memcmp(magic, "WBFS", 4) == 0;
        image_ = OpenImage(read_, u64{2} << 20);
        u8 id[8];
        image_->ReadRaw(0, id, sizeof(id));
        report_.id.assign(reinterpret_cast<const char*>(id), 6);
        report_.revision = id[7];
        report_.list = OpenGamePartition(*image_);
        partition_ = FindGamePartition(*image_);
        image_->ReadRaw(partition_, header_, sizeof(header_));
        report_.kind = image_->Kind();
        for (const DiscFile& file : report_.list) {
            ++report_.files;
            report_.fileBytes += file.size;
        }
        sorted_ = report_.list;
        std::sort(sorted_.begin(), sorted_.end(), [](const DiscFile& a, const DiscFile& b) { return a.offset < b.offset; });
        if (std::memcmp(magic, "RVZ\x01", 4) == 0) {
            plan_.rvz = static_cast<const RvzImage*>(image_.get());
        } else if (wbfs_) {
            plan_.wbfs = static_cast<const WbfsImage*>(image_.get());
            plan_.iso = &plan_.wbfs->Iso();
        } else {
            plan_.iso = static_cast<const IsoImage*>(image_.get());
        }
        return true;
    }

    void Check() {
        plan_.blocks = (u64{Be32(header_ + 0x2BC)} << 2) / kBlockTotal;
        ReadTables();
        const bool hashes = !plan_.h3.empty() && plan_.blocks != 0 && (plan_.rvz != nullptr || plan_.iso->Hashed());
        if (!hashes) {
            ReadEveryFile();
            Conclude();
            return;
        }
        report_.hashed = true;
        plan_.used.assign(static_cast<size_t>(plan_.blocks), 0);
        u64 last = 0;
        bool any = false;
        for (const DiscFile& file : sorted_) {
            if (file.size == 0) continue;
            const u64 from = file.offset / kBlockData, to = (file.offset + file.size - 1) / kBlockData;
            if (to >= plan_.blocks) {
                // The file table puts the file past the partition's end: the partition's data is incomplete.
                Fault fault;
                fault.block = std::max(from, plan_.blocks);
                fault.level = kOutside;
                fault.data = std::max(file.offset, plan_.blocks * kBlockData);
                outside_.push_back(fault);
                ++report_.blocks;
            }
            for (u64 b = from; b <= to && b < plan_.blocks; ++b) plan_.used[static_cast<size_t>(b)] = 1;
            last = std::max(last, std::min(to, plan_.blocks - 1));
            any = true;
        }
        if (!any) {
            Conclude();
            return;
        }
        // A plain ISO shorter than its used blocks need: they are missing, not unreadable.
        if (plan_.rvz == nullptr && plan_.wbfs == nullptr && report_.imageSize != 0) {
            const u64 dataStart = plan_.iso->DataStart();
            report_.neededSize = dataStart + (last + 1) * kBlockTotal;
            if (report_.imageSize < report_.neededSize) {
                plan_.presentBlocks = report_.imageSize > dataStart ? (report_.imageSize - dataStart) / kBlockTotal : 0;
            }
        }
        std::vector<u64> groups;
        for (u64 g = 0; g * kGroupBlocks <= last; ++g) {
            const u64 from = g * kGroupBlocks, to = std::min(plan_.blocks, from + kGroupBlocks);
            for (u64 b = from; b < to; ++b) {
                if (plan_.used[static_cast<size_t>(b)] != 0) {
                    groups.push_back(g);
                    break;
                }
            }
        }
        RunGroups(groups);
        Conclude();
    }

    // The H3 table, and whether the TMD's content hash is its SHA-1 (one value for the partition's contents).
    void ReadTables() {
        try {
            std::vector<u8> h3(static_cast<size_t>(kH3Size));
            image_->ReadRaw(partition_ + (u64{Be32(header_ + 0x2B4)} << 2), h3.data(), h3.size());
            u8 sha[20];
            Sha1::Of(h3.data(), h3.size(), sha);
            report_.h3Sha1 = Hex(sha, sizeof(sha));
            plan_.h3 = std::move(h3);
            const u32 tmdSize = Be32(header_ + 0x2A4);
            if (tmdSize >= 0x208 && tmdSize <= 0x10000) {
                std::vector<u8> tmd(tmdSize);
                image_->ReadRaw(partition_ + (u64{Be32(header_ + 0x2A8)} << 2), tmd.data(), tmd.size());
                if (Be16(tmd.data() + 0x1DE) != 0) report_.tmd = std::memcmp(tmd.data() + 0x1F4, sha, 20) == 0 ? "ok" : "differs";
            }
        } catch (const Failure&) {
            // Without the table the files are read instead (below).
        }
    }

    void RunGroups(const std::vector<u64>& groups) {
        std::vector<GroupOutcome> outcomes(groups.size());
        u64 total = 0;
        for (u64 g : groups) total += std::min<u64>(kGroupBlocks, plan_.blocks - g * kGroupBlocks) * kBlockData;
        std::atomic<size_t> next{0};
        std::atomic<u64> done{0}, at{0};
        std::atomic<bool> stop{false};
        std::mutex mutex;
        std::condition_variable changed;
        unsigned running = 0;
        const unsigned threads = std::clamp<unsigned>(std::thread::hardware_concurrency(), 1, 4);
        std::vector<std::thread> workers;
        running = threads;
        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&] {
                Buffers buffers;
                while (!stop.load(std::memory_order_relaxed)) {
                    const size_t i = next.fetch_add(1);
                    if (i >= groups.size()) break;
                    const u64 g = groups[i];
                    outcomes[i] = plan_.rvz != nullptr ? CheckRvzGroup(plan_, g, buffers) : CheckStoredGroup(plan_, g, buffers);
                    done.fetch_add(std::min<u64>(kGroupBlocks, plan_.blocks - g * kGroupBlocks) * kBlockData);
                    u64 seen = at.load();
                    const u64 here = g * kGroupBlocks * kBlockData;
                    while (seen < here && !at.compare_exchange_weak(seen, here)) {
                    }
                }
                std::lock_guard lock(mutex);
                --running;
                changed.notify_all();
            });
        }
        while (true) {
            bool finished;
            {
                std::unique_lock lock(mutex);
                changed.wait_for(lock, std::chrono::milliseconds(250), [&] { return running == 0; });
                finished = running == 0;
            }
            if (progress_ && !stop.load()) {
                const u64 here = at.load();
                const DiscFile* file = FileAt(sorted_, here, here / kBlockData);
                if (!progress_(done.load(), total, file != nullptr ? file->path : std::string())) stop = true;
            }
            if (finished) break;
        }
        for (std::thread& worker : workers) worker.join();
        if (stop.load()) {
            report_.status = VerifyReport::Status::Cancelled;
            return;
        }
        for (GroupOutcome& outcome : outcomes) {
            report_.blocks += outcome.checked;
            for (Fault& fault : outcome.faults) faults_.push_back(std::move(fault));
        }
    }

    // Without hashes to check (NKit keeps none): every file is read whole, in disc order.
    void ReadEveryFile() {
        u64 total = 0, done = 0, reported = 0;
        for (const DiscFile& file : sorted_) total += file.size;
        std::vector<u8> buffer(1 << 20);
        for (const DiscFile& file : sorted_) {
            for (u64 pos = 0; pos < file.size;) {
                const size_t take = static_cast<size_t>(std::min<u64>(buffer.size(), file.size - pos));
                try {
                    image_->ReadData(file.offset + pos, buffer.data(), take);
                } catch (const Failure& failure) {
                    Fault fault;
                    fault.block = (file.offset + pos) / kBlockData;
                    // A read that would end past the file's end: the file is cut short there.
                    fault.level = report_.imageSize != 0 && failure.at != ~u64{0} && failure.at + take > report_.imageSize &&
                                          !wbfs_
                                      ? kMissing : kRead;
                    fault.image = failure.at;
                    fault.message = Describe(failure);
                    fault.data = file.offset + pos;
                    faults_.push_back(fault);
                    done += file.size - pos;
                    break;  // the rest of this file too; on to the next
                }
                pos += take;
                done += take;
                if (progress_ && done - reported >= (u64{16} << 20)) {
                    reported = done;
                    if (!progress_(done, total, file.path)) {
                        report_.status = VerifyReport::Status::Cancelled;
                        return;
                    }
                }
            }
        }
        report_.blocks = (report_.fileBytes + kBlockData - 1) / kBlockData;
    }

    void Conclude() {
        if (report_.status == VerifyReport::Status::Cancelled) return;
        for (Fault& fault : outside_) faults_.insert(faults_.begin(), fault);
        std::vector<const Fault*> damage;
        bool missing = false, dataOnly = true;
        for (const Fault& fault : faults_) {
            // An ISO's block whose data matches its own hashes but not the H3 table: the table (which the game
            // never reads) is out of date or damaged; the data is intact. An RVZ's hashes are made from its data,
            // so there an H3 mismatch is the data's.
            if (fault.level == kH3Bad && plan_.rvz == nullptr) {
                ++report_.h3Mismatches;
                continue;
            }
            damage.push_back(&fault);
            missing = missing || fault.level == kMissing;
            dataOnly = dataOnly && fault.level == kData;
            if (fault.level == kZeros) ++report_.zeroBlocks;
            if (fault.level == kRead || fault.level == kMissing || fault.level == kOutside) ++report_.readErrors;
        }
        report_.badBlocks = damage.size();
        if (damage.empty()) {
            report_.status = VerifyReport::Status::Intact;
            return;
        }
        const Fault& first = *damage.front();
        report_.level = LevelName(first.level);
        report_.imageOffset = first.image;
        report_.message = first.message;
        const u64 offset = first.data != ~u64{0} ? first.data
                           : first.block * kBlockData + (first.level == kData ? u64{first.piece} * kPiece : 0);
        if (const DiscFile* file = FileAt(sorted_, offset, first.block)) {
            report_.file = file->path;
            report_.fileOffset = offset > file->offset ? offset - file->offset : 0;
        }
        for (const Fault* fault : damage) {
            const DiscFile* file = FileAt(sorted_, fault->data != ~u64{0} ? fault->data : fault->block * kBlockData,
                                          fault->block);
            if (file == nullptr || report_.badFiles.size() >= 16) continue;
            if (std::find(report_.badFiles.begin(), report_.badFiles.end(), file->path) == report_.badFiles.end()) {
                report_.badFiles.push_back(file->path);
            }
        }
        if (missing) {
            report_.status = VerifyReport::Status::CutShort;
        } else if (dataOnly && report_.hashed && damage.size() >= 256 && damage.size() * 50 >= report_.blocks) {
            // Many blocks whose data differs from their hashes, and nothing else wrong (no zeros, no read
            // errors, the hash areas themselves consistent): a change written without new hashes. Damage
            // that wide would rarely leave every hash area whole.
            report_.status = VerifyReport::Status::ModifiedUnhashed;
        } else {
            report_.status = VerifyReport::Status::Damaged;
        }
    }

    const ReadAt& read_;
    const VerifyProgress& progress_;
    VerifyReport report_;
    std::unique_ptr<Image> image_;
    bool wbfs_ = false;
    u64 partition_ = 0;
    u8 header_[kPartitionHeaderSize] = {};
    std::vector<DiscFile> sorted_;
    Plan plan_;
    std::vector<Fault> faults_, outside_;
};

const char* StatusName(VerifyReport::Status status) {
    switch (status) {
        case VerifyReport::Status::Intact: return "intact";
        case VerifyReport::Status::Damaged: return "damaged";
        case VerifyReport::Status::CutShort: return "cut_short";
        case VerifyReport::Status::ModifiedUnhashed: return "modified_unhashed";
        case VerifyReport::Status::Unreadable: return "unreadable";
        case VerifyReport::Status::Cancelled: return "cancelled";
    }
    return "unreadable";
}

std::string OneLine(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

}  // namespace

VerifyReport Verify(const ReadAt& read, uint64_t imageSize, const VerifyProgress& progress) {
    return Verifier(read, imageSize, progress).Run();
}

std::string ReportText(const VerifyReport& r) {
    std::string out;
    const auto line = [&out](const std::string& key, const std::string& value) {
        out += key;
        out += ": ";
        out += OneLine(value);
        out += '\n';
    };
    const auto number = [&line](const std::string& key, uint64_t value) { line(key, std::to_string(value)); };
    line("status", StatusName(r.status));
    if (!r.id.empty()) {
        line("id", r.id);
        number("revision", static_cast<uint64_t>(r.revision));
    }
    if (!r.kind.empty()) line("kind", r.kind);
    line("hashes", r.hashed ? "checked" : "none");
    if (!r.h3Sha1.empty()) line("h3", r.h3Sha1);
    if (!r.tmd.empty()) line("tmd", r.tmd);
    number("files", r.files);
    number("file bytes", r.fileBytes);
    number("blocks", r.blocks);
    number("bad blocks", r.badBlocks);
    number("zero blocks", r.zeroBlocks);
    number("read errors", r.readErrors);
    number("h3 mismatches", r.h3Mismatches);
    if (!r.level.empty()) line("level", r.level);
    if (!r.file.empty()) {
        line("file", r.file);
        number("file offset", r.fileOffset);
    }
    if (r.imageOffset != ~uint64_t{0}) number("image offset", r.imageOffset);
    number("image size", r.imageSize);
    if (r.status == VerifyReport::Status::CutShort && r.neededSize != 0) number("needed size", r.neededSize);
    if (!r.badFiles.empty()) {
        std::string files;
        for (const std::string& file : r.badFiles) files += (files.empty() ? "" : ", ") + file;
        line("damaged files", files);
    }
    if (!r.message.empty()) line("message", r.message);
    char seconds[32];
    std::snprintf(seconds, sizeof(seconds), "%.1f", r.seconds);
    line("seconds", seconds);
    for (const DiscFile& file : r.list) number("size " + file.path, file.size);
    return out;
}

}  // namespace disc
