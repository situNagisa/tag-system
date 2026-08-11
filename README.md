# taglens — 一个池子，若干透镜

把要组织的东西全部丢进**一个全局池子**——每种东西是**真实的、独立设计的条目**：
文件、链接、文字、截图、飞书任务 / 审批 / 日程 / 会话 / 消息，各有自己的卡片
形态和结构化字段（截止日、时间段、发送人…）。**标签是一种专门的条目**，也住在
池子里；勾选条目、批量打标签。标签关系由**透镜（标签系统）**管理：

> **换一块透镜，池子里的条目全都还在，但标签关系是另一套。**

任务是**这个程序自己的**工作单位（不是飞书任务），一个任务可以挂多块透镜；
飞书的会话和消息在内置的**小飞书面板**里实时看、直接回，看到想留的点一下
「收进池子」；待办 / 日程走导入对话框挑选。

两层结构，边界是硬的：

- **`include/taglens/taglens.hpp`** — 纯头文件 C++26 标签库（无 I/O / JSON /
  HTTP）。全局 item 池 + 按 system 隔离的蕴含边。可复用。
- **`src/`** — 应用层：HTTP server、程序任务、飞书导入、反射式 JSON。
  `web/` 是前端（vanilla JS，无依赖、离线可用）。

## 库的核心模型

| 概念 | 实现 |
|---|---|
| 一个全局池子 | `item{label, ref, kind, note, meta, ext}`；`meta` 是每类内容的结构化字段（due / start / sender…），由导入器填 |
| 标签是专门的条目 | `kind == "tag"`；**只有标签能作为边的父端**——同名的文件永远不会被误当成标签挂出去 |
| 边按透镜隔离 | `edge{system_id, child, parent}`；换系统 = 换一套关系，条目不动 |
| 标签打标签、不能成环 | 多父 DAG；每次插入全量环检测，成环即拒绝并报出环路径 |
| 蕴含闭包 | `effective_tags(sys, id)`：is 图上的可达集（直接标签 + 逐级上级） |
| 幂等导入 | `item.ext` 存外部身份（`"lark-task:<guid>"`），重复导入原地刷新 |
| AI 推导与人工断言分轨 | 边带 `source`（human / rule:* / model:*）+ `confidence`，查询可过滤 |
| 持久化在库外 | `to_snapshot()` / `restore()` 交换纯聚合体（version 3） |

```cpp
#include <taglens/taglens.hpp>
using namespace taglens;

store s;                                        // 自带一个默认系统
auto const A   = s.active();
auto const doc = s.add_item("spec.md", "C:/docs/spec.md", "file");
auto const tag = s.ensure_tag("状态:草稿");      // find-or-create，一定是标签
s.add_edge(A, doc.id, tag.id);                  // 在透镜 A 里打标签
auto const B = s.create_system("另一块透镜").id;
s.effective_tags(B, doc.id);                    // 空——B 里没有这些关系
```

## 构建

工具链：msys2 ucrt64 的 **g++ 16+**（`-std=c++26 -fcontracts -freflection`），
本机在 `%TMP%\msys64\ucrt64\bin`。

```bat
:: 最简：无 cmake 直接构建 + 跑测试
build.cmd
```

```bash
# 或者 CMake（≥3.28，ninja）——顺带导出 compile_commands.json 给 clice
export PATH="$(cygpath -u "$TMP/msys64/ucrt64/bin"):$PATH"
cmake -B build-cmake -G Ninja && cmake --build build-cmake && ctest --test-dir build-cmake
```

产物必须 `-static`（见 HANDOVER §坑）。链接需要 `-lstdc++exp -lws2_32 -lshell32`。

## 运行

**双击 `build\taglens_shell.exe`**（先 `build_shell.cmd` 构建一次；服务没起
会自动拉起，8787 只绑 127.0.0.1）。选中链接条目，**网页直接开在中间内容区**
（WebView2 顶层视图，任何站点都能开）。注意预览的登录态与日常 Edge 独立，
每个站点首次要在预览里登录一次。排障看 `taglens_shell.log`。

兜底：手动起 `build\taglens_server.exe` 后用浏览器开 127.0.0.1:8787 也能用
（受内嵌限制的站点走复用的分屏弹窗）。

数据两个 JSON + 一个图片目录，都在项目根、原子落盘（tmp+rename）：
`taglens_data.json`（池子+透镜）·
`assets/`（粘贴的截图）。

旧数据自动迁移：v1 文件先备份为 `*.v1.bak` 再转换；旧版 v2 数据在加载时自动
剥掉别名边、把「被当标签用的普通条目」改挂到自动创建的同名标签上（日志可见）。

## 用法主线

UI 是两栏的深色界面（可切浅色）：**左侧一条可拖宽的侧栏**装动作、搜索、任务、
透镜、池子；**右侧一整块内容区**只放当前选中的东西，顶上一条 34px 的紧凑导航栏。

1. **丢东西进池子**：侧栏「＋ 新条目」——每种对象自己的表单（文字 / 链接 /
   文件 / 图片 / 标签）；Ctrl+V 截图直接入池；飞书待办 / 日程走对话框底部的
   「走导入 →」勾选入池。
2. **打标签走右键**：右键条目（或行尾「⋯」）→「标签 ›」，在列表里勾 / 去勾，
   **点了不关菜单**，可以连点几个；底部「＋ 新建标签」。给标签自己挂「上级
   标签」就形成层级。标签不存在会自动创建；**只有标签能被打上**——重名文件
   不会被捡走。
