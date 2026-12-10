#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace wz {

// SNOW 2.0 stream cipher, decryption direction only.
//
// Version 2 .ms packs encrypt their header, entry table and payloads with this
// cipher. Ported from MapleLib's Snow2CryptoTransform, including its signed
// key-byte handling, so pack output stays byte-compatible with the reference.
class Snow2 final {
public:
  static constexpr size_t KeySize = 16;
  static constexpr size_t KeystreamWords = 16;

  Snow2(const uint8_t *key, size_t key_size);

  // Decrypts |size| bytes of |data| in place. A trailing partial word consumes
  // a keystream word (the reference TransformInPlace contract), so the cipher
  // is instantiated fresh for every contiguous run instead of being resumed.
  void decrypt(uint8_t *data, size_t size);

private:
  void load_key(const uint8_t *key, size_t key_size);
  void refresh();

  uint32_t next_word();

  // state[0] is s0, state[15] is s15 (reference naming).
  std::array<uint32_t, 16> state{};
  uint32_t r1{};
  uint32_t r2{};
  std::array<uint32_t, KeystreamWords> keystream{};
  size_t index{};
};

} // namespace wz
