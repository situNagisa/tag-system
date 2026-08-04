# taglens — 标签系统

平铺所有实体、用自指的标签边组织它们的最小实现：一个 C++17 功能库 + 一个本地 Web UI。

核心模型（与设计讨论一一对应）：

| 概念 | 实现 |
|---|---|
| item 和 tag 不分表 | `Node` 一张表；「是不是标签」是计算属性（有没有 is 入边），不是 schema 类型 |
| 标签给标签打标签、不能成环 | `Edge(child, parent, kind)`，`kind=is` 为蕴含（多父 DAG），每次插入在**别名折叠后的图**上做全量环检测，成环即拒绝 |
| 同义词归并 | `kind=as` 别名边（出度 ≤ 1，不成环）；`canonical()` 沿链走到规范形式；查询时两种拼写都能命中（Hydrus sibling 语义） |
| 蕴含闭包 | `effectiveTags()`：从 `canonical(节点)` 出发在折叠后的 is 图上的可达集 |
| 多套标签系统并存 | `System`；节点/边/collection 硬隔离在一个 system 里；恰好一个 active |
| 随时抛弃 / 搁置 / 再来一套 | `setArchived` / `deleteSystem` / `forkSystem`（整套深拷贝） |
| 查询 + 手工补丁 | `Collection = query + patch(include/exclude)`，补丁优先于查询（USD UsdCollectionAPI 的 includes/excludes 语义） |
| AI 推导与人工断言分轨 | 每条边带 `source`（human / rule:* / model:*）和 `confidence`；查询可 `assertedOnly` / `minConfidence` 过滤 |
| 临时层 → 权威层的单向门 | `promote()`：显式把节点（可带蕴含闭包）复制进另一个系统，**默认不带 model:* 边**——推断标签不会被洗成事实 |

## 构建

需要任意 C++17 编译器。仓库自带 CMake 工程，也可以直接一行编译：

```bash
# zig（本项目开发时用的工具链）
zig c++ -std=c++17 -O2 src/core.cpp src/http.cpp src/main.cpp -o build/taglens_server.exe -lws2_32
zig c++ -std=c++17 -O2 src/core.cpp src/tests.cpp -o build/taglens_tests.exe

# MinGW g++（推荐加 -static：exe 自包含，不依赖编译器目录里的 DLL，
# 否则在没把 mingw bin 加进 PATH 的环境下会因为加载到不兼容的 libstdc++ 而崩溃）
g++ -std=c++17 -O2 -static src/core.cpp src/http.cpp src/main.cpp -o build/taglens_server.exe -lws2_32

# MSVC（Developer Command Prompt）
cl /std:c++17 /EHsc /O2 /utf-8 src\core.cpp src\http.cpp src\main.cpp /Fe:build\taglens_server.exe ws2_32.lib
```

## 运行

**推荐：双击项目根目录的 `start_taglens.cmd`**。它会先探测 8787 端口——已有实例在跑就直接提示打开浏览器，不会重复启动；启动失败时错误会存进 `start_err.txt` 并停在窗口里让你看到。

手动启动（注意 PowerShell 里相对路径要加 `.\`，或直接用绝对路径）：

```bash
build/taglens_server.exe --port 8787 --db taglens_data.json --web web
```

然后**用浏览器打开 http://127.0.0.1:8787**（直接双击 index.html 无效，页面会提示）。
服务器只绑定 127.0.0.1；bind 成功后才打印横幅，端口被占时只会看到明确的报错。
数据保存在一个 JSON 文件里，每次变更后原子落盘（写 tmp 再 rename）。
不带参数直接双击 exe 也能跑：web 目录会自动在 exe 旁边探测，数据文件落在当前目录。

**本机有 DLPPlus/SDC 加密管控**（C 盘透明加密卷，`TbCardinal` 文件过滤驱动；E 盘未加密但对
Claude Code 进程树拒写）。因此项目采用两级布局：

- **开发副本（source of truth）**：`C:\Users\JDHC\projects\taglens` —— Claude Code 只能在这里改代码、编译、跑测试。
- **运行副本**：`E:\project\taglens` —— 未加密盘。**双击 `migrate_to_E.cmd`** 即可把整个工程
  同步过去并从那里启动（先 kill 旧实例再拷，可反复运行做增量同步）。

注意：由 Claude Code 后台启动的服务器实例会随其会话结束而退出；日常使用请自己双击
`start_taglens.cmd`（E 盘副本里的也一样），这样服务器归你的进程管，不会无故消失。

## Web UI 能做什么

- 顶栏切换/新建标签系统；「管理…」里 fork / 归档 / 恢复 / 删除整套系统（恰好一个激活）
- 添加节点（item 或 tag 本质相同）、给节点打标签（不存在的标签自动创建）
- 打标签时可选来源：人工 / 规则 / AI 推断（model:demo@1，confidence 0.6）
- 筛选：空格=AND、`OR`、`-排除`、`*` 通配、`"含空格的词"`、`name:` 按自身名字、`has:ref`、`is:tag/item/tagged/untagged`；可勾「隐藏 AI 推断」
- 集合：把筛选存下来，再手工强制加入/排除个别节点（手工优先）
- DAG 图：实线 is、虚线 as、命名空间着色、悬停高亮蕴含闭包、连线模式点两个节点直接建边（触发环检测时会看到库拒绝的报错）
- 「复制到其他系统…」= promote：把选中节点（连同标签闭包）复制进另一套系统
- 空系统里可一键创建演示数据——放进独立的「演示：短片项目」系统，不污染你自己的系统，在「管理…」里可整套删除
- 所有确认/输入都用页面内对话框，不用 window.prompt/confirm（嵌入式浏览器里它们会被静默禁用）

## 库的用法（不带 UI）

```cpp
#include "core.hpp"
using namespace taglens;

Store s;                                      // 或 Store::load("db.json")
auto& sys = s.createSystem("任务A");
auto& doc = s.addNode(sys.id, "spec.md", "E:/docs/spec.md");
auto& tag = s.addNode(sys.id, "状态:草稿");
s.addEdge(doc.id, tag.id, Kind::Is);          // 打标签
s.addEdge(tag.id, s.addNode(sys.id, "状态:*未完成").id, Kind::Is);  // 标签打标签
auto hits = s.query(sys.id, "状态:* -name:*.tmp");
s.save("db.json");
```

API 语义在 `src/core.hpp` 头部注释里写全了。

## HTTP API

- `GET /api/state` — 当前激活系统的全量快照（含每个节点的 canonical 与 effective 闭包）
- `POST /api/op` — `{"op":"...", ...}`，op 一览：
  `system.create/fork/archive/delete/activate`,
  `node.add/rename/delete`, `edge.add/del`, `tag.apply`,
  `query`, `col.create/setquery/patch/delete/materialize`, `promote`
- 出错时返回 `{"ok":false,"error":"人话"}`（例如环检测拒绝时会带上成环路径）

## 设计取舍备注

- **存储是内存 + JSON 快照**，不是 SQLite。个人规模（几千节点）完全够；`Store` 的公开接口就是契约，之后想换 SQLite（讨论里那份 schema 与递归 CTE 可直接照搬）不改任何签名。
- 环检测采用「插入后全图重查、失败回滚」——O(V+E)，在这个规模下即时；换来的是对「as 边合并导致 is 环」这种交叉情况的绝对正确。
- `promote` 默认不搬运 model:* 边：推断可以廉价地大量存在于一次性系统里，但进入长期系统必须经过人。
- 服务器单线程顺序处理请求（本机单人 UI），Store 由 mutex 保护。
