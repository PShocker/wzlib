#include "MsFile.h"
#include "ChaCha20.h"
#include "File.h"
#include "Node.h"
#include "Snow2.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::array<uint8_t, 32> kChaCha20KeyObscure = {
    0x7B, 0x2F, 0x35, 0x48, 0x43, 0x95, 0x02, 0xB9, 0xAE, 0x91, 0xA6,
    0xE1, 0xD8, 0xD6, 0x24, 0xB4, 0x33, 0x10, 0x1D, 0x3D, 0xC1, 0xBB,
    0xC6, 0xF4, 0xA5, 0xFE, 0xB3, 0x69, 0x6B, 0x56, 0xE4, 0x75};

constexpr size_t kSnowKeySize = 16;
constexpr size_t kChaCha20KeySize = 32;
constexpr size_t kNonceSize = 12;
constexpr size_t kPageSize = 1024;
constexpr size_t kPageMask = kPageSize - 1;
constexpr int32_t kRandByteMod = 312;
constexpr int32_t kRandByteOffset = 30;
constexpr int32_t kHeaderPadMod = 212;
constexpr int32_t kHeaderPadOffsetVersion2 = 33;
constexpr int32_t kHeaderPadOffsetVersion4 = 64;
constexpr size_t kDoubleEncryptedBytes = 1024;
constexpr size_t kMaxEntryCount = 100000;
constexpr size_t kMaxEntryNameLength = 1048576;
constexpr uint32_t kInitialKeyHash = 0x811C9DC5;
constexpr uint32_t kKeyHashMultiplier = 0x1000193;
constexpr uint8_t kVersion2Tag = static_cast<uint8_t>(wz::MsVersion::Version2);
constexpr uint8_t kVersion4Tag = static_cast<uint8_t>(wz::MsVersion::Version4);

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

// Version 4 packs store the pad bytes halved (arithmetic shift of a signed
// byte) and derive every header value from them.
uint8_t shift_half(uint8_t value) {
  return static_cast<uint8_t>(static_cast<int32_t>(static_cast<int8_t>(value)) >>
                              1);
}

size_t align_page(size_t pos) { return (pos + kPageMask) & ~kPageMask; }

int32_t sum_name_chars(const std::string &name) {
  int32_t sum = 0;
  for (const auto ch : name)
    sum += static_cast<uint8_t>(ch);
  return sum;
}

int32_t sum_u16_words(const std::vector<uint8_t> &bytes) {
  int32_t sum = 0;
  for (size_t i = 0; i + 1 < bytes.size(); i += 2)
    sum += static_cast<int32_t>(static_cast<uint16_t>(bytes[i] | (bytes[i + 1] << 8)));
  return sum;
}

std::string to_lower(std::string value) {
  for (auto &ch : value) {
    if (ch >= 'A' && ch <= 'Z')
      ch = static_cast<char>(ch - 'A' + 'a');
  }
  return value;
}

std::string base_name_lower(const std::string &path) {
  const auto slash = path.find_last_of("/\\");
  return to_lower(slash == std::string::npos ? path : path.substr(slash + 1));
}

// "Mob_00000.ms" <-> "Mob_00001.ms": shards are occasionally byte copies of
// their neighbour and keep that neighbour's key schedule.
std::string flip_index_digit(std::string name) {
  if (name.size() < 5)
    return name;

  const auto index = name.size() - 4;
  if (name.compare(index, 4, ".ms") != 0)
    return name;

  const auto digit = name[index];
  if (digit < '0' || digit > '9')
    return name;

  const auto flipped = static_cast<char>(digit ^ 1);
  if (flipped < '0' || flipped > '9')
    return name;

  name[index] = flipped;
  return name;
}

std::vector<std::string> sibling_names(const std::string &path,
                                       const std::string &primary,
                                       const std::string &mate) {
  std::vector<std::string> names;

  std::error_code ec;
  const auto directory = std::filesystem::path(path).parent_path();
  if (directory.empty())
    return names;

  for (const auto &entry : std::filesystem::directory_iterator(directory, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file(ec) || ec)
      continue;

    const auto name = to_lower(entry.path().filename().string());
    if (name.size() < 4 || name.compare(name.size() - 3, 3, ".ms") != 0)
      continue;
    if (name == primary || name == mate)
      continue;

    names.push_back(name);
  }

  std::sort(names.begin(), names.end());
  return names;
}

