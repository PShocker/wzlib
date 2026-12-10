#pragma once
#include "SDL3/SDL_iostream.h"
#include <cstdint>
#include <string>
#include <vector>

namespace wz {
class Reader final {
public:
  explicit Reader(const char *file_path);

  // Backs the reader with an in-memory buffer. Used for the decrypted WZ
  // image blocks carried by .ms entries, which never live in a file.
  explicit Reader(std::vector<uint8_t> data);

  Reader(const Reader &) = delete;
  Reader &operator=(const Reader &) = delete;

  Reader(Reader &&other) noexcept;
  Reader &operator=(Reader &&other) noexcept;

  ~Reader();

  bool is_open() const;

  void skip(int64_t num);

  void set_position(int64_t num);
  int64_t get_position();

  void close();
  int64_t size();

  uint8_t read_u8();
  uint16_t read_u16();
  uint32_t read_u32();
  uint64_t read_u64();

  float read_f32();
  double read_d64();

  std::vector<uint8_t> read_bytes(uint64_t num);

  std::u16string read_string();
  std::u16string read_string(uint32_t num);

  int32_t read_compressed_int();
  int64_t read_compressed_long();
  std::u16string read_wz_string();
  std::u16string read_wz_string_from_offset(const size_t &offset);
  uint8_t read_wz_string_from_offset(const size_t &offset, std::u16string &out);
  std::u16string read_string_block(const size_t &offset);

  bool is_wz_image();

private:
  SDL_IOStream *stream{nullptr};

  // Owned backing storage for memory readers; SDL_IOFromConstMem keeps a
  // pointer into it, so it must outlive `stream`.
  std::vector<uint8_t> buffer;
};
} // namespace wz
