#pragma once
#include "Reader.h"
#include "Types.h"
#include "Wz.h"
#include <flat_map>
#include <string>
#include <vector>

namespace wz {

class Node;
class File;

typedef std::vector<Node *> WzList;
typedef std::flat_map<std::u16string, WzList> WzMap;

class Node {
public:
  Type type;
  Node *parent;
  WzMap children;
  Reader *reader;

  explicit Node();
  explicit Node(const Type &new_type);
  explicit Node(const Type &new_type, File *root_file);

  virtual ~Node() = default;

  Node *get_child(const std::u16string &name);

  Node *get_child(const std::string &name);

  Node *get_parent() const;

  WzMap *get_children();

  size_t children_count() const;

  void appendChild(const std::u16string &name, Node *node);

  WzMap::iterator begin();

  WzMap::iterator end();

  Node *find(const std::u16string &path);

  Node *find(const std::string &path);

  // Parses the content of an image node into |target|. Archive-backed images
  // (Directory) and .ms pack entries (MsImage) override this; a plain node
  // keeps it as a no-op so walking a tree never assumes a concrete image type.
  virtual bool parse_image(Node *target);

  // Deep copy of this subtree. The copy keeps pointing at the reader of the
  // source (canvas pixels stay where they were read from), so the source must
  // outlive it. Used to graft .ms pack properties onto the .wz tree.
  Node *clone_tree() const;

private:
  File *file;

  bool parse_property_list(Node *target, size_t offset);
  void parse_extended_prop(const std::u16string &name, Node *target,
                           const size_t &offset);
  WzCanvas parse_canvas_property();
  WzSound parse_sound_property();

  friend class Directory;
  friend class File;
};
} // namespace wz
