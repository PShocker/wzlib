#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace wz {

// ChaCha20 stream cipher, as used by version 4 .ms packs.
//
// The block framing mirrors the client: a partially consumed 64-byte block is
// finished before the next block is generated, and the block counter can be
// reset by the caller (the .ms entry table relies on it).
class ChaCha20 final {
public:
  static constexpr size_t KeySize = 32;
  static constexpr size_t NonceSize = 12;
  static constexpr size_t BlockSize = 64;

  ChaCha20(const uint8_t *key, const uint8_t *nonce, uint32_t counter);

  // XORs |data| with the keystream, in place.
  void transform(uint8_t *data, size_t size);

  // Clears the block counter (state[12]).
  void reset_counter();

private:
  void generate();

  std::array<uint32_t, 16> state{};
  std::array<uint8_t, BlockSize> block{};
  size_t used{BlockSize};
};

} // namespace wz
