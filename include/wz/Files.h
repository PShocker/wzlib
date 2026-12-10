#pragma once

#include "File.h"
#include "Node.h"
#include <cstdint>
#include <flat_map>
#include <string>
#include <vector>

namespace wz {

class Files final {
public:
  Files(const std::string &root, const std::string &path);

  Node *find(const std::u16string &path);

  Node *find(const std::string &path);

private:
  std::flat_map<std::u16string, Files *> files;

  std::vector<File *> children;

  void parse_sub_wz(const std::string &root, const std::string &path);

  void parse_sub_node(const std::string &root, const std::string &path);

  // Last shard index of "<path>.ini" ("LastWzIndex|<n>"). -1 means the category
  // carries no .wz shards at all, which is how pack-backed categories
  // (Data/Packs/<Name>_00000.ms) are marked.
  int32_t parse_ini_num(const std::string &root, const std::string &path);
};
} // namespace wz