std::u16string join_name_salt(const std::string &name,
                              const std::u16string &salt) {
  std::u16string result{name.begin(), name.end()};
  result += salt;
  return result;
}

// Header / table key. Version 2 uses 16 bytes and no obfuscation, version 4
// uses 32 bytes XOR-ed with kChaCha20KeyObscure.
template <size_t N>
std::array<uint8_t, N> derive_pack_key(const std::u16string &fns,
                                       bool entry_key, bool obscure) {
  std::array<uint8_t, N> key{};
  const auto length = fns.size();
  if (length == 0)
    return key;

  for (size_t i = 0; i < N; ++i) {
    uint32_t value;
    if (!entry_key)
      value = fns[i % length] + static_cast<uint32_t>(i);
    else
      value = static_cast<uint32_t>(i) +
              (static_cast<uint32_t>(i % 3) + 2) * fns[length - 1 - i % length];

    const auto byte = static_cast<uint8_t>(value);
    key[i] = obscure ? static_cast<uint8_t>(byte ^ kChaCha20KeyObscure[i])
                     : byte;
  }
  return key;
}

// Per-payload key: mixes the salt hash, the entry name and the entry key.
template <size_t N>
std::array<uint8_t, N> derive_payload_key(const wz::MsEntry &entry,
                                          uint32_t salt_hash, bool obscure) {
  std::array<uint8_t, N> key{};
  if (entry.name.empty() || entry.entry_key.empty())
    return key;

  std::array<char, 12> digits{};
  const auto text = std::to_chars(digits.data(), digits.data() + digits.size(),
                                  salt_hash);
  const auto digit_count = static_cast<size_t>(text.ptr - digits.data());
  if (digit_count == 0)
    return key;

  const auto name_length = entry.name.size();
  for (size_t i = 0; i < N; ++i) {
    const auto digit = static_cast<uint32_t>(digits[i % digit_count] - '0');
    const auto next_digit =
        static_cast<uint32_t>(digits[(i + 1) % digit_count] - '0');
    const auto entry_digit =
        static_cast<uint32_t>(digits[(i + 2) % digit_count] - '0');
    const auto entry_index =
        (entry_digit + i) % entry.entry_key.size();

    const uint32_t value =
        static_cast<uint32_t>(i) +
        entry.name[i % name_length] *
            ((digit % 2) + entry.entry_key[entry_index] +
             static_cast<uint32_t>((next_digit + i) % 5));

    const auto byte = static_cast<uint8_t>(value);
    key[i] = obscure ? static_cast<uint8_t>(byte ^ kChaCha20KeyObscure[i])
                     : byte;
  }
  return key;
}

// Version 4 nonce/counter for a payload, scrambled from the salt hash.
struct PayloadCipher {
  std::array<uint8_t, kChaCha20KeySize> key{};
  std::array<uint8_t, kNonceSize> nonce{};
  uint32_t counter{};
};

PayloadCipher derive_payload_cipher(const wz::MsEntry &entry,
                                    uint32_t salt_hash) {
  PayloadCipher cipher;
  cipher.key = derive_payload_key<kChaCha20KeySize>(entry, salt_hash, true);

  std::array<uint8_t, 12> data{};
  const uint32_t hash2 = salt_hash >> 1;
  const uint32_t hash3 = hash2 ^ 0x6C;
  store_u32(data.data(), salt_hash);
  store_u32(data.data() + 4, hash2);
  store_u32(data.data() + 8, hash3);

  for (int i = 0, a = 0, b = 0, c = 90, d = 0; i < 12; ++i) {
    data[i] ^= static_cast<uint8_t>(d + 11 * (i / 11) + (c ^ (i >> 2)) +
                                    (a ^ b));
    --d;
    a += 8;
    b += 17;
    c += 43;
  }

  std::copy_n(data.begin(), 8, cipher.nonce.begin() + 4);
  cipher.counter = load_u32(data.data() + 8);
  return cipher;
}