3. **三种看池子的方式**（侧栏顶部整行三段单选）：
   - **平铺**：按时间列全部；
   - **标签**：沿当前透镜的层级逐级展开，一个条目打了几个标签就出现在几处，
     未打标签的单独一节；
   - **链路图**：把标签关系画成力导向图**当导航栏用**——
     - 单击条目节点 = 在右边打开它；单击标签节点 = 高亮这一簇；拖动 = 摆位置。
     - **双击任意节点**把它和相连的点聚到中间，**子标签底下的内容也跟着显示
       （颜色浅一档）**，无关的淡出退到四周；**双击空白处**（或「← 全部」/ ESC）
       退回全图。
     - **连线**：右键节点 →「连线…」，或**按住 Alt**（快捷键可改：在图上右键
       空白处 →「连线快捷键」）。连线时非标签节点变淡、标签节点亮起当目标，
       拖到某个标签上松手（或再点一下它）就把这个节点归到该标签底下；
       ESC / 右键 / 点空白 = 取消，会成环的连法后端会拒绝并说明环路径。
     - 缩放只把点拉开，点和字始终一样大；团子会按窗格的长宽比长开，窄侧栏里
       也铺得满。
4. **内容区随选中变**：选图片 = 大图；**选链接 = 网页直接开在这里**（原生壳里
   是真正的顶层浏览上下文，任何站点都能开；普通浏览器里受内嵌限制的站点走
   复用的分屏弹窗）；选文字 = 全文；**选飞书会话 / 消息 = 直接跳到那条真实
   会话**（消息还会往上翻历史、滚到并高亮那一条）；其余 = 信息卡。
5. **小飞书面板**：侧栏「☴ 飞书」——左边会话列表（滚到底自动翻页、↻ 手动刷新、
   120s 自动同步），右边消息流（往上滚加载历史、20s 拉新消息、markdown 渲染），
   底部直接发消息。单条消息或整个会话都能右键「收进池子」。
6. **透镜 / 任务**：侧栏切换、新建、fork、归档、删除（右键或「⋯」）。删透镜
   只删关系，池子不动。
7. **找东西**：搜索框按名字 / 路径 / 备注 / 结构字段过滤；标签 chip 按标签过滤
   （含传递闭包）；双击条目用系统默认方式打开。

## HTTP API

- `GET /api/state` — 全量快照（池子含 meta + 激活透镜的边/标签/闭包 + 透镜 + 任务）
- `POST /api/op` — `{"op":"...", ...}`：
  条目 `item.add/addmany/rename/update/delete/open` · `tag.apply`（批量，
  只解析/创建标签）· `edge.add/del` · `query`；
  透镜 `system.create/rename/fork/archive/delete/activate`；
  任务 `task.create/rename/done/delete/linksystem/unlinksystem`；
  导入 `lark.fetch {what: todo|events|chats|msgs, query, days}`（不落盘，
  勾选后由 `item.addmany` 入池）；
  小飞书 `lark.chats {query,page_token}` · `lark.chatmsgs {chat,page_token}` ·
  `lark.send {chat,text}`（展示态，不落盘）；
  杂项 `sys.open {url}`（系统浏览器开链接）· `url.probe {url}`（iframe 前探测）
- `POST /api/asset` — 剪贴板图片字节 → 存 `assets/`，返回路径
- 出错统一 `{"ok":false,"error":"人话"}`（成环拒绝带环路径；拿内容条目当
  标签会被拒）

打网络 / 起子进程的那几个 op（`lark.*` / `sys.open` / `url.probe`）**在锁外跑**，
其余 op 短锁顺序执行——细节见 HANDOVER §5。

## 测试

- 单元（罐头数据，不打网络）：`build\taglens_tests.exe` → `ALL TESTS PASSED`
- 端到端（打运行中的服务）：`python tests/e2e_journey.py [port]` →
  `ALL PASSED: 40 ok`，默认不碰飞书；`--with-lark` 追加真实 lark-cli 路径（42 项）

> ⚠ 给 e2e 用的服务**必须指向独立数据文件**：`--db` 是相对 cwd 解析的，光换
> `--port` 会和正式实例写同一个 `taglens_data.json`，两个进程抢写会真丢数据。
> `--db .debug2/e2e_data.json`

## 设计取舍备注

- **服务端零后台线程，入池永远是显式动作**：飞书调用全是请求触发的锁外子进程
  调用，「实时」由前端在面板可见时轮询实现（消息 20s / 会话 120s）。看到的东西
  不会自己进池子——勾了、点了「收进池子」才进（`ext` 保证重复入池是刷新不是
  重复，并顺带更新结构化 meta）。
- **图是导航栏，不是示意图**：所以**所有节点一律画出来**（含没挂标签的孤点）
  ——漏画就等于点不到。可读性靠力导向布局 + 屏幕恒定的点/字尺寸 + 双击聚焦
  （相连的聚到中心、无关的淡出退到四周）解决，而不是靠隐藏节点。
- 存储是内存 + JSON 快照，个人规模足够；`store` 接口即契约。
- 环检测「插入后全图重查、失败回滚」——O(V+E)。
- JSON ↔ struct 用 **P2996 静态反射**（`src/json.hpp`），字段名即成员名；
  `map<string,string>` 原生支持，所以 `meta` 加新键**不用改后端**。
- HTTP 一连接一线程；子进程跑在 KILL_ON_JOB_CLOSE 的 Job 里。
- **两个进程**：`taglens_server.exe`（HTTP + 数据 + 子进程）与
  `taglens_shell.exe`（win32 窗口 + 两个 WebView2 + 消息转发）。壳负责「网页
  真的能开在中间」这件事——细节和踩过的坑见 HANDOVER §2 / §10。
