// Save-state format checks (runtime/src/hle/savestate/savestate_format.h), on a PC: the header and its
// refusals, the chunk table, the sparse RAM image (capture, check, restore, damage), the guest stack chain,
// the park comparison, the park-note table, and a whole file through zstd and XXH3 as savestate_core.cpp
// writes and reads it.
//   g++ -std=c++17 -O1 -DXXH_INLINE_ALL -Iruntime/src -I<third_party>/deps/xxhash -I<third_party>/deps/zstd/lib
//       runtime/tests/savestate_format_tests.cpp <zstd lib .c files> -o savestate_format_tests
// (tools/b-savestate-tests.sh does that in WSL with the main checkout's third_party.)
#include "hle/savestate/savestate_format.h"

#include <xxhash.h>
#include <zstd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace SaveStateFormat;

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const char* what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

bool Contains(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// --- header --------------------------------------------------------------------------------------
FileHeader MakeHeader(const Expect& e) {
    FileHeader h;
    std::memset(&h, 0, sizeof(h));
    std::memcpy(h.magic, e.magic.data(), 8);
    h.schema = kSchema;
    h.headerBytes = sizeof(FileHeader);
    CopyText(h.gameId, e.gameId);
    h.discRevision = e.discRevision;
    CopyText(h.buildId, e.buildId);
    CopyText(h.appVersion, "1.2.2-test");
    CopyText(h.patch, e.patch);
    h.discHash = e.discHash;
    h.layoutHash = e.layoutHash;
    return h;
}

Expect MakeExpect() {
    Expect e;
    e.magic = "B2HSTATE";
    e.gameId = "RBSJ08";
    e.discRevision = 0;
    e.patch = "id-full 1.4";
    e.discHash = 0x1122334455667788ull;
    e.layoutHash = 0x99AABBCCDDEEFF00ull;
    e.buildId = "0123456789abcdef0123456789abcdef01234567";
    return e;
}

void TestHeader() {
    CHECK(sizeof(FileHeader) == 512);
    const Expect e = MakeExpect();
    std::string why;
    FileHeader h = MakeHeader(e);
    CHECK(CheckHeader(h, e, why));
    CHECK(Text(h.gameId) == "RBSJ08");

    struct Case {
        void (*spoil)(FileHeader&, Expect&);
        const char* reason;
    };
    const Case cases[] = {
        {[](FileHeader& f, Expect&) { std::memcpy(f.magic, "SB3UST01", 8); }, "not a save state of this game"},
        {[](FileHeader& f, Expect&) { f.schema = 1; }, "state format 1"},
        {[](FileHeader& f, Expect&) { CopyText(f.gameId, "S3HJ08"); }, "another game (S3HJ08)"},
        {[](FileHeader& f, Expect&) { f.discRevision = 1; }, "another version of the game"},
        {[](FileHeader& f, Expect&) { CopyText(f.patch, "none"); }, "belongs to patch \"none\""},
        {[](FileHeader& f, Expect&) { f.discHash ^= 1; }, "other game files"},
        {[](FileHeader& f, Expect&) { f.layoutHash ^= 1; }, "another version of the app (state layout)"},
        {[](FileHeader& f, Expect&) { CopyText(f.buildId, "ffff"); }, "another build of the app (1.2.2-test)"},
        {[](FileHeader&, Expect& x) { x.magic = "SHORT"; }, "not a save state of this game"},
    };
    for (const Case& c : cases) {
        FileHeader f = MakeHeader(e);
        Expect x = e;
        c.spoil(f, x);
        why.clear();
        const bool ok = CheckHeader(f, x, why);
        CHECK(!ok);
        CHECK(Contains(why, c.reason));
        if (!Contains(why, c.reason)) std::printf("   reason was: %s\n", why.c_str());
    }
    // BASARA_STATE_ANY_BUILD: only the build may differ.
    FileHeader other = MakeHeader(e);
    CopyText(other.buildId, "ffff");
    Expect any = e;
    any.anyBuild = true;
    why.clear();
    CHECK(CheckHeader(other, any, why));
    other.layoutHash ^= 2;
    CHECK(!CheckHeader(other, any, why));

    // Long text is cut, never overflows, and reads back without a terminator past the field.
    FileHeader t{};
    CopyText(t.scene, std::string(40, 'x'));
    CHECK(Text(t.scene).size() == sizeof(t.scene) - 1);
}

// --- chunks --------------------------------------------------------------------------------------
void TestChunks() {
    std::vector<uint8_t> payload;
    std::vector<uint8_t> body = {1, 2, 3};
    PutChunk(payload, Fourcc("AAAA"), body);
    const size_t at = BeginChunk(payload, Fourcc("BBBB"));
    for (int i = 0; i < 10; ++i) payload.push_back(static_cast<uint8_t>(i));
    EndChunk(payload, at);
    body.clear();
    PutChunk(payload, Fourcc("EMPT"), body);

    std::vector<std::pair<uint32_t, size_t>> seen;
    std::string why;
    const bool ok = ForEachChunk(
        payload.data(), payload.size(),
        [&](uint32_t fourcc, const uint8_t* p, size_t n) {
            seen.emplace_back(fourcc, n);
            if (fourcc == Fourcc("BBBB")) return p[9] == 9;
            return true;
        },
        why);
    CHECK(ok);
    CHECK(seen.size() == 3);
    CHECK(seen.size() == 3 && seen[0].first == Fourcc("AAAA") && seen[0].second == 3);
    CHECK(seen.size() == 3 && seen[1].first == Fourcc("BBBB") && seen[1].second == 10);
    CHECK(seen.size() == 3 && seen[2].second == 0);

    // Cut anywhere inside: the table is damaged (or a chunk is cut short).
    int refused = 0;
    for (size_t cut = 1; cut < payload.size(); ++cut) {
        why.clear();
        if (!ForEachChunk(payload.data(), payload.size() - cut, [](uint32_t, const uint8_t*, size_t) { return true; }, why)) {
            ++refused;
            CHECK(Contains(why, "damaged"));
        }
    }
    // Every cut but the two that drop whole chunks (EMPT, then BBBB as well) leaves a damaged table.
    CHECK(refused == static_cast<int>(payload.size()) - 1 - 2);
    // A chunk the reader refuses stops the walk with its reason.
    why.clear();
    CHECK(!ForEachChunk(
        payload.data(), payload.size(),
        [&](uint32_t fourcc, const uint8_t*, size_t) {
            if (fourcc == Fourcc("BBBB")) {
                why = "refused BBBB";
                return false;
            }
            return true;
        },
        why));
    CHECK(why == "refused BBBB");
}

// --- RAM -----------------------------------------------------------------------------------------
struct Ram {
    std::vector<uint8_t> mem1, mem2, odd, lc;
    std::vector<RamRegion> regions() {
        return {{0x80000000u, static_cast<uint32_t>(mem1.size()), mem1.data()},
                {0x90000000u, static_cast<uint32_t>(mem2.size()), mem2.data()},
                {0x81800000u, static_cast<uint32_t>(odd.size()), odd.data()},
                {0xE0000000u, static_cast<uint32_t>(lc.size()), lc.data()}};
    }
};

void Fill(Ram& r, uint32_t seed) {
    std::mt19937 rng(seed);
    r.mem1.assign(24u * kBlock, 0);
    r.mem2.assign(40u * kBlock, 0);
    r.odd.assign(3u * kBlock + 100u, 0);  // a last block shorter than the rest
    r.lc.assign(0x4000u, 0);
    // Sparse: a few blocks hold data, one byte at a block's end, the odd region's tail.
    for (int i = 0; i < 2000; ++i) r.mem1[rng() % r.mem1.size()] = static_cast<uint8_t>(rng() | 1);
    for (uint32_t b = 3; b < 40; b += 7) r.mem2[b * kBlock + kBlock - 1] = 0x5A;
    r.odd[r.odd.size() - 1] = 0x77;
    for (size_t i = 0; i < r.lc.size(); i += 3) r.lc[i] = static_cast<uint8_t>(i);
}

void TestRam() {
    Ram a;
    Fill(a, 1);
    std::vector<uint8_t> chunk;
    size_t nonZero = 0;
    CaptureRam(chunk, a.regions(), nonZero);
    CHECK(nonZero > 0);
    CHECK(chunk.size() < a.mem1.size() + a.mem2.size());  // zero blocks left out
    std::string why;
    CHECK(CheckRam(chunk.data(), chunk.size(), a.regions(), why));

    // Another session's RAM (other contents, same layout) comes back byte for byte, zero blocks zeroed.
    Ram b;
    Fill(b, 2);
    for (auto* v : {&b.mem1, &b.mem2, &b.odd, &b.lc}) {
        for (size_t i = 0; i < v->size(); i += 4096) (*v)[i] ^= 0xFF;
    }
    std::vector<std::pair<uint32_t, uint32_t>> notified;
    RestoreRam(chunk.data(), chunk.size(), b.regions(), [&](uint32_t base, uint32_t size) { notified.emplace_back(base, size); });
    CHECK(b.mem1 == a.mem1);
    CHECK(b.mem2 == a.mem2);
    CHECK(b.odd == a.odd);
    CHECK(b.lc == a.lc);
    CHECK(notified.size() == 4);

    // Damage: cut short, a trailing byte, a region this process lacks, a region of another size.
    why.clear();
    CHECK(!CheckRam(chunk.data(), chunk.size() - 1, a.regions(), why) && Contains(why, "damaged"));
    std::vector<uint8_t> longer = chunk;
    longer.push_back(0);
    why.clear();
    CHECK(!CheckRam(longer.data(), longer.size(), a.regions(), why) && Contains(why, "damaged"));
    auto fewer = a.regions();
    fewer.pop_back();
    why.clear();
    CHECK(!CheckRam(chunk.data(), chunk.size(), fewer, why) && Contains(why, "layout differs"));
    auto resized = a.regions();
    resized[1].size -= kBlock;
    why.clear();
    CHECK(!CheckRam(chunk.data(), chunk.size(), resized, why) && Contains(why, "layout differs"));
    std::vector<uint8_t> badBlock = chunk;
    const uint32_t zero = 0;
    std::memcpy(badBlock.data() + 4 + 8, &zero, 4);  // the first region's block size
    why.clear();
    CHECK(!CheckRam(badBlock.data(), badBlock.size(), a.regions(), why));

    // All zero: only the bitmaps are kept.
    Ram z;
    Fill(z, 3);
    for (auto* v : {&z.mem1, &z.mem2, &z.odd, &z.lc}) std::fill(v->begin(), v->end(), 0);
    std::vector<uint8_t> empty;
    CaptureRam(empty, z.regions(), nonZero);
    CHECK(nonZero == 0);
    CHECK(empty.size() < 256);
    CHECK(AllZero(z.mem1.data(), z.mem1.size()));
    z.mem1[z.mem1.size() - 1] = 1;
    CHECK(!AllZero(z.mem1.data(), z.mem1.size()));
    CHECK(!AllZero(z.mem1.data() + z.mem1.size() - 3, 3));  // a tail shorter than 64 bytes
}

// --- guest stack chain ---------------------------------------------------------------------------
void TestChain() {
    std::map<uint32_t, uint32_t> words;
    const auto rd = [&words](uint32_t a) {
        const auto it = words.find(a);
        return it == words.end() ? 0xDEADDEADu : it->second;
    };
    // sp 0x80D00000 -> 0x80D00040 -> 0x80D00100 -> 0 (the chain's end).
    words[0x80D00000u] = 0x80D00040u;
    words[0x80D00044u] = 0x80123456u;
    words[0x80D00040u] = 0x80D00100u;
    words[0x80D00104u] = 0x80222222u;
    words[0x80D00100u] = 0;
    const uint64_t h1 = ChainHash(0x80D00000u, rd);
    CHECK(h1 == ChainHash(0x80D00000u, rd));
    words[0x80D00104u] = 0x80222226u;  // another caller further up
    CHECK(h1 != ChainHash(0x80D00000u, rd));
    words[0x80D00104u] = 0x80222222u;
    words[0x80D00100u] = 0x80D00080u;  // a back pointer below the frame: the walk stops there
    CHECK(h1 == ChainHash(0x80D00000u, rd));
    CHECK(ChainHash(0x80E00000u, rd) == 1469598103934665603ull);  // unmapped: the empty chain
}

// --- parks ---------------------------------------------------------------------------------------
void TestParks() {
    std::vector<ParkId> a(3);
    for (uint32_t i = 0; i < 3; ++i) {
        a[i].thread = 0x80574530u + i * 0x340u;
        a[i].kind = 1;
        a[i].lr = 0x80151420u;
        a[i].sp = 0x80600000u + i * 0x1000u;
        a[i].arg = a[i].thread - 0x18u + 0x330u;
        a[i].irq = 1;
        a[i].chain = 0x1234u + i;
    }
    std::string why;
    CHECK(SameParks(a, a, why));
    std::vector<ParkId> fewer(a.begin(), a.end() - 1);
    why.clear();
    CHECK(!SameParks(fewer, a, why) && Contains(why, "2 threads parked here, the state has 3"));
    const auto differs = [&](void (*spoil)(ParkId&)) {
        std::vector<ParkId> b = a;
        spoil(b[1]);
        std::string w;
        return !SameParks(b, a, w) && Contains(w, "thread ");
    };
    CHECK(differs([](ParkId& p) { p.thread += 4; }));
    CHECK(differs([](ParkId& p) { p.kind = 3; }));
    CHECK(differs([](ParkId& p) { p.lr += 4; }));
    CHECK(differs([](ParkId& p) { p.sp += 16; }));
    CHECK(differs([](ParkId& p) { p.arg += 8; }));
    CHECK(differs([](ParkId& p) { p.r4 = 0x80001234u; }));
    CHECK(differs([](ParkId& p) { p.irq = 0; }));
    CHECK(differs([](ParkId& p) { p.chain ^= 1; }));
}

// --- park notes ----------------------------------------------------------------------------------
void TestNotes() {
    static WaitNotes notes;  // 512 slots: a few KB, not for the stack
    CHECK(notes.Find(0x80001000u, false) == nullptr);
    WaitNote* n = notes.Find(0x80001000u, true);
    CHECK(n != nullptr && n->thread == 0x80001000u);
    n->lr = 0x8040732Cu;
    CHECK(notes.Find(0x80001000u, false) == n);
    CHECK(notes.Find(0x80001000u, true) == n && n->lr == 0x8040732Cu);
    // Threads 0x340 apart (the task slots) and a crowd that overflows a neighbourhood: every live thread
    // still gets a note, and a lookup never hands back another thread's.
    int found = 0;
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t t = 0x80574530u + i * 0x340u;
        WaitNote* w = notes.Find(t, true);
        w->arg = t;
    }
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t t = 0x80574530u + i * 0x340u;
        const WaitNote* w = notes.Find(t, false);
        if (w != nullptr) {
            CHECK(w->thread == t && w->arg == t);
            ++found;
        }
    }
    CHECK(found >= 60);
    for (uint32_t i = 0; i < 40; ++i) {
        const uint32_t t = 0x90000000u + i * 0x20u * 512u;  // all to one home slot
        CHECK(notes.Find(t, true)->thread == t);
    }
}

