#include "Files.h"
#include "File.h"
#include "MsFile.h"
#include "Node.h"
#include <algorithm>
#include <cassert>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <ranges>
#include <string>
#include <system_error>
#include <vector>

namespace {

// Image shards of a category: "Data/Packs/<Name>_00000.ms", "<Name>_00001.ms",
// ... A plain .wz category simply has none. Nested categories look up their own
// name ("Skill/MobSkill/MobSkill" -> MobSkill_*.ms) and end up empty.
std::vector<std::string> pack_paths_for(const std::string &root,
                                        const std::string &path) {
  std::vector<std::string> paths;

  const auto slash = path.find_last_of('/');
  const auto name = slash == std::string::npos ? path : path.substr(slash + 1);
  if (name.empty())
    return paths;

  const auto directory = root + "Packs";
  const auto prefix = name + "_";

  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(directory, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file(ec) || ec)
      continue;

    const auto file = entry.path().filename().string();
    if (file.size() < prefix.size() + 4)
      continue;
    if (file.compare(0, prefix.size(), prefix) != 0)
      continue;
    if (file.compare(file.size() - 3, 3, ".ms") != 0)
      continue;

    paths.push_back(entry.path().string());
  }

  // Shard order decides which pack wins an ambiguous lookup; "_00000" first
  // matches the retail numbering.
  std::ranges::sort(paths);

  return paths;
}

bool is_image_name(const std::u16string &name) {
  return name.size() > 4 && name.compare(name.size() - 4, 4, u".img") == 0;
}

// "MobSkill/114.img/level" -> {"114.img", "/level"}. Pack entries are keyed by
// "Category/Name.img", while a lookup may or may not carry the category or an
// intermediate directory, so the image name is what both sides agree on.
struct ImagePath {
  std::u16string name;
  std::u16string rest;
};

ImagePath split_image_path(const std::u16string &path) {
  size_t start = 0;

  while (start < path.size()) {
    const auto slash = path.find(u'/', start);
    const auto end = slash == std::u16string::npos ? path.size() : slash;
    const auto segment = path.substr(start, end - start);

    if (is_image_name(segment)) {
      return {segment, slash == std::u16string::npos
                           ? std::u16string{}
                           : path.substr(slash)};
    }
    if (slash == std::u16string::npos)
      break;

    start = slash + 1;
  }

  return {};
}

} // namespace

void wz::Files::parse_sub_node(const std::string &root,
                               const std::string &path) {

  std::string front = path;
  size_t pos = path.find_last_of('/');
  if (pos != std::string::npos) {
    front = path.substr(0, pos);
  }

  std::string full_path = root + path + ".wz";

  File file(full_path.c_str());

  for (auto node : file.get_root()->children) {
    auto name = node.first;

    auto name2 = std::string{name.begin(), name.end()};
    full_path = front + "/" + name2 + "/" + name2;
    auto f = new Files(root, full_path.c_str());

    files.insert({name, f});
  }
}

int32_t wz::Files::parse_ini_num(const std::string &root,
                                 const std::string &path) {
  auto ini_num = 0;

  std::string full_path = root + path + ".ini";

  Reader r(full_path.c_str());

  auto v = r.read_bytes(r.size());
  std::string text{v.begin(), v.end()};

  auto pos = text.find_last_of('|');
  auto result = text.substr(pos + 1);
  std::from_chars(result.data(), result.data() + result.size(), ini_num);

  r.close();
  return ini_num;
}

void wz::Files::parse_sub_wz(const std::string &root, const std::string &path) {

  const auto num = parse_ini_num(root, path);
  // -1 marks a category whose data lives in .ms packs instead of .wz shards.
  if (num < 0)
    return;

  std::string full_path = root + path;

  for (int32_t i = 0; i <= num; i++) {
    auto f_path = full_path + "_" + std::format("{:03d}", i) + ".wz";
    auto f = new File(f_path.c_str());
    children.push_back(f);
  }
}

