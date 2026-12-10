#pragma once

#include "Node.h"
#include "Reader.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wz {

class File;
class MsImage;

// Length of the per-entry key material stored in the entry table.
inline constexpr size_t kEntryKeySize = 16;

// Pack generation, decoded from the version tag stored in the header.
enum class MsVersion : uint8_t {
  Version2 = 2, // legacy, SNOW 2.0
  Version4 = 4, // current generation, ChaCha20
};

// Header of a .ms pack.
//
// Nothing here is stored at a fixed offset: the shard name decides where the
// pad ends, and the pad obfuscates both the salt and every key derived from it.
struct MsHeader {
  // Lower-cased shard name ("mob_00000.ms") the key schedule is bound to. It
  // can differ from the name on disk (see MsFile identity fallbacks).
  std::string file_name;

  // Salt recovered from the header. Data, not code: it changes per build.
  std::u16string salt;

  MsVersion version{MsVersion::Version4};

  // Header hash. Version 4 packs do not validate it; version 2 packs carry an
  // integrity check that was verified during parsing.
  int32_t hash{};

  int32_t entry_count{};

  size_t header_start{};
  size_t entry_start{};
  size_t data_start{};
};

// One entry of a pack: either a WZ image ("Mob/0100000.img") or a plain data
// blob such as "Mob/pack_ignore.txt".
struct MsEntry {
  std::u16string name;

  int32_t checksum{};
  int32_t flags{};
  int32_t start_block{}; // relative to MsHeader::data_start, in 1024-byte blocks
  int32_t size{};
  int32_t size_aligned{};
  int32_t unk1{};
  int32_t unk2{};
  int32_t unk3{};
  int32_t unk4{};

  std::array<uint8_t, kEntryKeySize> entry_key{};

  // Absolute offset of the payload in the pack.
  size_t offset{};
};

// Reader for MapleStory .ms shards (Data/Packs/<Category>_00000.ms).
//
// A shard is an encrypted archive of WZ images. Only the first 1024 bytes of
// each payload are encrypted (version 2 encrypts the whole payload twice); the
// remainder is plain. Images are decrypted and parsed on first access, so
// opening a 46 MB pack costs one header + entry-table read.
class MsFile final {
public:
  explicit MsFile(const char *path);
  ~MsFile();

  MsFile(const MsFile &) = delete;
  MsFile &operator=(const MsFile &) = delete;

  bool is_open() const;

  const MsHeader &get_header() const;
  const std::vector<MsEntry> &get_entries() const;

  // Root of the pack tree: a Directory holding one Image node per .img entry,
  // named after the entry path ("Mob/0100000.img"). Entries without an .img
  // suffix are only reachable through get_entries().
  Node *get_root() const;

  // Resolves "Mob/0100000.img/info/maxHP" (entry name first) and
  // "0100000.img/info/maxHP" (category dropped). Nodes stay valid for the
  // lifetime of this MsFile.
  Node *find(const std::u16string &path);
  Node *find(const std::string &path);

  // Decrypted payload of entry |index|: a standalone WZ image block for .img
  // entries, raw bytes for everything else. Empty when the entry cannot be
  // read (out of bounds metadata, truncated pack).
  std::vector<uint8_t> decrypt(size_t index);

private:
  bool parse(const std::string &path);

  bool try_identity(const std::string &name);
  bool read_header(const std::string &name, MsVersion version);
  bool read_entries();
  bool validate_entries() const;
  void build_tree();

  std::u16string file_name_with_salt() const;
  uint32_t salt_key_hash() const;

  File *image_file(size_t index);

  Reader reader;

  MsHeader header;

  std::vector<MsEntry> entries;

  Node *root{nullptr};

  // Payload holders, one per entry, created on first access.
  std::vector<std::unique_ptr<File>> images;

  friend class MsImage;
};

} // namespace wz