bool ends_with(const std::u16string &value, const std::u16string &suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) ==
             0;
}

// Transfers the parsed property tree of a payload image onto the container node
// Node::find creates. Children keep pointing at the payload File (which owns
// the reader) and are re-parented so relative UOL lookups still resolve.
void adopt_tree(wz::Node *source, wz::Node *target) {
  auto *children = source->get_children();
  for (auto &&[name, list] : *children) {
    for (auto *child : list) {
      child->parent = target;
      target->children[name].push_back(child);
    }
  }
  children->clear();
}

} // namespace

// Image node of a pack entry: holds the entry index and materializes the image
// on the first lookup.
class wz::MsImage final : public wz::Node {
public:
  MsImage(wz::MsFile *file, size_t index)
      : wz::Node(wz::Type::Image), file(file), index(index) {}

  bool parse_image(wz::Node *target) override;

private:
  wz::MsFile *file;
  size_t index;
};

bool wz::MsImage::parse_image(wz::Node *target) {
  wz::File *payload = file->image_file(index);
  if (payload == nullptr)
    return false;

  adopt_tree(payload->get_root(), target);
  return true;
}

wz::MsFile::MsFile(const char *path) : reader(path) {
  parse(path == nullptr ? std::string{} : std::string{path});
}

wz::MsFile::~MsFile() { delete root; }

bool wz::MsFile::is_open() const { return reader.is_open() && root != nullptr; }

const wz::MsHeader &wz::MsFile::get_header() const { return header; }

const std::vector<wz::MsEntry> &wz::MsFile::get_entries() const {
  return entries;
}

wz::Node *wz::MsFile::get_root() const { return root; }

std::u16string wz::MsFile::file_name_with_salt() const {
  return join_name_salt(header.file_name, header.salt);
}

uint32_t wz::MsFile::salt_key_hash() const {
  uint32_t hash = kInitialKeyHash;
  for (const auto ch : header.salt)
    hash = (hash ^ ch) * kKeyHashMultiplier;
  return hash;
}

bool wz::MsFile::parse(const std::string &path) {
  if (!reader.is_open())
    return false;

  const auto name = base_name_lower(path);
  if (try_identity(name)) {
    build_tree();
    return true;
  }

  // Shards in the wild include byte copies of a predecessor whose header, keys
  // and layout parameters bind to the source name, occasionally across
  // categories. Retry with the index-flipped neighbour, then with every sibling
  // pack of the same folder.
  const auto mate = flip_index_digit(name);
  if (mate != name && try_identity(mate)) {
    build_tree();
    return true;
  }

  for (const auto &sibling : sibling_names(path, name, mate)) {
    if (try_identity(sibling)) {
      build_tree();
      return true;
    }
  }

  return false;
}

bool wz::MsFile::try_identity(const std::string &name) {
  entries.clear();
  for (const auto version : {MsVersion::Version4, MsVersion::Version2}) {
    if (!read_header(name, version))
      continue;
    if (!read_entries())
      continue;
    if (!validate_entries())
      continue;
    return true;
  }
  return false;
}

