// Host test of the GX decode memos (aurora/lib/gx/decode_memo.hpp): which XF writes count as a change, how an array
// rebind is classified, when a kept source digest is handed back, and the previous-key memo's frame rule. With
// -DWITH_XXHASH it also times, on the host (x86), what the memos replace: an XXH3 over a texture against a memo
// lookup, and an XXH3 over a 176-byte bind-group key against a key compare. Build and run: tools/b-gx-decode-test/run.sh
#include "decode_memo.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef WITH_XXHASH
#define XXH_INLINE_ALL
#include "xxhash.h"
#endif

using namespace aurora::gx::decode_memo;

static int g_failures = 0;

static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failures;
}

struct Key {
  std::array<uint64_t, 22> words{};  // 176 bytes, the size of TextureBindGroupCacheKey
  bool operator==(const Key&) const = default;
};

int main() {
  // XF words: bits, not float equality.
  {
    float held[4] = {1.f, 0.f, -2.5f, NAN};
    float same[4];
    std::memcpy(same, held, sizeof(held));
    check(!store_words(held, same, 4), "storing the bits already held is no change (a NaN included)");
    float negZero[4];
    std::memcpy(negZero, held, sizeof(held));
    negZero[1] = -0.f;
    check(store_words(held, negZero, 4), "-0.0 over 0.0 is a change");
    check(std::signbit(held[1]), "and it is stored");
    float moved[4];
    std::memcpy(moved, held, sizeof(held));
    moved[3] = 3.f;
    check(store_words(held, moved, 4) && held[3] == 3.f, "a new value is a change and is stored");
    check(!store_words(held, moved, 3), "a shorter store over equal words is no change");
    float word = 1.f;
    check(!store_word(word, 1.f) && store_word(word, 2.f) && word == 2.f, "one word: same bits, then a new value");
  }

  // Array rebinds.
  {
    alignas(16) static uint8_t a[64], b[64];
    check(classify_array_rebind(a, 64, false, a, 64, false, 64) == ArrayRebind::Same, "same base, size, order: same");
    check(classify_array_rebind(a, 64, false, a, 32, false, 64) == ArrayRebind::Shrink, "shorter span at one base");
    check(classify_array_rebind(a, 32, false, a, 48, false, 64) == ArrayRebind::Shrink,
          "longer than the bound span but inside the cached upload: still kept");
    check(classify_array_rebind(a, 64, false, a, 80, false, 64) == ArrayRebind::Grow, "past the cached upload");
    check(classify_array_rebind(a, 64, false, a, 32, false, 0) == ArrayRebind::Grow, "nothing cached: grow");
    check(classify_array_rebind(a, 64, false, b, 64, false, 64) == ArrayRebind::NewBase, "another array");
    check(classify_array_rebind(a, 64, false, a, 64, true, 64) == ArrayRebind::NewOrder, "a new byte order");
    check(classify_array_rebind(a, 64, false, b, 32, true, 64) == ArrayRebind::NewOrder,
          "a new byte order wins over a new base");
  }

  // Source digests by write generation.
  {
    alignas(16) static uint8_t tex[4096], other[4096];
    SourceDigestMemo<64> memo;
    uint64_t digest = 0;
    check(!memo.find(tex, sizeof(tex), 7, digest), "empty memo: miss");
    memo.store(tex, sizeof(tex), 7, 0x1234);
    check(memo.find(tex, sizeof(tex), 7, digest) && digest == 0x1234, "same range, same generation: the digest");
    check(!memo.find(tex, sizeof(tex), 8, digest), "written since (another generation): miss");
    check(!memo.find(tex, 2048, 7, digest), "another size: miss");
    check(!memo.find(other, sizeof(other), 7, digest), "another address: miss");
    check(!memo.find(nullptr, 0, 0, digest), "a null range never hits");
    memo.store(tex, sizeof(tex), 8, 0x5678);
    check(memo.find(tex, sizeof(tex), 8, digest) && digest == 0x5678 && !memo.find(tex, sizeof(tex), 7, digest),
          "a newer digest replaces the older");
    memo.clear();
    check(!memo.find(tex, sizeof(tex), 8, digest), "cleared: miss");
    // Many ranges into a small table: each lookup gives back only its own digest or misses.
    SourceDigestMemo<16> small;
    static uint8_t pool[256 * 64];
    for (int i = 0; i < 256; ++i) small.store(pool + i * 64, 64, 1, 1000u + i);
    bool exact = true;
    int hits = 0;
    for (int i = 0; i < 256; ++i) {
      if (small.find(pool + i * 64, 64, 1, digest)) {
        ++hits;
        exact &= digest == 1000u + static_cast<uint64_t>(i);
      }
    }
    check(exact && hits > 0 && hits <= 16, "collisions only cost a miss, never another range's digest");
  }

  // The previous key's answer, for its frame only.
  {
    LastKeyMemo<Key, int> memo;
    Key k1{}, k2{};
    k2.words[21] = 1;
    check(memo.find(k1, 0) == nullptr, "empty: miss");
    memo.store(k1, 5, 42);
    check(memo.find(k1, 5) != nullptr && *memo.find(k1, 5) == 42, "same key, same frame: the answer");
    check(memo.find(k1, 6) == nullptr, "same key, next frame: miss");
    check(memo.find(k2, 5) == nullptr, "a key differing in its last byte: miss");
    memo.clear();
    check(memo.find(k1, 5) == nullptr, "cleared: miss");
  }

#ifdef WITH_XXHASH
  {
    using Clock = std::chrono::steady_clock;
    const auto ns_per = [](Clock::duration d, int n) {
      return std::chrono::duration<double, std::nano>(d).count() / n;
    };
    std::vector<uint8_t> texture(32 * 1024);
    for (size_t i = 0; i < texture.size(); ++i) texture[i] = static_cast<uint8_t>(i * 131u + 7u);
    // The barrier makes each pass read the bytes again (the compiler may not hoist the hash out of the loop).
    const auto barrier = [](const void* p) { asm volatile("" : : "r"(p) : "memory"); };
    uint64_t sink = 0;
    constexpr int kTex = 20000;
    auto t0 = Clock::now();
    for (int i = 0; i < kTex; ++i) {
      barrier(texture.data());
      sink += XXH3_64bits(texture.data(), texture.size());
    }
    auto t1 = Clock::now();
    SourceDigestMemo<512> memo;
    memo.store(texture.data(), texture.size(), 3, sink);
    uint64_t d = 0;
    for (int i = 0; i < kTex; ++i) {
      barrier(&memo);
      memo.find(texture.data(), texture.size(), 3, d);
      sink += d;
    }
    auto t2 = Clock::now();
    std::printf("bench (x86 host): XXH3 over a 32 KiB texture %.0f ns, memo lookup %.1f ns\n", ns_per(t1 - t0, kTex),
                ns_per(t2 - t1, kTex));

    Key key{};
    for (size_t i = 0; i < key.words.size(); ++i) key.words[i] = 0x9E3779B97F4A7C15ull * (i + 1);
    constexpr int kKey = 2000000;
    t0 = Clock::now();
    for (int i = 0; i < kKey; ++i) {
      barrier(&key);
      sink += XXH3_64bits(&key, sizeof(key));
    }
    t1 = Clock::now();
    LastKeyMemo<Key, uint64_t> last;
    key.words[0] = 0;
    last.store(key, 1, 9);
    for (int i = 0; i < kKey; ++i) {
      barrier(&key);
      barrier(&last);
      const uint64_t* hit = last.find(key, 1);
      sink += hit != nullptr ? *hit : 0;
    }
    t2 = Clock::now();
    std::printf("bench (x86 host): XXH3 over a 176-byte bind-group key %.1f ns, key compare %.1f ns\n",
                ns_per(t1 - t0, kKey), ns_per(t2 - t1, kKey));
    std::printf("(sink %llu)\n", static_cast<unsigned long long>(sink & 0xFF));
  }
#endif

  std::printf("%s: %d failure(s)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
  return g_failures == 0 ? 0 : 1;
}