wz::Files::Files(const std::string &root, const std::string &path)
    : pack_paths(pack_paths_for(root, path)) {
  parse_sub_node(root, path);
  parse_sub_wz(root, path);
}

const std::vector<wz::MsFile *> &wz::Files::get_packs() {
  if (!packs_checked) {
    packs_checked = true;

    for (const auto &path : pack_paths) {
      auto *candidate = new MsFile(path.c_str());
      if (candidate->is_open()) {
        packs.push_back(candidate);
      } else {
        delete candidate;
      }
    }
  }

  return packs;
}

wz::Node *wz::Files::find_wz(const std::u16string &path) {
  size_t pos = path.find(u'/');

  if (pos == std::u16string::npos) {
    // 没有找到分隔符，整个字符串作为第一部分
    pos = path.size();
  }

  auto first = path.substr(0, pos);
  std::u16string second = pos != path.size() ? path.substr(pos + 1) : u"";

  if (files.contains(first)) {
    if (auto *node = files.at(first)->find_wz(second); node != nullptr) {
      return node;
    }
  }

  for (auto *nodes : children) {
    if (auto *node = nodes->get_root()->find(path); node != nullptr) {
      return node;
    }
  }

  return nullptr;
}

wz::Node *wz::Files::find_pack(const std::u16string &path) {
  const auto image = split_image_path(path);
  if (image.name.empty()) {
    return nullptr;
  }

  // MsFile accepts the entry name with or without the leading category.
  const auto lookup = image.name + image.rest;

  for (auto *source : get_packs()) {
    if (auto *node = source->find(lookup); node != nullptr) {
      return node;
    }
  }

  return nullptr;
}

void wz::Files::merge_pack(const std::u16string &path) {
  const auto slash = path.find(u'/');
  const auto head = slash == std::u16string::npos ? path : path.substr(0, slash);

  // Only images are split between .wz and the packs; directories (including the
  // _Canvas one that holds the raw canvases) belong to a nested Files.
  if (!is_image_name(head) || merged.contains(head)) {
    return;
  }
  merged.insert(head);

  auto *node = find_wz(head);
  if (node == nullptr) {
    return;
  }

  for (auto *source : get_packs()) {
    auto *packed = source->find(head);
    if (packed == nullptr) {
      continue;
    }

    // Fill in what .wz does not provide (info, the action frames of a mob, the
    // info/link of a template). The copy keeps pointing at the pack reader, so
    // the canvases it carries still resolve there.
    for (auto &&entry : *packed->get_children()) {
      if (node->get_child(entry.first) != nullptr) {
        continue;
      }
      for (auto *child : entry.second) {
        node->appendChild(entry.first, child->clone_tree());
      }
    }
    return;
  }
}

wz::Node *wz::Files::resolve(const std::u16string &path) {
  size_t pos = path.find(u'/');

  if (pos == std::u16string::npos) {
    pos = path.size();
  }

  auto first = path.substr(0, pos);
  std::u16string second = pos != path.size() ? path.substr(pos + 1) : u"";

  if (files.contains(first)) {
    // A real sub directory: its own Files knows about its own shards and pack.
    if (auto *node = files.at(first)->resolve(second); node != nullptr) {
      return node;
    }
  } else {
    for (auto *nodes : children) {
      if (auto *node = nodes->get_root()->find(path); node != nullptr) {
        // The image came from the .wz shard: take its properties from the pack.
        merge_pack(path);
        return node;
      }
    }
  }

  return find_pack(path);
}

wz::Node *wz::Files::find(const std::u16string &path) {
  auto *node = resolve(path);

  if (node == nullptr) {
    // 缺资源就是缺资源：Debug 下把路径打出来再断，Release 下只返回 nullptr。
    std::string text;
    text.reserve(path.size());
    for (const auto ch : path)
      text.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');

    std::fprintf(stderr, "wz::Files: missing %s\n", text.c_str());
    assert(0);
  }

  return node;
}

wz::Node *wz::Files::find(const std::string &path) {
  return find(std::u16string{path.begin(), path.end()});
}