bool wz::MsFile::read_header(const std::string &name, MsVersion version) {
  const auto file_size = static_cast<size_t>(reader.size());
  const auto char_sum = sum_name_chars(name);
  const auto rand_count =
      static_cast<size_t>(char_sum % kRandByteMod + kRandByteOffset);
  if (file_size < rand_count + 1)
    return false;

  reader.set_position(0);
  auto rand_bytes = reader.read_bytes(rand_count);
  if (rand_bytes.size() != rand_count)
    return false;

  MsHeader parsed;
  parsed.file_name = name;
  parsed.version = version;

  std::vector<uint8_t> salt_bytes;
  size_t salt_len = 0;

  if (version == MsVersion::Version4) {
    // The pad is stored halved; the version tag and the salt length are XOR-ed
    // with its first byte.
    for (auto &byte : rand_bytes)
      byte = shift_half(byte);

    if ((reader.read_u8() ^ rand_bytes[0]) != kVersion4Tag)
      return false;

    const auto hashed_salt_len = static_cast<int32_t>(reader.read_u32());
    salt_len = static_cast<uint8_t>(static_cast<uint8_t>(hashed_salt_len) ^
                                    rand_bytes[0]);
    if (salt_len == 0 || salt_len > rand_bytes.size())
      return false;

    salt_bytes = reader.read_bytes(salt_len * 2);
    if (salt_bytes.size() != salt_len * 2)
      return false;

    std::u16string salt;
    salt.reserve(salt_len);
    for (size_t i = 0; i < salt_len; ++i) {
      const auto value = static_cast<int32_t>(rand_bytes[i] ^ salt_bytes[i * 2]);
      salt.push_back(static_cast<char16_t>(((value | 0x4B) << 1) - value - 75));
    }
    parsed.salt = std::move(salt);

    parsed.header_start = static_cast<size_t>(reader.get_position());

    auto head = reader.read_bytes(8);
    if (head.size() != 8)
      return false;

    const auto key = derive_pack_key<kChaCha20KeySize>(
        join_name_salt(name, parsed.salt), false, true);
    const std::array<uint8_t, kNonceSize> nonce{};
    ChaCha20 cipher(key.data(), nonce.data(), 0);
    cipher.transform(head.data(), head.size());

    parsed.hash = static_cast<int32_t>(load_u32(head.data()));
    parsed.entry_count = static_cast<int32_t>(load_u32(head.data() + 4));
    if (parsed.entry_count < 0 ||
        static_cast<size_t>(parsed.entry_count) > kMaxEntryCount)
      return false;

    const auto pad_amount = static_cast<size_t>((char_sum * 3) % kHeaderPadMod +
                                                kHeaderPadOffsetVersion4);
    parsed.entry_start = parsed.header_start + 8 + pad_amount;
    if (parsed.entry_start > file_size)
      return false;
  } else {
    const auto hashed_salt_len = static_cast<int32_t>(reader.read_u32());
    salt_len = static_cast<uint8_t>(static_cast<uint8_t>(hashed_salt_len) ^
                                    rand_bytes[0]);
    if (salt_len == 0 || salt_len > rand_bytes.size())
      return false;

    salt_bytes = reader.read_bytes(salt_len * 2);
    if (salt_bytes.size() != salt_len * 2)
      return false;

    std::u16string salt;
    salt.reserve(salt_len);
    for (size_t i = 0; i < salt_len; ++i)
      salt.push_back(static_cast<char16_t>(rand_bytes[i] ^ salt_bytes[i * 2]));
    parsed.salt = std::move(salt);

    parsed.header_start = static_cast<size_t>(reader.get_position());

    auto head = reader.read_bytes(12);
    if (head.size() != 12)
      return false;

    const auto key = derive_pack_key<kSnowKeySize>(
        join_name_salt(name, parsed.salt), false, false);
    Snow2 cipher(key.data(), key.size());
    cipher.decrypt(head.data(), head.size());

    parsed.hash = static_cast<int32_t>(load_u32(head.data()));
    if (head[4] != kVersion2Tag)
      return false;
    parsed.entry_count = static_cast<int32_t>(load_u32(head.data() + 5));
    if (parsed.entry_count < 0 ||
        static_cast<size_t>(parsed.entry_count) > kMaxEntryCount)
      return false;

    // Version 2 headers carry an integrity check over the salt words.
    const auto expected = static_cast<int64_t>(hashed_salt_len) + head[4] +
                          parsed.entry_count + sum_u16_words(salt_bytes);
    if (static_cast<int64_t>(parsed.hash) != expected)
      return false;

    const auto pad_amount = static_cast<size_t>((char_sum * 3) % kHeaderPadMod +
                                                kHeaderPadOffsetVersion2);
    parsed.entry_start = parsed.header_start + 9 + pad_amount;
    if (parsed.entry_start > file_size)
      return false;
  }

  header = std::move(parsed);
  return true;
}

