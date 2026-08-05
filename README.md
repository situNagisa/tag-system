# taglens — 任务聚合 + 标签系统

把散在飞书（任务/审批）、Gerrit、Jenkins、随手记里的待办聚合到一个本地桌面窗口；
每个任务可以随手开若干套**标签系统**（一次性镜片）组织相关工件——文件、文档、链接、
子任务——用 DAG 图看蕴含关系，用完整套搁置或丢弃。

两层结构，边界清晰：

- **`include/taglens/taglens.hpp`** — 纯头文件 C++26 标签库，只含标签逻辑（无 I/O /
  JSON / HTTP）。这是可复用部分，别的项目 `taglens::taglens` 链上就能用。
- **`src/`** — 应用层：HTTP server、任务聚合、连接器、反射式 JSON。`web/` 是前端。

## 库的核心模型

| 概念 | 实现 |
|---|---|
| item 和 tag 不分表 | `node` 一张表；「是不是标签」是计算属性（有没有 is 入边），不是 schema 类型 |
| 标签给标签打标签、不能成环 | `edge(child, parent, kind)`，`kind=is` 为蕴含（多父 DAG），每次插入在**别名折叠后的图**上做全量环检测，成环即拒绝并报出环路径 |
| 同义词归并 | `kind=as` 别名边（出度 ≤ 1，不成环）；`canonical()` 沿链走到规范形式；查询时两种拼写都能命中（Hydrus sibling 语义） |
| 蕴含闭包 | `effective_tags()`：从 `canonical(节点)` 出发在折叠后 is 图上的可达集 |
| 多套系统并存 | `system`；节点/边/collection 硬隔离；恰好一个激活 |
| 随时抛弃 / 搁置 / 再来一套 | `set_archived` / `delete_system` / `fork_system`（整套深拷贝） |
| 查询 + 手工补丁 | `collection = query + patch(include/exclude)`，补丁优先（USD UsdCollectionAPI 语义） |
| AI 推导与人工断言分轨 | 每条边带 `source`（human / rule:* / model:*）和 `confidence`；查询可 `asserted_only` / `min_confidence` 过滤 |
| 临时层 → 权威层的单向门 | `promote()`：显式复制进另一系统，**默认不带 model:* 边** |
| 持久化在库外 | `to_snapshot()` / `restore()` 交换纯聚合体，序列化是调用方的事 |

```cpp
#include <taglens/taglens.hpp>
using namespace taglens;

store s;
auto const sys = s.create_system("任务A");
auto const doc = s.add_node(sys.id, "spec.md", "C:/docs/spec.md");
auto const tag = s.add_node(sys.id, "状态:草稿");
s.add_edge(doc.id, tag.id, edge_kind::is);          // 打标签
s.add_edge(tag.id, s.add_node(sys.id, "状态:*未完成").id, edge_kind::is);  // 标签打标签
auto const hits = s.query(sys.id, "状态:* -name:*.tmp");
auto const snap = s.to_snapshot();                   // 想怎么存怎么存
```

错误分轨：非法输入（不存在的 id、成环请求）抛 `tag_error`；内部不变量用 C++26
contracts（`post` / `contract_assert`）。

## 构建

工具链：msys2 ucrt64 的 **g++ 16+**（`-std=c++26 -fcontracts -freflection`），本机在
`%TMP%\msys64\ucrt64\bin`。

```bat
:: 最简：无 cmake 直接构建 + 跑测试
build.cmd
```

```bash
# 或者 CMake（≥3.28，ninja）——会顺带导出 compile_commands.json 给 clice
export PATH="/c/Users/JDHC/AppData/Local/Temp/msys64/ucrt64/bin:$PATH"
cmake -B build-cmake -G Ninja && cmake --build build-cmake && ctest --test-dir build-cmake
```

依赖说明：`<print>` 在 GCC 里要链 `-lstdc++exp`；反射只有应用层 JSON 用到，
库本身只需要 `-std=c++26 -fcontracts`。

## 运行

**双击 `start_taglens.cmd`**：起服务（8787，只绑 127.0.0.1）并打开 **Edge 应用窗口**
（独立窗口、独立任务栏图标）。服务归这个 cmd 窗口管，最小化即可，关掉服务就停。

数据三个 JSON，都在项目根目录、原子落盘（tmp+rename）：
`taglens_data.json`（标签库）· `taglens_tasks.json`（任务）· `taglens_config.json`（连接器配置）。

## 任务源

启动后 3 秒自动同步一轮，之后每 N 分钟（设置里改）；UI 里也可点「同步」。

| 源 | 怎么接 | 凭据 |
|---|---|---|
| 飞书任务 + 审批待办 | 走本机已认证的 `lark-cli`（任务 `+get-my-tasks`；审批 `tasks query --topic 1`） | 无需配置 |
| Gerrit open changes | `curl` 轮询 `/a/changes/?q=…&o=LABELS`（默认查 owner:self 和 reviewer:self） | Gerrit 网页 Settings → **HTTP Credentials** 生成 HTTP 密码 |
| Jenkins 构建状态 | `curl` 轮询 `job/<path>/api/json?tree=lastBuild[…]`，一个 job 一条任务 | Jenkins 头像 → Security → **API Token** |
| 手动 | UI 顶部快速添加（标题 + 可选链接），覆盖会话/文档/机器人/终端一切没有 API 的场景 | — |

同步纪律：**同步只更新来源拥有的字段**（标题/状态/detail），本地判断（已完成勾选、
隐藏、关联的标签系统）永不被同步覆盖；来源里消失的任务标「失联」而不是删除。
凭据明文存本机 `taglens_config.json`——localhost 个人工具，别把这个文件同步出去。

## 用法主线

任务行上点 **「+ 视图」**→ 为该任务开一套标签系统（自动放入种子节点 = 任务本身，
ref 指回原链接）→ 把相关文件/文档/链接加进来打标签 → DAG 图上看结构、连线、
查询过滤 → 任务做完，整套系统归档或删除。同一任务可以开多套视图；跨系统要留下的
结论用「复制到其他系统」（promote）。

## HTTP API

- `GET /api/state` — 全量快照（当前系统的节点/边/集合 + 全部任务 + 同步状态 + 配置）
- `POST /api/op` — `{"op":"...", ...}`：
  标签 `system.create/fork/archive/delete/activate` · `node.add/rename/delete` ·
  `edge.add/del` · `tag.apply` · `query` · `col.*` · `promote`；
  任务 `task.add/done/hide/delete` · `task.newsystem/linksystem/unlinksystem` ·
  `tasks.sync` · `config.get/set`
- 出错返回 `{"ok":false,"error":"人话"}`（环检测拒绝时带成环路径）

## 设计取舍备注

- **存储是内存 + JSON 快照**。个人规模（几千节点）足够；库的 `store` 接口就是契约，
  之后换 SQLite 不改任何签名。
- 环检测「插入后全图重查、失败回滚」——O(V+E)，换来对「as 边合并导致 is 环」这类
  交叉情况的绝对正确。
- JSON ↔ struct 映射用 **P2996 静态反射**自动生成（`src/json.hpp`），字段名即成员名，
  没有一行手写字段映射；enum 序列化为枚举子标识符。
- 连接器**抓取期间不持锁**：先子进程拉完（秒级），再短锁合并。子进程跑在带
  KILL_ON_JOB_CLOSE 的 Job 里，超时杀整棵进程树，不会留孤儿卡住管道。
- 服务器单线程顺序处理请求（本机单人 UI）+ 一个后台同步线程，共享一把 mutex。
