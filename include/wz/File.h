#pragma once

#include "Node.h"
#include "Reader.h"
#include <cstdint>
#include <string>
#include <vector>

namespace wz {

static const uint32_t OffsetKey = 0x581C3F6D;

static const uint32_t HeaderMagic = 0x31474B50;

class File final {
public:
  File(const char *path);

  // Backs a File with a standalone WZ image block instead of a PKG1 archive.
  // This is what .ms pack entries decrypt to: the block is parsed eagerly, so
  // the tree hangs off get_root() right away.
  explicit File(std::vector<uint8_t> image_data);

  ~File();

  Node *get_root() const;

private:
  Reader reader;

  Description desc{};

  Node *root;

  bool parse();

  bool parse_directories(Node *node);

  bool parse_image_block();

  uint32_t get_wz_offset();

  friend class Node;
};
} // namespace wz