bool wz::MsFile::read_entries() {
  const auto file_size = static_cast<size_t>(reader.size());
  const auto entry_count = static_cast<size_t>(header.entry_count);
  if (entry_count == 0 || entry_count > kMaxEntryCount)
    return false;
  if (header.entry_start >= file_size)
    return false;

  // Smallest possible record (name length + fixed fields + entry key); a table
  // claiming more records than the shard can hold is rejected before allocating.
  const size_t minimum_record =
      header.version == MsVersion::Version4 ? 56 : 48;
  const auto available_bytes = file_size - header.entry_start;
  if (entry_count > available_bytes / minimum_record)
    return false;

  std::vector<MsEntry> parsed;
  parsed.reserve(entry_count);

  if (header.version == MsVersion::Version4) {
    const auto key = derive_pack_key<kChaCha20KeySize>(file_name_with_salt(),
                                                       true, true);
    const std::array<uint8_t, kNonceSize> nonce{};
    reader.set_position(static_cast<int64_t>(header.entry_start));

    ChaCha20 cipher(key.data(), nonce.data(), 0);
    std::array<uint8_t, ChaCha20::BlockSize> block{};
    size_t valid = 0;
    size_t offset = 0;

    auto available = [&]() {
      const auto remaining =
          static_cast<int64_t>(file_size) - reader.get_position();
      return static_cast<size_t>(std::max<int64_t>(remaining, 0)) +
             (valid - offset);
    };

    auto read_stream = [&](uint8_t *dst, size_t count) {
      while (count > 0) {
        if (offset >= valid) {
          const auto remaining = static_cast<int64_t>(file_size) -
                                 reader.get_position();
          const auto block_length = static_cast<size_t>(
              std::min<int64_t>(ChaCha20::BlockSize,
                                std::max<int64_t>(remaining, 0)));
          if (block_length == 0)
            return false;

          auto chunk = reader.read_bytes(block_length);
          if (chunk.size() != block_length)
            return false;

          std::copy(chunk.begin(), chunk.end(), block.begin());
          cipher.transform(block.data(), block_length);
          valid = block_length;
          offset = 0;
        }

        const auto take = std::min(count, valid - offset);
        std::copy_n(block.begin() + offset, take, dst);
        dst += take;
        count -= take;
        offset += take;
      }

      // The reference reader clears the block counter whenever a read ends on a
      // 64-byte block boundary; the table stream desynchronizes without it.
      if (offset >= ChaCha20::BlockSize)
        cipher.reset_counter();
      return true;
    };

    auto read_i32 = [&](int32_t &out) {
      std::array<uint8_t, 4> raw{};
      if (!read_stream(raw.data(), raw.size()))
        return false;
      out = static_cast<int32_t>(load_u32(raw.data()));
      return true;
    };

    for (size_t i = 0; i < entry_count; ++i) {
      int32_t name_length = 0;
      if (!read_i32(name_length))
        return false;
      if (name_length <= 0 ||
          static_cast<size_t>(name_length) > kMaxEntryNameLength)
        return false;
      if (static_cast<size_t>(name_length) * 2 > available())
        return false;

      std::vector<uint8_t> raw(static_cast<size_t>(name_length) * 2);
      if (!read_stream(raw.data(), raw.size()))
        return false;

      MsEntry entry;
      entry.name.resize(static_cast<size_t>(name_length));
      for (size_t c = 0; c < entry.name.size(); ++c)
        entry.name[c] =
            static_cast<char16_t>(raw[c * 2] | (raw[c * 2 + 1] << 8));

      if (!read_i32(entry.checksum) || !read_i32(entry.flags) ||
          !read_i32(entry.start_block) || !read_i32(entry.size) ||
          !read_i32(entry.size_aligned) || !read_i32(entry.unk1) ||
          !read_i32(entry.unk2))
        return false;
      if (!read_stream(entry.entry_key.data(), entry.entry_key.size()))
        return false;
      if (!read_i32(entry.unk3) || !read_i32(entry.unk4))
        return false;

      parsed.push_back(std::move(entry));
    }

    // The data area starts at the next page after the last record; the bytes
    // the reader buffered past it are not part of the table.
    const auto table_end =
        reader.get_position() - static_cast<int64_t>(valid - offset);
    const auto data_start =
        align_page(static_cast<size_t>(std::max<int64_t>(table_end, 0)));
    if (data_start > file_size)
      return false;

    header.data_start = data_start;
    for (auto &entry : parsed) {
      if (entry.start_block < 0)
        return false;
      entry.offset =
          data_start + static_cast<size_t>(entry.start_block) * kPageSize;
    }
  } else {
    const auto key =
        derive_pack_key<kSnowKeySize>(file_name_with_salt(), true, false);
    Snow2 cipher(key.data(), key.size());
    reader.set_position(static_cast<int64_t>(header.entry_start));

    std::array<uint8_t, 4092> buffer{};
    size_t valid = 0;
    size_t offset = 0;

    auto available = [&]() {
      const auto remaining =
          static_cast<int64_t>(file_size) - reader.get_position();
      return static_cast<size_t>(std::max<int64_t>(remaining, 0)) +
             (valid - offset);
    };

    // SNOW 2.0 has no block framing, so the stream is decrypted in whole words:
    // refills stay 4-byte aligned and every read keeps that alignment.
    auto read_stream = [&](uint8_t *dst, size_t count) {
      while (count > 0) {
        if (offset >= valid) {
          const auto remaining = static_cast<int64_t>(file_size) -
                                 reader.get_position();
          if (remaining < 4)
            return false;

          const auto want =
              static_cast<size_t>(
                  std::min<int64_t>(static_cast<int64_t>(buffer.size()),
                                    remaining)) &
              ~static_cast<size_t>(3);
          if (want == 0)
            return false;

          auto chunk = reader.read_bytes(want);
          if (chunk.size() != want)
            return false;

          std::copy(chunk.begin(), chunk.end(), buffer.begin());
          cipher.decrypt(buffer.data(), want);
          valid = want;
          offset = 0;
        }

        const auto take = std::min(count, valid - offset);
        std::copy_n(buffer.begin() + offset, take, dst);
        dst += take;
        count -= take;
        offset += take;
      }
      return true;
    };

    auto read_i32 = [&](int32_t &out) {
      std::array<uint8_t, 4> raw{};
      if (!read_stream(raw.data(), raw.size()))
        return false;
      out = static_cast<int32_t>(load_u32(raw.data()));
      return true;
    };

    for (size_t i = 0; i < entry_count; ++i) {
      int32_t name_length = 0;
      if (!read_i32(name_length))
        return false;
      if (name_length <= 0 ||
          static_cast<size_t>(name_length) > kMaxEntryNameLength)
        return false;
      if (static_cast<size_t>(name_length) * 2 > available())
        return false;

      std::vector<uint8_t> raw(static_cast<size_t>(name_length) * 2);
      if (!read_stream(raw.data(), raw.size()))
        return false;

      MsEntry entry;
      entry.name.resize(static_cast<size_t>(name_length));
      for (size_t c = 0; c < entry.name.size(); ++c)
        entry.name[c] =
            static_cast<char16_t>(raw[c * 2] | (raw[c * 2 + 1] << 8));

      if (!read_i32(entry.checksum) || !read_i32(entry.flags) ||
          !read_i32(entry.start_block) || !read_i32(entry.size) ||
          !read_i32(entry.size_aligned) || !read_i32(entry.unk1) ||
          !read_i32(entry.unk2))
        return false;
      if (!read_stream(entry.entry_key.data(), entry.entry_key.size()))
        return false;

      parsed.push_back(std::move(entry));
    }

    const auto table_end =
        reader.get_position() - static_cast<int64_t>(valid - offset);
    const auto data_start =
        align_page(static_cast<size_t>(std::max<int64_t>(table_end, 0)));
    if (data_start > file_size)
      return false;

    header.data_start = data_start;
    for (auto &entry : parsed) {
      if (entry.start_block < 0)
        return false;
      entry.offset =
          data_start + static_cast<size_t>(entry.start_block) * kPageSize;
    }
  }

  entries = std::move(parsed);
  header.entry_count = static_cast<int32_t>(entries.size());
  return true;
}

