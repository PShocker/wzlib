#pragma once

#include "File.h"
#include "Node.h"
#include <cstdint>
#include <flat_map>
#include <flat_set>
#include <string>
#include <vector>

namespace wz {

class MsFile;

class Files final {
public:
  Files(const std::string &root, const std::string &path);

  Node *find(const std::u16string &path);

  Node *find(const std::string &path);

private:
  std::flat_map<std::u16string, Files *> files;

  std::vector<File *> children;

  // Image shards of this category ("Data/Packs/<Name>_00000.ms", <Name>_00001.ms,
  // ...). New resources keep only the canvases in the .wz files and carry the
  // image properties (info, action frames, link, ...) in the pack, so a lookup
  // the .wz side cannot satisfy falls through to the shards. Opened on first
  // use; a category without packs leaves the list empty.
  std::vector<std::string> pack_paths;

  std::vector<MsFile *> packs;

  bool packs_checked{false};

  // Images whose properties were already grafted, so the merge runs once.
  std::flat_set<std::u16string> merged;

  void parse_sub_wz(const std::string &root, const std::string &path);

  void parse_sub_node(const std::string &root, const std::string &path);

  // Last shard index of "<path>.ini" ("LastWzIndex|<n>"). -1 means the category
  // carries no .wz shards at all, which is how pack-backed categories
  // (Data/Packs/<Name>_00000.ms) are marked.
  int32_t parse_ini_num(const std::string &root, const std::string &path);

  // Resolves |path| taking .wz, sub directories and the packs into account.
  // Returns nullptr instead of asserting, so nesting can fall through.
  Node *resolve(const std::u16string &path);

  // .wz side only: sub directories and shards.
  Node *find_wz(const std::u16string &path);

  // Whole path resolved from the packs (nullptr when none of them has it).
  Node *find_pack(const std::u16string &path);

  // Opens the packs of this category, once.
  const std::vector<MsFile *> &get_packs();

  // Grafts the pack image's properties onto the image resolved from .wz:
  // whatever the .wz side already has wins, everything else (info 等) is copied
  // over from the pack.
  void merge_pack(const std::u16string &path);
};
} // namespace wz