// --- a whole file --------------------------------------------------------------------------------
void TestFile() {
    Ram a;
    Fill(a, 7);
    std::vector<uint8_t> payload;
    size_t nonZero = 0;
    const size_t at = BeginChunk(payload, Fourcc("RAM "));
    CaptureRam(payload, a.regions(), nonZero);
    EndChunk(payload, at);
    std::vector<uint8_t> cpu(64, 0xAB);
    PutChunk(payload, Fourcc("CPU "), cpu);

    const Expect e = MakeExpect();
    FileHeader h = MakeHeader(e);
    h.rawSize = payload.size();
    h.rawHash = XXH3_64bits(payload.data(), payload.size());
    h.level = 1;
    std::vector<uint8_t> file(sizeof(FileHeader) + ZSTD_compressBound(payload.size()));
    const size_t comp = ZSTD_compress(file.data() + sizeof(FileHeader), file.size() - sizeof(FileHeader), payload.data(),
                                      payload.size(), 1);
    CHECK(!ZSTD_isError(comp));
    h.compSize = comp;
    std::memcpy(file.data(), &h, sizeof(h));
    file.resize(sizeof(FileHeader) + comp);
    std::printf("file: %zu bytes raw, %zu compressed (zstd 1)\n", payload.size(), comp);

    // Read back as PostLoad does.
    FileHeader r;
    std::memcpy(&r, file.data(), sizeof(r));
    std::string why;
    CHECK(CheckHeader(r, e, why));
    std::vector<uint8_t> back(static_cast<size_t>(r.rawSize));
    const size_t got = ZSTD_decompress(back.data(), back.size(), file.data() + sizeof(FileHeader), static_cast<size_t>(r.compSize));
    CHECK(!ZSTD_isError(got) && got == r.rawSize);
    CHECK(XXH3_64bits(back.data(), back.size()) == r.rawHash);
    Ram b;
    Fill(b, 8);
    bool ramOk = false, cpuOk = false;
    CHECK(ForEachChunk(
        back.data(), back.size(),
        [&](uint32_t fourcc, const uint8_t* p, size_t n) {
            if (fourcc == Fourcc("RAM ")) {
                std::string w;
                ramOk = CheckRam(p, n, b.regions(), w);
                if (ramOk) RestoreRam(p, n, b.regions(), [](uint32_t, uint32_t) {});
                return ramOk;
            }
            if (fourcc == Fourcc("CPU ")) cpuOk = n == 64 && p[63] == 0xAB;
            return true;
        },
        why));
    CHECK(ramOk && cpuOk);
    CHECK(b.mem1 == a.mem1 && b.mem2 == a.mem2 && b.odd == a.odd && b.lc == a.lc);

    // A flipped byte in the compressed frame: zstd or the hash notices.
    std::vector<uint8_t> bad = file;
    bad[sizeof(FileHeader) + comp / 2] ^= 0x10;
    std::vector<uint8_t> out(static_cast<size_t>(r.rawSize));
    const size_t g2 = ZSTD_decompress(out.data(), out.size(), bad.data() + sizeof(FileHeader), comp);
    CHECK(ZSTD_isError(g2) || g2 != r.rawSize || XXH3_64bits(out.data(), out.size()) != r.rawHash);
}

} // namespace

int main() {
    TestHeader();
    TestChunks();
    TestRam();
    TestChain();
    TestParks();
    TestNotes();
    TestFile();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