bool wz::MsFile::validate_entries() const {
  if (entries.empty())
    return false;

  // A wrong key schedule decodes the table into noise; entry names are the one
  // field with a known shape, so they double as the identity check.
  for (const auto &entry : entries) {
    if (entry.name.empty())
      return false;
    if (entry.name.find(u'.') == std::u16string::npos)
      return false;
    for (const auto ch : entry.name) {
      if (ch < 0x20 || ch > 0x7E)
        return false;
    }
    if (entry.start_block < 0 || entry.size < 0 ||
        entry.size_aligned < entry.size)
      return false;
  }
  return true;
}

void wz::MsFile::build_tree() {
  root = new Node(Type::Directory);
  images.clear();
  images.resize(entries.size());

  for (size_t i = 0; i < entries.size(); ++i) {
    const auto &entry = entries[i];
    if (!ends_with(entry.name, u".img"))
      continue;

    auto *parent = root;
    size_t start = 0;
    while (true) {
      const auto slash = entry.name.find(u'/', start);
      if (slash == std::u16string::npos)
        break;

      const auto segment = entry.name.substr(start, slash - start);
      if (!segment.empty()) {
        auto *child = parent->get_child(segment);
        if (child == nullptr || child->type != Type::Directory) {
          child = new Node(Type::Directory);
          parent->appendChild(segment, child);
        }
        parent = child;
      }
      start = slash + 1;
    }

    const auto name = entry.name.substr(start);
    if (name.empty())
      continue;

    parent->appendChild(name, new MsImage(this, i));
  }
}

