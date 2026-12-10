#include "ChaCha20.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace {

constexpr uint32_t rotate_left(uint32_t value, int bits) {
  return (value << bits) | (value >> (32 - bits));
}

inline void quarter_round(uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d) {
  a += b;
  d = rotate_left(d ^ a, 16);

  c += d;
  b = rotate_left(b ^ c, 12);

  a += b;
  d = rotate_left(d ^ a, 8);

  c += d;
  b = rotate_left(b ^ c, 7);
}

uint32_t load_u32(const uint8_t *data) {
  return static_cast<uint32_t>(data[0]) |
         (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) |
         (static_cast<uint32_t>(data[3]) << 24);
}

void store_u32(uint8_t *data, uint32_t value) {
  data[0] = static_cast<uint8_t>(value);
  data[1] = static_cast<uint8_t>(value >> 8);
  data[2] = static_cast<uint8_t>(value >> 16);
  data[3] = static_cast<uint8_t>(value >> 24);
}

} // namespace

wz::ChaCha20::ChaCha20(const uint8_t *key, const uint8_t *nonce,
                       uint32_t counter) {
  state[0] = 0x61707865;
  state[1] = 0x3320646E;
  state[2] = 0x79622D32;
  state[3] = 0x6B206574;

  for (size_t i = 0; i < 8; ++i)
    state[4 + i] = load_u32(key + i * 4);

  state[12] = counter;
  state[13] = load_u32(nonce);
  state[14] = load_u32(nonce + 4);
  state[15] = load_u32(nonce + 8);
}

void wz::ChaCha20::generate() {
  auto x = state;

  for (int i = 0; i < 10; ++i) {
    quarter_round(x[0], x[4], x[8], x[12]);
    quarter_round(x[1], x[5], x[9], x[13]);
    quarter_round(x[2], x[6], x[10], x[14]);
    quarter_round(x[3], x[7], x[11], x[15]);

    quarter_round(x[0], x[5], x[10], x[15]);
    quarter_round(x[1], x[6], x[11], x[12]);
    quarter_round(x[2], x[7], x[8], x[13]);
    quarter_round(x[3], x[4], x[9], x[14]);
  }

  for (size_t i = 0; i < 16; ++i)
    store_u32(block.data() + i * 4, x[i] + state[i]);

  ++state[12];
  if (state[12] == 0)
    ++state[13];

  used = 0;
}

void wz::ChaCha20::transform(uint8_t *data, size_t size) {
  while (true) {
    if (used < BlockSize) {
      const auto count = std::min(size, BlockSize - used);
      for (size_t i = 0; i < count; ++i)
        data[i] ^= block[used + i];

      used += count;
      data += count;
      size -= count;
    }

    if (size == 0)
      return;

    if (size >= BlockSize) {
      generate();
      for (size_t i = 0; i < BlockSize; ++i)
        data[i] ^= block[i];

      used = BlockSize;
      data += BlockSize;
      size -= BlockSize;
      continue;
    }

    generate();
    for (size_t i = 0; i < size; ++i)
      data[i] ^= block[i];

    used = size;
    return;
  }
}

void wz::ChaCha20::reset_counter() { state[12] = 0; }
