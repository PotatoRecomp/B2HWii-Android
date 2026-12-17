#pragma once

// Basara: small helpers for the GX decode hot path (command_processor.cpp, gx.cpp), kept free of renderer state so a
// host test (tools/b-gx-decode-test) runs them without a GPU. Each one skips work whose result is already known: a
// register write that stores the bits already there, a digest of bytes nothing has written since it was taken, a
// lookup whose key equals the previous one. aurora10/lib/gx/decode_memo.hpp is a copy and must stay identical.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace aurora::gx::decode_memo {

// Stores `count` 32-bit words over `dst` and says whether any bit changed. Compared as bits, not as floats: -0.0
// against 0.0 or a NaN's payload is a change, as it would be in the uniform block built from them.
inline bool store_words(void* dst, const void* src, size_t count) noexcept {
  if (std::memcmp(dst, src, count * 4) == 0) {
    return false;
  }
  std::memcpy(dst, src, count * 4);
  return true;
}

// Stores one 32-bit value (a float or a packed word) and says whether its bits changed.
template <typename T>
inline bool store_word(T& dst, const T& value) noexcept {
  static_assert(sizeof(T) == 4);
  if (std::memcmp(&dst, &value, 4) == 0) {
    return false;
  }
  dst = value;
  return true;
}

// What a GX_LOAD_AURORA_ARRAYBASE does to one attribute's array, given what was bound and what the upload that is
// still cached covers (command_processor.cpp handle_aurora).
enum class ArrayRebind : uint8_t {
  Same,        // nothing changed
  Shrink,      // same base and byte order, a span no longer than the cached upload covers
  Grow,        // same base and byte order, a span past the cached upload (or nothing cached)
  NewBase,     // another array, same byte order
  NewOrder,    // the byte order changed (the pipeline reads it)
};

inline ArrayRebind classify_array_rebind(const void* oldData, uint32_t oldSize, bool oldLe, const void* newData,
                                         uint32_t newSize, bool newLe, uint32_t cachedBytes) noexcept {
  if (oldData == newData && oldSize == newSize && oldLe == newLe) {
    return ArrayRebind::Same;
  }
  if (oldLe != newLe) {
    return ArrayRebind::NewOrder;
  }
  if (oldData != newData) {
    return ArrayRebind::NewBase;
  }
  return newSize <= cachedBytes ? ArrayRebind::Shrink : ArrayRebind::Grow;
}

// Digests of guest byte ranges by the write generation they were taken at (gfx/common.hpp guest_write_generation).
// The texture caches already skip a digest when a source's generation still matches the one stored beside it
// (gx.cpp validate_static_texture_source_entry); this keeps the last digest of each range so that a cache miss over
// the same unwritten bytes (a palette texture whose palette object moved, an entry rebuilt after a sweep) reads its
// digest back instead of hashing the texture again. The caller never stores or looks up an untracked generation.
// Direct-mapped: a collision only costs a digest.
template <size_t N>
class SourceDigestMemo {
  static_assert((N & (N - 1)) == 0, "a power of two");

public:
  bool find(const void* data, size_t size, uint64_t generation, uint64_t& digest) const noexcept {
    const Slot& slot = m_slots[index(data, size)];
    if (slot.data != data || slot.size != size || slot.generation != generation || data == nullptr) {
      return false;
    }
    digest = slot.digest;
    return true;
  }
  void store(const void* data, size_t size, uint64_t generation, uint64_t digest) noexcept {
    m_slots[index(data, size)] = Slot{data, size, generation, digest};
  }
  void clear() noexcept { m_slots.fill(Slot{}); }

private:
  struct Slot {
    const void* data = nullptr;
    size_t size = 0;
    uint64_t generation = 0;
    uint64_t digest = 0;
  };
  static size_t index(const void* data, size_t size) noexcept {
    const uint64_t key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(data)) ^ (static_cast<uint64_t>(size) << 40);
    return static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 40) & (N - 1);
  }
  std::array<Slot, N> m_slots{};
};

// The answer for the previous key, while the frame it was given in lasts: consecutive draws mostly sample the same
// textures, and an equal key gets the answer the hashed table behind it would give for that frame.
template <typename Key, typename Value>
class LastKeyMemo {
public:
  const Value* find(const Key& key, uint32_t frame) const noexcept {
    return m_valid && m_frame == frame && m_key == key ? &m_value : nullptr;
  }
  void store(const Key& key, uint32_t frame, const Value& value) noexcept {
    m_valid = true;
    m_frame = frame;
    m_key = key;
    m_value = value;
  }
  void clear() noexcept { m_valid = false; }

private:
  bool m_valid = false;
  uint32_t m_frame = 0;
  Key m_key{};
  Value m_value{};
};

} // namespace aurora::gx::decode_memo