wz::Node *wz::MsFile::find(const std::u16string &path) {
  if (root == nullptr)
    return nullptr;

  if (auto *node = root->find(path))
    return node;

  // Entries are keyed by "Category/Name.img". Also accept a path that starts
  // with the image name alone and route it through the entry it belongs to.
  const auto slash = path.find(u'/');
  const auto head = slash == std::u16string::npos ? path : path.substr(0, slash);
  const auto rest = slash == std::u16string::npos ? std::u16string{}
                                                 : path.substr(slash);
  if (head.empty())
    return nullptr;

  for (const auto &entry : entries) {
    if (entry.name.size() < head.size())
      continue;
    if (entry.name.compare(entry.name.size() - head.size(), head.size(),
                           head) != 0)
      continue;
    // The head must be a whole segment, not a suffix of one.
    if (entry.name.size() != head.size() &&
        entry.name[entry.name.size() - head.size() - 1] != u'/')
      continue;

    if (auto *node = root->find(entry.name + rest))
      return node;
  }

  return nullptr;
}

wz::Node *wz::MsFile::find(const std::string &path) {
  return find(std::u16string{path.begin(), path.end()});
}

std::vector<uint8_t> wz::MsFile::decrypt(size_t index) {
  if (index >= entries.size())
    return {};

  const auto &entry = entries[index];
  if (entry.size <= 0)
    return {};

  const auto file_size = static_cast<size_t>(reader.size());
  if (entry.offset >= file_size)
    return {};
  if (static_cast<size_t>(entry.size) > file_size - entry.offset)
    return {};

  reader.set_position(static_cast<int64_t>(entry.offset));
  auto data = reader.read_bytes(static_cast<uint64_t>(entry.size));
  if (data.size() != static_cast<size_t>(entry.size))
    return {};

  const auto head = std::min(data.size(), kDoubleEncryptedBytes);

  if (header.version == MsVersion::Version4) {
    const auto cipher = derive_payload_cipher(entry, salt_key_hash());
    ChaCha20 chacha(cipher.key.data(), cipher.nonce.data(), cipher.counter);
    chacha.transform(data.data(), head);
  } else {
    // Version 2 encrypts the whole payload once and the head a second time, so
    // decryption runs in the opposite order.
    const auto key = derive_payload_key<kSnowKeySize>(entry, salt_key_hash(),
                                                      false);
    Snow2 snow(key.data(), key.size());
    snow.decrypt(data.data(), data.size());

    if (head > 0) {
      Snow2 again(key.data(), key.size());
      again.decrypt(data.data(), head);
    }
  }

  return data;
}

wz::File *wz::MsFile::image_file(size_t index) {
  if (index >= entries.size() || index >= images.size())
    return nullptr;

  auto &slot = images[index];
  if (!slot) {
    auto data = decrypt(index);
    if (data.empty())
      return nullptr;
    slot = std::make_unique<File>(std::move(data));
  }
  return slot.get();
}
