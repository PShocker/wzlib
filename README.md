# wzlib

MapleStory WZ 数据读取库（C++23 + SDL3）。

## 支持的容器

| 格式 | 入口 |
| --- | --- |
| `.wz`（PKG1 归档，含分卷 `Xxx_000.wz`） | `wz::File`、`wz::Files` |
| `.img`（单个 WZ 图像块） | `wz::File(std::vector<uint8_t>)` |
| `.ms`（`Data/Packs` 分片，ChaCha20 / SNOW 2.0 加密） | `wz::MsFile`，或直接由 `wz::Files` 兜底 |

## `.ms` 分片

`.ms` 是客户端 `Data/Packs/<Category>_00000.ms` 使用的加密归档：一个分片里装若干
WZ 图像（条目名形如 `Mob/0000001.img`）。密钥全部由**分片文件名 + 头部 salt** 派生，
没有任何固定偏移，因此打开分片需要传入真实路径而不是自造的名字。

```cpp
#include <MsFile.h>
#include <Node.h>
#include <Property.h>

wz::MsFile pack("Data/Packs/Mob_00000.ms");
if (!pack.is_open())
  return;

// 条目表：名称是 std::u16string，非 .img 的数据块（如 Mob/pack_ignore.txt）也在其中
for (const auto &entry : pack.get_entries())
  std::printf("%zu %d\n", entry.name.size(), entry.size);

// 按路径取节点：图像在首次访问时才解密 + 解析
auto *hp = pack.find(u"Mob/0000001.img/info/maxHP");
auto value = static_cast<wz::Property<int32_t> *>(hp)->get();

// 也可以不要分类前缀
pack.find(u"0000001.img/info/maxHP");

// 取解密后的原始 img 块（可落盘为 .img，或交给 wz::File 再解析）
auto bytes = pack.decrypt(0);
```

行为说明：

* 版本 2（SNOW 2.0）与版本 4（ChaCha20）都支持；解析时先按版本 4 尝试，失败再退回
  版本 2，与 MapleLib 的顺序一致。
* 只解密每个 payload 的前 1024 字节（版本 2 是整块解密后再解一次前 1024 字节），
  其余部分是明文，因此打开一个 46 MB 的分片只需读头部 + 条目表。
* 条目表按 64 字节块流式解密，并复刻了参考实现“读完整个块后把计数器清零”的细节，
  否则长条目表会解错。
* 图像块支持 `0x73`（内联字符串）与 `0x1B`（偏移字符串）两种；`0x23`（文本 img）和
  `0x01`（Lua）尚未实现，这类条目会得到空的容器节点。
* 分片在流通过程中会出现“改名拷贝”（头部与密钥绑定的是原来的名字），因此失败时会
  依次尝试自身文件名、序号翻转的邻居名（`00000 <-> 00001`）、同目录下其它 `.ms`
  文件名。
* `MsFile::find()` 返回的节点在该 `MsFile` 生命周期内有效；`MsFile` 析构后失效。

## 分类资源：`.wz` + `.ms` 分片

新资源把 Mob / Skill 这类分类拆成了两部分：`.wz` 文件里只留画布（`_Canvas/...`），
图像的属性（`info`、动作帧、`info/link` 等）在 `Data/Packs/<Name>_00000.ms`、
`<Name>_00001.ms` …… 里。`wz::Files` 已经把两边接起来，调用点不需要改动：

```cpp
wz::Files mob("Data/", "Mob/Mob");   // Data/Mob/Mob.wz + Data/Mob/Mob_000.wz + Data/Packs/Mob_*.ms

mob.find(u"0000001.img/info/maxHP"); // 属性来自 .ms 分片
mob.find(u"0000001.img/move/0");     // 画布同样来自 .ms 分片（指针/读像素都可用）
mob.find(u"_Canvas/0000001.img/move/0"); // 显式路径仍走 .wz 里的画布副本
```

解析顺序（`Files::find`）：

1. 先在 `.wz` 侧解析：子目录（`_Canvas`、`MobSkill` 等）与分卷 `Xxx_000.wz`。
2. 命中 `.wz` 时，把同名 `.ms` 条目里有、而 `.wz` 里没有的子节点**深拷贝合并**进来
   （优先补 `info` 等属性，`.wz` 已有的节点保留）。同一张图只合并一次。
3. `.wz` 里完全没有这张图时，整条路径交给 `.ms` 分片解析：`find(u"114.img/level")`
   与 `find(u"MobSkill/114.img/level")` 都能命中条目 `Skill/MobSkill/114.img`。

约束与说明：

* 分类的 `.ms` 分片按 `Data/Packs/<Name>_*.ms` 自动发现并排序，有多少片读多少片，
  没有分片的分类（其余 13 个分类、`_Canvas`、`MobSkill` 这类子目录）不受影响。
* 分片在第一次需要时打开，只读头部 + 条目表；图像在第一次访问时解密 + 解析。
* 合并进来的节点仍然指向分片的 reader，因此**分片必须比节点活得久**——`MsFile`
  由 `Files` 持有，生命周期与此一致。
* 一次 `find` 都没命中时仍然 `assert(0)`（Debug 构建），Release 下返回 `nullptr`。
* `Data/Packs` 里缺少的分片就是缺资源：例如地图引用了却没有对应 `<Name>_<n>.ms`
  的怪物，`find` 会返回 `nullptr`，需要补齐资源而不是改代码。

