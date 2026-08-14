# taglens 交接文档

> 最后更新：2026-08-14（v2.17）· 工作树基于 `18c79e1`（v2 系列重写**尚未提交**，见 §12）
> 面向接手人（或未来的自己）：读完这份能独立构建、运行、改代码、排障。
> 用法见 [README.md](README.md)；本文讲**工程状态、演进决策、代码地图、坑、待办**。
>
> **第一次接手请直接跳 [§14 接手指南](#14-接手指南接手的第一个小时)**，那是一份
> 「先跑起来 → 再看懂 → 再动手」的操作清单；§2 演进史很长，是**为什么长这样**的
> 档案，不必一次读完，改到哪块回来查哪块即可。

---

## 0. 一句话状态

**v2.17 完成并验证**（用户一次给了 9 条，做完 7 条、1 条降级实现、1 条待确认）：
① **修顶栏拖不动**：WebView2 子窗铺满客户区，鼠标消息进不了父窗，`WM_NCHITTEST`
   那条路根本走不到 —— 改成**网页主动请求**拖动（`ReleaseCapture` +
   `WM_NCLBUTTONDOWN(HTCAPTION)`），左右下边框还给系统。见坑 AI。
② **修"拖项到标签上打不上标签"**：v6 的父子互斥让"先 tag.apply 再 edge.del"这个
   顺序必然出错。拖动是**移动**，所以改成**先摘旧标签再打新的**，失败回滚。
   顺带：平铺里的标签行以前只能排序，现在也能接东西。
③ **删掉预览顶部栏**，打开/刷新/读正文⇄看网页/关掉 全进侧栏那一行的右键。
④ **工作区**：菜单「打开文件夹…」→「文件夹」视图取代「平铺」，实时显示目录树。
⑤ **缓存标签页**：收起预览不再 `about:blank`，页面留着 + 静音；切回同一个 url
   是**零加载**（日志里 `preview cache hit`）。
⑥ **集成终端 / Claude Code / cc-switch**：都在工作区目录里起（见下面的实测形态）。
⑦ 待确认：**"每个透镜一个独立池子"**这条与 v6 刚落地的「一个全局池子 + 过滤器」
   直接冲突，而且现有 27 条目该归谁没法猜 —— 没动，等用户回话。

**v2.16 完成并验证**（三条用户反馈）：
① **顶栏 = 窗口标题栏**（照 CC desktop 一栏到底）：系统那条 caption 被壳的
   `WM_NCCALCSIZE` 吃掉，顶栏变成 logo · 菜单 · 折叠 · 搜索 · 前进后退 …… 飞书 ·
   最小化/最大化/关闭；空白处能拖窗口、双击最大化，贴边分屏/Aero Snap 全在。
   搜索从常驻输入框改成"放大镜 → 搜索层"，前进后退走**选中历史**。
② **修子菜单飞到页面底部**：v2.15 把子菜单做成了可嵌套的面板栈，但
   `#submenu2..5` 压根没有样式（CSS 按 id 选的）→ 它们变成页面最底下一条横着的
   div。改成按 `.menupanel` 选。
③ **侧栏改成两块各自滚**：以前整栏一个滚动区，滚动条一出来就把三视图那条 seg
   压窄，而且一滚就把 seg 滚走。现在透镜列表一个滚动条、三视图下面的内容一个
   滚动条，seg 永远钉住（`scrollbar-gutter: stable`，出不出滚动条行宽都一样）。

**v2.15 完成并验证**（七件事，全部由用户这一轮的清单驱动）：
① 窗口那条白色系统标题栏改成深色（DWM 属性，不自绘无边框）；
② **搜索 / 飞书搬到顶栏**，加「折叠侧栏」按钮（Ctrl+B）——照 CC desktop；
③ **「新条目」按钮退役**，入口进各视图右键（平铺空处 / 标签空处 / 标签行 /
   链路图空处 / 图上标签节点；在标签上新建 = 建完自动挂到它下面）；
④ **透镜彻底改成"过滤器"**：一组自己挑进来的项。挑标签 = 包含它标记的一切；
   挑普通项 = 只包含它自己，但**把它的上级标签链画出来**（只画不含，画淡一档）。
   带成员挑选对话框（列表按标签层级缩进）、拖条目进栏 / 进某一行都能加；
⑤ 平铺去掉「平铺含标签」复选框，**默认就含标签**；
⑥ **标签父子互斥**：打上更具体的会顺手取代已有的上级；反过来（已有子标签再
   打父标签）直接拒绝并说清是谁挡的。历史冗余边迁移时清掉；
⑦ 右键「标签 ›」改成**层级菜单**（根标签在前，悬停父标签展开子标签）——
   菜单从单层子菜单改成可嵌套的面板栈。数据迁到 v6，备份 `*.v5.bak`。）

**v2.14.1 完成并验证**（设备可信墙**打通了**：飞书 L4 文档的网页版现在能在
taglens 的原生预览里正常显示。真凶不是 taglens——是**飞书客户端跑久了不再处理
`--open-url` 深链**，于是授权请求根本没送到（客户端处理成功时是静默的，所以
「点了没反应」还有一半是错觉）。新 op `lark.restartclient` + 预览上方一条提示带
「重新加载 / 重启飞书客户端」。按用户要求，默认仍是「读正文」，网页版一键可切。
详见坑 AF。）

**v2.14 完成并验证**（三件事：① **「程序任务」这套概念整个删掉**——tasks 模块、
`task.*` op、`--tasks`、侧栏任务分区全部退役；② **标签节点在「标签」和「链路图」
视图里也能拖**了（拖进透镜栏 = 当透镜；树视图里拖到别的标签上 = 改挂，往自己
子标签里拖会被拦住并说明）；③ **飞书文档能在 taglens 里读到真正的正文**——
不再去撞预览里那道设备可信墙，改用用户身份的 API 取正文自己渲染（新 op
`lark.doc`），标题/段落/代码块/表格/高亮块/真图片/附件/文档引用都渲染出来，
头部一枚「看网页 ⇄ 读正文」随时切。）

**v2.13 完成并验证**（透镜再简化：**透镜就是标签本身**——把标签拖进「透镜」栏
就是加一块透镜，选中它只看它底下的子树；「无」= 看全部。旧的透镜实体全部退役。
另修两个 bug：直属于透镜标签的条目会消失、先折子标签再折父标签折不动。）

**v2.11 完成并验证**（八件事：侧栏底部 CC 式管理横栏 + 设置台 + 全局可重绑
快捷键；链路图按类型分形状、标签按分量定主次、Ctrl 折叠子树并补合成边；
飞书消息渲染修到位（富文本分段、嵌套方括号的链接、真图片、卡片、@提及、
群名片）；池子里的飞书条目全量预热缓存，点开是瞬间的；平铺/标签视图可拖拽
（改挂 / 排序）。**动了 C++**：两个新 op + 消息解析修复，见下。）

**v2.10 完成并验证**（本轮只动前端：链路图在窄侧栏里终于好用了——命中区放大到
11px、团子按窗格长宽比长开铺满上下、双击聚焦连子标签底下的内容一起带出来
（浅一档）、双击空白退回全图、**图上直接连线归属**（右键「连线…」/ 按住 Alt，
快捷键可在图上右键空白处改）。以下是 v2.9 的形态描述，仍然成立：
全局池子 + 按透镜隔离的标签关系 + 程序任务 + **小飞书面板
（实时会话/消息流/发送，替代导入制入口；池子里的会话/消息条目直接定位到那条
真实会话·那个消息框）**，CCD 风格深色 UI（可切浅色、侧栏可拖宽、
全套 tween、主区域一条 34px 紧凑导航栏）、飞书式右键标签编辑、**侧栏三页签
平铺/标签/链路图**——链路图与标签同级当导航用（Obsidian 式活体力导向：rAF 持续
物理、拖节点邻居弹性跟随、点/字屏幕恒定大小、双击聚焦 tween 到中心无关点淡退
四周、单击非标签点右边直接开）。**产品入口 = `build\taglens_shell.exe`**（WebView2
原生壳，双击即起——端口没人听会自己拉起 `taglens_server.exe`；v1/v2 早期的
`start_taglens.cmd` 已随 v2.5.1 删除）：壳内选中链接条目 = **网页直接开在内容区**
（原生预览盖在主视图的内容矩形上，任何站点都能开，无探测无卡片）；
纯浏览器访问 `127.0.0.1:8787` 时保留 iframe + 命名弹窗分屏兜底。
单测全绿；e2e **40/40**（默认，不碰飞书）· **42/42**（`--with-lark`，多 2 项真实
lark-cli 拉取）；每一轮改动都在真机截图里肉眼确认过（见 §13、坑 T）。
代码在 `C:\Users\JDHC\projects\taglens`，**全部在 C 盘**（E 盘对本机 CC 进程只读）。

## 1. 这是什么

个人的「任务工件组织器」：把要整理的东西（文字 / 链接 / 文件 / 截图 / 飞书的
任务·审批·日程·会话·消息）丢进**一个全局池子**，右键**打标签**（v2.4 起勾选机制
已删，标签走右键子菜单）；标签关系**全局只有一套**；**透镜是过滤器**——自己挑一组项
进去，选中它就只看那一组（v6 改；v5 是"透镜就是一个标签"，v4 之前透镜各持一套
关系，见 §2）。
（v2.14 起**没有「程序任务」这个概念了**——曾经有过一层"任务挂几块透镜"，用户
用不上，整套删掉；`taglens_tasks.json` 留在盘上当存档，程序不再读它。）

| 核心不变量 | 说明 |
|---|---|
| 条目（item）全局唯一 | 池子只有一个；透镜删了条目也不动 |
| 只有标签能当标签 | `kind=="tag"` 是专门的条目类型；边的父端必须是标签；同名文件永远不会被 tag.apply 捡走 |
| **标签关系全局唯一**（v4 改） | `edge{system_id, child, parent}`，但 v4 起**所有边都挂在同一个 system（`snapshot.base`）下**；无环（插入时全图检测，报环路径）。透镜不再各持一套关系 |
| **透镜 = 过滤器**（v6 改） | `snapshot.lenses` 是一串 `lens{id,name,members[]}`，`active` 是选中的**过滤器 id**（空 = 「无」看全部）。范围分两层：**包含** = 挑中的项 + 挑中标签所标记的一切；**只画** = 这些东西的祖先标签（给人看层级，绝不把祖先的其他孩子带进来）。范围计算在前端 `scopeOf()`，库层只管这组集合。`system` 纯内部，只剩一个给边当挂靠点 |
| **一个条目身上的标签不许互相蕴含**（v6 加） | 打上更具体的标签会**自动取代**已有的上级（`add_edge` 返回被取代的那几个）；已经挂着更具体的再打上级 → `tag_error`。历史数据由 `prune_redundant_edges` 清一遍，留最具体的 |
| 闭包传递 | 查上级标签命中挂在下级的一切（`effective_tags`） |
| 导入幂等 | `item.ext` 存外部身份（`lark-task:<guid>`），重复导入=原地刷新（含 meta） |
| 服务端零后台线程 | 一切飞书读写都是**请求触发**的锁外子进程调用；「实时」由前端轮询实现（小飞书面板可见时 20s 消息 / 120s 会话），服务不自己长出定时器 |
| 入池是显式动作 | 池子只增不自动增：待办/日程要在导入对话框勾；会话/消息要点「收进池子」。看≠存 |
| **飞书文档两条路都通**（v2.14 加，v2.14.1 补） | 「读正文」= `lark-cli docs +fetch` 取 markdown 自己渲染，**不需要任何授权**，默认走这条；「看网页」= 原生预览开真页面，第一次要过一道**设备可信**授权（一次性，之后持久，见坑 AF） |

## 2. 演进史（一天内六轮，全部由用户反馈驱动）

- **v1**（`18c79e1`，git 里的最后提交）：节点隶属系统；任务=飞书/gerrit/jenkins
  定时聚合流；有 collection/promote/as 别名/连线模式。
- **v1→v2 池子倒转**：node→全局 item，边仍按系统；任务改为程序自身概念；飞书内容
  改为**手动挑选导入**；删 collection/promote/gerrit/jenkins/config/后台同步线程。
  v1 数据自动迁移（先备份 `*.v1.bak`；同 label+ref 跨系统节点合并；旧任务转池子
  条目，v1 id 直接做 v2 `ext`；带系统关联的旧任务转程序任务）。
- **v2→v2.1 规则收紧**：**删 as 别名机制**（连同 canonical/别名折叠）；**只有
  kind=="tag" 能作边的父端**（库层校验；在用标签禁止改 kind；`ensure_tag`/`find_tag`
  只认标签）；item 加 **`meta` 结构化字段**（导入器按类型填：due/start/end/
  organizer/group/kv/sender/chat/time/excerpt/desc）；旧数据加载时
  `strip_as_edges`（必须在 JSON 层剥——新 edge 结构没有 kind 字段，反射解析会把
  as 边静默变蕴含边）+ `enforce_tag_parents`（非标签父→自动建同名标签重接边，幂等）。
- **v2.1→v2.2 交互收敛**：单击=选中（右侧预览），双击=打开，不再有行内展开；
  勾选框/标签/「⋯」悬停才出现；右键菜单；**分类型添加对话框**（文字/链接/文件/
  图片/标签各自表单）；分类型条目卡片。
- **v2.2→v2.3 对标 CCD**（当前形态）：
  - **深色默认 + 浅色切换**（顶栏 ◐，`html[data-theme]`，localStorage）
  - **一条 272px 紧凑侧栏**：顶部动作行「＋ 新条目」「⇣ 从飞书导入」（照 CCD 的
    + New session）→ 搜索 → 任务分区 → 透镜分区（均可折叠）→ 池子列表
    （CCD 会话行样式：26px 单行，类型色点⇄悬停勾选框，标题省略号，悬停浮现
    meta/⋯；过期任务红点）
  - 池子两种视图：**平铺** / **按标签逐级展开**（树思路：多标签条目出现在多个组，
    「未打标签」单独一节，搜索时自动展开命中分支）
  - **主区域随选中切换**：无选中→透镜链路图；标签→**该标签的链路**（祖先链+
    后代链，面包屑回全图）；图片→大图；链接→**iframe 内嵌**（先 `url.probe`
    探测，反内嵌站点给原因卡+打开+复制）；文字→全文；文件/飞书→信息卡
  - **图照 Obsidian**：圆点+细线+点下方标签名，度数越大点越大，悬停聚焦邻居；
    「条目」开关把挂着的条目画成小点
  - 字体：Styrene（UI）/ Tiempos（标题、水印），本机没有则回退 Segoe UI/Georgia
  - 收尾修复：**`.grow` 类名撞车**导致的宽度崩坏（见坑 M）；编辑对话框
    「文字条目改类型被忽略」「保存无反馈」两处补漏
- **v2.3→v2.4 侧栏对齐 CCD + 飞书式标签编辑**（2026-08-06，当前形态）：
  - **侧栏可拖宽**：右缘把手（悬停/拖动亮橙线），208–480px，宽度进
    localStorage（`tl.sidew`），双击复原 272；拖动时给 body 挂 `.resizing`
    顺带关掉 iframe 的 pointer-events（否则 iframe 吃 mousemove）
  - **整栏一个滚动区**（`#sideScroll`，CCD 式）：side-body 不再各自 168px 内滚
  - **CCD 行样式**：条目行 28px/13px + 左端**空心圈**（`.pring`，类型色描边，
    过期任务红圈，透镜激活加芯，任务完成变灰）；「＋ 新条目」做成 CCD
    「+ New session」的边框盒；分区头（任务/透镜/池子）改成 CCD 组行——
    12px、较暗、**箭头在文字右边**（收起常显 ›，展开转 90° 且悬停才浮现）
  - **树视图分组行同 CCD 组行**：比条目行小一号且更暗，去掉左侧 caret 和色点，
    箭头贴在文字右边；**子层嵌套进 `.gkids` 容器**，缩进由容器 padding 逐层
    +14px（任务/透镜/平铺条目也统一缩进 14px）
  - **全套 tween**：分区与标签组折叠 = `grid-template-rows 1fr↔0fr` 过渡
    （body 竖向 padding 同步收到 0，否则残留 3px）；列表重排 FLIP（`flipList`
    量 data-fid 直接子元素，旧行位移、新行淡入，>160 行截断，respects
    prefers-reduced-motion）；菜单/弹窗/toast 入场动画；标签组开合**不重建
    DOM**，直接翻 class 让过渡播
  - **悬停跑马灯**：标题溢出的行，悬停后标题来回滚动（`.mq > .mq-in` 结构，
    JS 量溢出距离定速，移开即停）
  - **删掉勾选机制**：条目行前的悬停勾选框、底部批量条、shift 范围勾选全拆；
    打标签改走右键
  - **飞书式标签编辑（逻辑照飞书，UI 还是 Anthropic 风）**：右键条目 →
    「标签 ›」子菜单列出全部标签（色点 + 右侧 ✓），**点击切换、不关菜单、
    勾原地刷新**，底部「＋ 新建标签」；标签自身的「上级标签 ›」同一套逻辑
    （成环由后端拦、toast 报错）。子菜单 entries 是**生成器**，每次重画从
    state 重取，保证勾选同步
- **v2.4→v2.4.1 分屏预览窗**（2026-08-06，当前形态）：被拒内嵌的站点不再只给
  原因卡。iframe 有三层墙（XFO/CSP 可拆、**SameSite=Lax cookie 不进跨站子框架
  ——无解**、frame-buster），三层都只管子框架，所以改开**顶层窗口**：
  `window.open(url,'tlpreview')` **命名复用** = 对已有窗口是导航而非新开，
  不吃弹窗拦截、不抢焦点、登录态与浏览器一致。交互契约：首开须用户手势
  （原因卡「分屏预览」按钮），窗口贴主窗右缘（右侧 <420px 退右半屏，
  features 只在创建时生效）；**窗开着 = 分屏模式**，再选中别的被拒链接自动
  在同一窗里切换（同 url 跳过，「刷新」强制重导航）；**用户关窗 = 退出**，
  回到原因卡；「贴回右侧」= close+带 features 重开；主页面 pagehide 顺手关窗。
  飞书 applink 不进分屏（isApplink 守卫，专属卡直接「打开」拉客户端）。
  能内嵌的站点仍走 iframe 不变。信任注记：不能 noopener（要握 close/focus
  句柄），预览页理论上可 tabnab opener——信任边界同 item.open（都是自己
  丢进池子的链接）
- **v2.4.1→v2.5 WebView2 原生壳（方案 A）**（2026-08-06）：新增
  `taglens_shell.exe`——win32 窗口装**两个 CoreWebView2**：主视图 = taglens
  web UI，预览视图 = **顶层浏览上下文**（三层墙全部失效）。初版做成
  左右分栏 + 分隔条 + 原因卡上点按钮打开。
- **v2.5→v2.5.1 预览直接开在内容区 + 退役老入口**（2026-08-06 当天用户反馈
  三连，当前形态）：
  - **去掉右栏与卡片仪式**：分栏形态下选中链接还要经过「已在右侧预览打开」
    的中间卡，多此一举。改成 web UI 量出内容区占位元素 `#pvHost` 的矩形
    （物理 px，`getBoundingClientRect × devicePixelRatio`），随
    `{op:'preview',url,rect}` 发给壳，壳把预览视图 put_Bounds **盖在主视图的
    这块矩形上**——选中即打开、无探测无卡片，就是"在中间打开"。矩形变化
    （拖侧栏/缩放窗口）由 `#pvHost` 上的 ResizeObserver 补发
    `{op:'preview.rect'}`；选中非链接条目/ESC → `{op:'preview.close'}` 收起
    （否则会盖住图）；`{op:'preview.reload'}` 重载。壳的 gutter/split 全删。
  - **白屏防御**（初版实测右侧一片白的修复）：预览控制器创建时就给**真实
    bounds**（隐藏但绝不零尺寸——零尺寸会让渲染器休眠，再显示可能一直白）；
    两个视图 `Controller2::put_DefaultBackgroundColor` 设主题深色；预览挂
    `NavigationCompleted` → 写日志 `pvnav: ok/FAILED(err=N)` + PostWebMessage
    回报 web，失败弹 toast（错误码），不再白屏干瞪眼。
  - **老入口退役**：删 `start_taglens.cmd`，壳是唯一产品入口（自动拉起
    server）；index.html 的 bootWarn/连接卡文案同步换。纯浏览器直接访问
    127.0.0.1:8787 仍可用（iframe + 命名弹窗兜底逻辑保留，不再宣传）。
  - **登录态注记：WebView2 的 profile（`.webview2/`）与日常 Edge 隔离，
    首次预览要在预览里登录一次（之后持久）**——平台限制（WebView2 不能共用
    Edge 用户 profile）。若某站点白但 pvnav ok，多半是要登录/SSO 空白页。
- **v2.5.1→v2.5.2 修「预览盖不出来」**（2026-08-06 用户实测反馈，当前形态）：
  v2.5.1 的内容区覆盖在真机上从未显示过——**两个 windowed CoreWebView2 是
  同级子窗，Z 序与控制器创建顺序无关（实测后建的预览子窗排在主视图下面）**。
  put_Bounds / put_IsVisible / 导航全部成功、pvnav 全绿、web 发来的矩形也
  正确，但预览被主视图整个盖住；主题深色打底 ≈「选中链接右侧一片黑」。
  修法：控制器不暴露自己的子窗 HWND，创建回调里用**探针尺寸法**认领
  （临时 put_Bounds 123×97 怪尺寸 → 按 GetWindowRect 匹配直接子窗 →
  layout() 恢复），预览子窗在创建时 + layout() 可见分支里
  `SetWindowPos(HWND_TOP)`（点击主视图不会抢回 Z 序，实测）。
  顺手新增诊断钩子：`--pvtest <url>` 起壳 2.5s 后自动盖一次预览
  （不点 UI 验原生链路），日志加 `z[...]` Z 序快照与 preview 矩形值。
- **v2.5.2→v2.5.3 修「Z 序对了还是黑」**（2026-08-06 用户复测反馈，当前形态）：
  Z 序修完 gerrit 依旧一片黑——预览其实**在顶层且在渲染，但页面本身空白**
  （body 透明 → 透出深色默认背景，与主题同色，肉眼看=没显示）。CDP 挂进
  预览页取证：`SyntaxError: Identifier 'gc' has already been declared`
  （gr-app.js 第 0 行，解析期），页内 `window.gc` 是 `[native code]` 且
  configurable:false = V8 `--expose-gc` 签名。**WebView2 宿主端
  （edge_embedded_browser，msedge.dll 硬编码，非实验下发）给每个渲染进程的
  js-flags 追加 --expose-gc**，全局名 gc 被占成受限属性，PolyGerrit 压缩
  bundle 顶层 `const gc` 直接编译失败、SPA 不启动；普通 Edge 无此标志所以
  「浏览器能开、壳里黑」。`--no-expose-gc` 压不住（注入方并进我们值的
  **后面**，V8 后者生效，实测 `--js-flags="--no-expose-gc --expose-gc"`）；
  解法 = **`--js-flags=--expose-gc-as=__wv2GcShim`**：V8 语义里开关归
  expose_gc、全局名归 expose_gc_as，它们的开关 + 我们的改名 → `gc` 让位。
  经 `WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS`（wWinMain 里 SetEnvironmentVariableW
  追加，不覆盖用户已设值）注入。未登录时 gerrit 对私有 change 回 404 权限卡
  属正常，预览里 SIGN IN 一次即持久。
- **v2.5.3→v2.6 主区域收窄成一条杠 + 力导向图**（2026-08-06 用户两连反馈，
  当前形态）：
  - **CCD 式紧凑导航栏**：删掉条目大头部（图标盒+两行标题/meta+主按钮）与
    链接视图的「原生预览 · url · 刷新」状态行，合成一条 34px 的杠——类型色
    空心点 + 单行标题（meta 全进 title 提示）+ 右侧 刷新(仅链接)/打开/⋯/✕
    小按钮。`#webStatus`、`.web-note`、`kindIcon/ICONS` 一并退役；
    `#webBlocked` 的 inset 顶到 0。预览矩形因此更大，pvHost 的
    ResizeObserver 自动把新矩形发给壳，不用动原生侧。
  - **图重写成 Obsidian 式力导向**（原分层+重心排序的"僵"版退役）：斥力
    （O(n²)，>600px 截断）+ 弹簧（标签-标签 110 / 标签-条目 62）+ 向心 +
    阻尼；位置按透镜缓存在 `ui.gpos`，增量刷新只把新点撒到已有邻居旁
    再松弛，老点不跳；初始撒点用 label 哈希（确定性，同数据同布局）。
    **条目一律画出来**，「条目」复选框删除。配色收敛：哑光灰 + 悬停/聚焦
    accent；缩得远标签淡出（applyVb 按视觉字号算 `--lblo`）。边换直线 line。
- **v2.6→v2.7 图活化 + 外部协议转发 + 小飞书面板**（2026-08-06 用户三连
  反馈，当前形态）：
  - **图从"算完再画"改成活体**（用户嫌僵）：力模拟挂 rAF 逐帧跑（`GG` 全局
    活体 + `gHeat/gLoop`），加载时看得到聚拢，**拖节点邻居弹性跟随**（拖点
    钉住 fixed、`gHeat(.55)` 加热，松手 `.25` 回弹收敛）；能量+温度都低时
    自动停帧；**视图隐藏只停帧不销毁**（坑 H：预览面板 document.hidden 恒
    true、rAF 不触发——守卫只看 `#viewDag.hidden`，页面级隐藏交给 rAF 自
    暂停）。取景前全新图先同步跑 60 拍（`gSyncTick`）防止对着撒点环取景。
    **标签=暖橙（--g-tag）、条目=哑光灰，一眼可分**；悬停节点 CSS `r` 过渡
    平滑放大（`--r` 变量 + calc）。144Hz 屏上聚拢约 1.6s 跑完。
  - **applink「打开」调查（结论：客户端问题，非 taglens）**：本机私有化
    飞书对二次启动的 `--open-url` 深链**一律静默吞掉**——`feishu://`、
    `lark://`、租户域（arashivision.feishuapp.cn/applink，浏览器走会撞
    SSO 设备验证）、直接命令行四种形态实测全部无效。item.open 维持开
    https 原链（浏览器兜底）。**我们侧真 bug 已修**：预览 WebView2 里页面
    发起的 `feishu://` 等外部协议导航之前石沉大海（验证页「打开客户端」
    按钮点了没反应）——壳挂 `NavigationStarting` 拦非 http(s) 导航、
    取消并 ShellExecuteW 转交系统（日志 `pvnav: external scheme -> os`）；
    顺带 `NewWindowRequested` 原地导航（预览里 target=_blank 不再丢）。
  - **小飞书面板（替代「从飞书导入」入口）**：侧栏动作改「☴ 飞书」→ 主区域
    `viewLark`（`ui.mode` 定无选中时的底视图；当时取值 dag|lark，**v2.9 起图搬进
    侧栏，取值变 idle|lark**）。左会话列表
    （chat-list / 关键词 chat-search，搜索框 400ms 防抖）+ 右消息流
    （`lark.chatmsgs`，CLI 已渲染好 sender 名/时间/卡片文本，服务端
    `strip_card_markup` 拆 `<card title>` 壳保留换行）+ 底部发送
    （`lark.send` → messages-send）。**实时 = 前端轮询**：消息 20s、会话
    列表 120s，只在面板可见时跑（showView 切走即停），服务端零后台线程的
    不变量没破。消息里 markdown/裸链接 linkify，点击走新 op `sys.open`
    （ShellExecuteW 开默认浏览器）。**单条消息 / 整个会话可「收进池子」**
    （前端拼 candidate 走 item.addmany 的 ext 幂等老路：`lark-msg:om_…` /
    `lark-chat:oc_…`）。防泄密群（API 231203 拒读）给人话降级卡，仍可发。
    旧的批量导入对话框保留，入口挪到面板右上「批量导入…」。
- **v2.7→v2.7.1 五连修**（2026-08-06 用户反馈，当前形态）：
  - **飞书授权链路**：设备验证墙（「无法完成当前操作…立即授权」）出现在
    原生预览里时按钮点了没反应——补 `add_FrameNavigationStarting`（授权页
    常用 iframe.src=feishu:// 拉客户端，之前只拦了顶层导航）。实测走通后
    发现更好：预览 profile 的 OAuth 同意页一点「授权」全流程直达业务页，
    **不再需要跳客户端**（设备信任是机器级的，一次授权全局生效）。顺手把
    **lark-approval 条目接进原生预览**（`webPreviewable()`：url 一律 +
    审批的 feishuapp https 页；其余 lark 条目 ref 是 applink 维持信息卡）
    ——审批直接在 taglens 里看/办。
  - **预览盖住弹层**：原生预览是系统窗口永远压着 DOM——`preview.veil/
    unveil` 消息对（put_IsVisible 开关，不导航不丢页面状态）；前端
    `shellVeilSync` 由 MutationObserver 盯 7 个弹层的 hidden 属性，任一
    打开即掀帘、全关即放下（挂在 wireShell 里；shellSync 收起/新开时复位
    veiled 标志防错位）。
  - **消息 markdown**：`mdLark()` 迷你渲染器（先转义再上标记）：标题/列表/
    引用按行 + 粗体/行内代码/md 链接/裸链接行内；链接点击统一 sys.open。
  - **右键**：网页默认右键全局屏蔽（input/textarea 放行留粘贴）；消息行
    右键出专属菜单（复制文本/打开链接/复制链接/收进池子/在飞书打开）。
  - **消息缓存 + 可视预取**：LRU 20 会话（Map 保序当 LRU），切会话缓存
    先上屏再后台刷新（stale-while-revalidate）；IntersectionObserver 喂
    可视会话进预取泵（1 并发、60s 内不重拉、防泄密群 10 分钟退避）——
    实测缓存/预取命中后切会话 10-16ms 出消息（对比冷加载 ~1.5s）。

- **v2.7.1→v2.8 六连修**（2026-08-06 深夜用户反馈，当前形态）：
  - **飞书文档授权全链路打通**：预览里 wiki/docx 的三层墙逐一破掉——
    ① OAuth 同意页（上轮已通）；② L4 文档「禁止预览/去处置」→ window.open
    的 security.feishu.cn 设备可信挑战页由 NewWindow 处理器原地接管；
    ③ 其上「立即授权」发 `lark://…/client/security/bind_device?challenge
    [nonce]=…`（带一次性挑战码，客户端**真的处理**这种深链，与被吞的裸
    applink 不同）→ 壳转发后 **revealHandlerWindow**（按 HKCR\<scheme> 解析
    处理进程 exe → 找其带标题窗口 restore+SetForegroundWindow——壳有用户
    点击的前台权，客户端的授权确认不再藏在任务栏后面）→ 飞书弹「账号安全
    中心·授权操作通知」，用户确认后刷新即读。**「点了没反应」的真相 =
    没有前台权的授权弹窗**。
  - **全自动导入**：飞书面板右上的「批量导入…」按钮退役（**注意：新条目对话框里
    的入口还在，且是待办/日程的唯一入口——见 §11 第 2 条**）。`lark.chats` op（chat-list
    `--sort active_time --types group,p2p`，含单聊按活跃排序 + page_token
    翻页）：会话列表滚到底自动翻页（实测 40→74）、↻ 手动刷新、120s 定时
    按 id 合并第一页；`lark.chatmsgs` 带 page_token/has_more：消息向上滚
    到顶加载历史（前插并把视口钉在原消息，实测 30→60 不跳）、20s 轮询按
    id 合并新消息不清历史；缓存条目连游标一起存取。
  - **会话也能入池**：会话行右键菜单（收进池子/在飞书打开/刷新此会话），
    pinLarkChat 参数化。
  - **右键彻底自定义**：输入框也不再放行默认菜单——右键出 粘贴/复制/剪切/
    全选（壳给 127.0.0.1 放行 clipboard-read 权限，PermissionRequested
    ALLOW，粘贴不弹权限框）。
  - **圈圈去色**：条目/会话行的 .pring 一律中性灰（--faint），只有状态带色
    （过期红、激活 accent）；类型色只留头部小点。
  - **链路图进侧栏页签**：池子头改 CCD 式整行三段单选 平铺/标签/链路图
    （「池子」字样与计数退役）；图只在「链路图」页签渲染（点标签聚焦其
    链路），平铺/标签页签下点标签出信息卡、**双击不再进图**；无选中时
    平铺/标签显示 idle 空态（透镜名水印）；视图切换 .vin 入场 tween。
    `ui.view` 取值 flat|tree|dag，dag 下池子列表按平铺渲染。

- **v2.8→v2.9 三连修**（2026-08-06 用户反馈，当前形态）：
  - **链路图彻底变成导航栏**：上一轮的图仍占着右侧大窗格（`#viewDag`），
    这轮把 svg **移进侧栏**（`#graphWrap` 就地替换 `#poolWrap`），
    `#viewDag`/`#watermark` 删除——图和「标签」页签地位完全对等，右边永远
    留给内容。随之而来的三个真问题：
    ① **字在 230px 宽的侧栏里看不见**——半径/线宽/字号本来是 svg 单位，
    缩放一放大就糊。改成 **屏幕恒定**：`--sc = viewBox.w / svg.clientWidth`，
    CSS 全写 `calc(base * var(--sc) * 1px)`，于是缩放**只把点之间拉开**
    （Obsidian 手感），点和字始终是那么大。
    ② **团子只占 40% 高**——`vbFor` 补白从 40/30/50 收到 24/16/14、
    `MINW` 380→150；且 `fit()` 原来只在渲染那一刻取一次景，而力学还要再跑
    几百帧才收敛：加 `GG.autoFit`，**gLoop 停帧那一拍再取一次景**。
    ③ **圆团子塞不满竖条**——向心力改成**各向异性**：`GG.ar =
    clientWidth/clientHeight`，竖向向心力乘 ar（侧栏 ar≈0.65 → 竖向松 35%），
    团子自己长成侧栏的长宽比。`ResizeObserver(#graphWrap) → reframe()`
    保住用户的取景中心和缩放、只追平长宽比；比例变化 >0.04 才重新长开。
  - **双击聚焦 / 单击开条目**（`gTap` 200ms 延后 + `dblclick` 抢占）：
    - **双击任意点** = `graphFocus`：`GG.fset` = 它+直连邻居，聚焦组向心力
      .012→.05（**tween 到中心**），无关点被赶到 `GG.ring` 那一圈
      （ring 跟着取景框走：`hypot(vb.w,vb.h)*.38`，**淡出退到四周**而不是
      飞到宇宙外），CSS `.faded` 0.5s 过渡；镜头 `GG.camT=75` 帧 lerp 跟拍
      （不能用收敛判据，聚焦簇会一直微动）。面包屑「← 全部 | 名字 · 相连 N」。
    - **单击非标签点** = `focusItem`（右边直接开那一项）；**单击标签点** =
      粘性簇高亮。`focusItem` 在 dag 模式下只刷选中态，**不重建图**。
    - **孤点也画**：图是导航栏了，没挂标签的条目再不画就永远点不到。
  - **飞书条目定位到真实会话/消息**（不再给模板信息卡）：`renderInspector`
    的 `lark-chat`/`lark-msg` 分支走 `showLarkItem`——会话 id 从 `ext`
    （`lark-chat:oc_…`）取，老条目/无 ext 的按名字 `resolveChatId` 反查
    （本地列表 → `lark.chats{query}`）；消息条目的会话 id 存 **`meta.chatId`**
    （本轮起记，`meta` 是 `map<string,string>`，后端零改动），拿到会话后
    `huntMsg` **最多往上翻 8 页**找那条消息，命中则 `.hit` 描边 + 一次性
    `.flash` + `scrollIntoView({block:'center'})`。
    **坑**：`loadOlderMsgs` 尾巴上的「视口钉在原消息」会把刚滚过去的位置
    按回去——正好翻出目标的那一次要**跳过钉视口**（`hadHit` 判据）。

- **v2.9→v2.10 链路图在窄侧栏里真正好用**（2026-08-07 用户反馈，当前形态；
  **只动 `web\`**，C++ 侧一行没改）：v2.9 把图搬进侧栏时只解决了「字看得见」，
  真实使用形态（两百多像素宽的竖条）暴露出四件事：
  - **点不中、鼠标锁不住** → 命中区从「可见圈 + 4.5px 透明描边」（条目点实测
    半径 7.5px）换成**每个节点垫一块透明 `rect.ghit`**，半径 `min(rb+8, 15)`
    屏幕 px（条目点 3→11px，实测 10px 处仍命中、13px 处让开邻居）。用 rect
    不用 circle 是为了不被那一堆 `.gnode … circle` 的 fill / r 规则波及。
    名字也改成可点（窄栏里它是最大的目标），**淡出的点交出事件**
    （`.faded` 三处一起关 pointer-events，见坑 U）——「指针老锁到背景点上」
    的另一半原因。悬停熄灭延后 90ms，两个挨着的点之间移动不再闪整图 dim。
  - **一团卡在中间、上下利用率极低** → 两处根因：
    ① 各向异性向心力用的是 `ar` 的**一次方**。各向异性简谐阱里一堆互斥的点，
    平衡半轴满足 `Rx/Ry = √(ky/kx)`；想让团子长成画布的长宽比得 `ky = kx·ar²`，
    只乘一次 `ar` 的话团子长宽比只有 `√ar`——偏宽偏矮，取景时竖向必然补白。
    改成 `GG.ar2 = ar²` 后团子自己长成侧栏的比例。
    ② `vbFor` 的补白是**固定 svg 单位**，图小的时候常数就成了主要成分
    （v2.9 实测团子 151 单位、补白 76 单位＝50%）。点和字都是屏幕恒定尺寸，
    补白当然也该是——改成按目标屏幕边距**反解** viewBox
    （`vb.w = raw.w / (1 - padPx/W)`，因为 `sc = vb.w / W`），面包屑条露头时
    顶部再让开 28px。合起来：259×581 的窄栏里竖向填充 **40% → 93%**。
    顺带名字截断长度跟着栏宽走（允许占 42% 栏宽），边上的点名字不再被裁半截。
  - **聚焦看不到子标签底下有什么** → `focusSetOf` 换成三档的 `focusTiersOf`：
    核心（`.gcore`）/ 一圈直连邻居（原样亮）/ **二圈 = 沿 `state.childrenOf`
    往下的全部后代（`.gsub`，浅一档 opacity .5）** / 其余 `.faded`。二圈也算进
    `GG.fset`，所以向心力和镜头取景都把整棵子树带到中间，而不是当无关点赶走。
    面包屑变成「名字 · 相连 N · 子项 M」。
  - **退出聚焦只有「← 全部」一个出口** → 空白处双击直接回全图
    （`graphUnfocus()` 抽出来，按钮 / 双击空白 / ESC 三条路共用）。
  - **新增连线模式**：把一个节点归到某个标签底下 = 加一条
    `edge.add {child, parent}`（父端必须是标签是库层硬约束，所以模式下
    非标签点变淡、标签点亮起当目标；成环由后端拒绝并 toast 报环路径）。
    两条入口：节点右键「连线…」，或**按住快捷键（默认 Alt，可改）**；
    两种手势都收：拖到标签上松手，或起线后再点一下标签。会话期间鼠标事件在
    **window 捕获阶段**接管并停传播，节点拖拽和画布平移都不会被误触发。
    快捷键设置放在**图上右键空白处**的菜单里（顺带收了「← 返回全部 / 适应视图」
    ——在这之前右键空白是没反应的）。
    **踩到的设计坑**：一开始预备态和会话中共用一套样式，条目点一律
    `pointer-events: none`——结果**源点选不了**（要连的十有八九就是个条目）。
    拆成两态：`.linkmode` = 预备态（标签亮起、条目压暗一档但仍可点）、
    `.linkmode.linking` = 源点已定（条目才彻底淡出并交出事件）。

- **v2.10→v2.11 八连改**（2026-08-07 用户反馈；**本轮动了 C++**，要重编译）：
  - **飞书消息渲染修到位**（用户拿「任务指南」那条举的例）。探针取证是这轮
    最值钱的一步——不看真实 payload 全是猜：
    - 那条消息的真身是 `<p>…</p><p>…</p>` 包着 markdown。服务端
      `strip_card_markup` **把 `<p>` 直接吃掉且不补换行**，四段挤成一行。
      改成「块级标签 → 换行」（开标签只在当前行非空时断行、闭标签一律断行，
      所以 `<p>A</p><p>B</p>` = `A\nB` 而 `<p></p>` 是有意的空行），
      顺手解码 HTML 实体。
    - 链接文字里嵌了方括号（`[Feature[#1]: …](url)`），前端 `mdLark` 的
      `\[([^\]]+)\]` 在第一个 `]` 就断了 → 整条链接渲染失败。`mdLark` 行内
      部分**重写成手写扫描器**（`inlineLark`），数括号深度，嵌套多少层都吃得下；
      顺带处理 `![](img_key)` 图片、`@名字(ou_…)` 只留名字、
      `[Chat card: oc_…]` 换成群名 chip（可点，切过去）、`---`、`·` 列表、
      飞书表情 chip。**「先转义再上标记」这条安全底线没破**。
    - **图片真的画出来了**：服务端以前把 image 消息压成 `[图片]`，**key 丢了**。
      现在保住 key（`![图片](img_…)`），新增 op **`lark.resource`**（锁外）走
      `lark-cli im +messages-resources-download` 落到 `assets/lark/<key>.png`，
      **磁盘缓存命中就一次网络都不打**；前端只拉可见的（IntersectionObserver
      喂串行队列）。`/assets/` 路由放开**一层** `lark/` 子目录（其余照旧拒绝）。
    - 群里几乎全是 `interactive` 卡片，现在画成「标题条 + 正文」的卡片形态。
  - **飞书条目预热缓存**：`refresh()` 后把池子里 lark-chat/lark-msg 指向的会话
    提前拉进 `lkCache` 并**置为常驻**（不参与 LRU 淘汰，上限 20→40）；消息条目
    连「往上翻到那一页」一起预热（`warmHunt`）。再落一份到
    `localStorage['tl.lkcache']`，reload 后先上屏再后台刷新。实测点池子里的
    消息条目 **~1.5s+翻页 → 50ms 内出消息且已滚到那一条**。
  - **图：按类型分形状**。圆=文字/标签、菱形=链接、方=文件、圆角方=图片、
    **空心环=飞书**；配色用现成的 `--k-*` 但都往哑光灰 mix 一档（不变彩虹糖）。
    形状用归一化 `<path>` + CSS `scale(--rb × --sc)`，和圆点一样屏幕恒定。
    悬停提示首行名字、次行**类型**（标签额外报「直接挂 N 项 · 子树 M 项」）。
  - **图：标签主次按分量**。`weight` = 子树里挂着的非标签条目数（去重），
    半径 `4.5 + 7√(w/wmax)`（封顶 11.5px，不会大过头），颜色按比例往
    `--acc-hi` mix 最多 42%。**建好节点隔一帧再写终值**，`r`/`fill` 的过渡
    才会真的播出来（直接写终值是没有 tween 的）。
  - **图：Ctrl+单击折叠标签**（修饰键可改）。折起来的标签整棵子树不画；
    被藏的点若还挂在子树外的另一个标签 P 下，就补一条 **P—折叠标签的虚线
    合成边**（按 P 去重，title 写「经由 N 个被折叠的条目」）——用户要的
    「子节点同属别的标签就把那个标签和这个标签连起来」。折叠态标签换成虚线
    外圈 + 数字角标。折叠状态**按透镜**存 localStorage。
  - **侧栏底部管理横栏 + 设置台**（照 CC desktop）：底栏 = 身份（taglens +
    宿主/端口）+ ⌄，右侧搬来顶栏的 ◐ / ? 再加 ⚙；点横栏**向上**弹菜单
    （`openMenu` 加了 `{up:true}` 分支）。设置台是左搜索+分组导航、右滚动内容：
    通用 / 外观 / **快捷键** / 链路图 / 飞书 · 存储 / 关于。
  - **全局可重绑快捷键**：`KEYMAP` 注册表（12 项）+ 中央 keydown 分派器
    （事件规范化成 `Ctrl+Shift+K` 再查表；输入框里不触发），用户改动存
    `localStorage['tl.keys']`。设置台里点按键框录制、**撞键给提示不静默覆盖**、
    每项「恢复」+ 整节「全部恢复默认」。图上那两个**修饰键型**绑定
    （连线 / 折叠）也收进同一节，且互相排他（撞了自动把另一个让开）。
  - **平铺/标签视图拖拽**：标签视图拖到标签组行 = 改挂（`tag.apply` 新父
    + `edge.del` 旧父），**按住 Ctrl = 只加不删**（复制一份，原标签不动）；
    拖到两行之间 = 调顺序。顺序存 `meta.ord`（间隔 1024，插入取中值，挤不下
    才整组重排），为此新增 op **`item.setmeta`**——**合并语义**，只动请求里给到
    的 key，否则整块替换会把飞书条目的 `chatId`/`sender` 连坐清掉。
    排序读 `ord` 优先、没有的退回「创建时间倒序」。

## 3. 代码地图

```
taglens\
  include\taglens\taglens.hpp   ★ 纯头 C++26 库：全局 item 池(含 meta) + 按 system 的蕴含边
                                  ensure_tag/find_tag/find_by_ext；父端必须是标签；环检测报路径
  src\
    json.hpp        JSON DOM + P2996 反射 struct↔JSON（字段名即成员名；map<string,string> 原生支持）
    proc.hpp/.cpp   子进程捕获：CreateProcessW(UTF-8→UTF-16) + Job(KILL_ON_JOB_CLOSE) + 超时杀树
    migrate.hpp     纯函数迁移：v1→v2 + strip_as_edges + enforce_tag_parents
                    + v3→v4 合边 + v4→v5 退役旧透镜（单测覆盖）
    app_error.hpp   app::app_error —— 抛出去的 what() 直接上 toast，一律写人话
                    （原来住在 tasks.hpp 里；v2.14 删掉任务后独立成文件）
    sync.hpp/.cpp   飞书导入 5 个纯解析器（填 meta）+ fetch_lark + url 探测
                    （parse_probe_headers 纯函数 + probe_url 走 curl）
                    + fetch_lark_doc/parse_lark_doc（v2.14：文档正文，见 §7）
    http.hpp/.cpp   winsock HTTP server，只绑 127.0.0.1，一连接一线程
    main.cpp        op 分发 + /api/asset(贴图) + /assets 静态 + item.open(ShellExecuteW)
                    + 启动迁移/修复 + 静态文件服务；无后台线程
    shell.cpp       ★ WebView2 双视图原生壳 ★产品入口：win32 + 两个 CoreWebView2
                    （预览视图按 web 发来的矩形盖在内容区）+ WebMessage 协议
                    + 按需拉起 server + pvnav 诊断（见 §2 v2.5.1）
  third_party\webview2\   官方 SDK 三件套（WebView2.h / x64 WebView2Loader.dll /
                    LICENSE，nupkg 1.0.2592.51 抽出）——header 直接可编，dll 运行时加载
  build_shell.cmd   壳的一把梭构建（flags 同 build.cmd + -municode -mwindows；
                    顺手把 WebView2Loader.dll 拷到 build\）
  tests\
    tests.cpp        库+应用层单测（罐头数据不打网络）→ ALL TESTS PASSED
    e2e_journey.py   端到端（打运行中的服务；默认不碰飞书，--with-lark 走真实 lark-cli）
  web\               无框架 vanilla 三件套（无 CDN，离线可用）
    index.html       布局骨架 + 全部对话框
    style.css        主题 token（:root=dark, [data-theme=light]）+ 全部组件样式
    app.js           全部逻辑（见 §8）
  build.cmd          裸 g++ 一把梭 + 跑单测（无 cmake 兜底）
  CMakeLists.txt     ≥3.28 + ninja；导出 compile_commands.json 给 clice
  （start_taglens.cmd 已随 v2.5.1 删除——壳自动拉起 server，老入口退役）
  taglens_data.json / taglens_tasks.json / assets\   运行期数据（gitignore）
  taglens_shell.log  壳日志：pvnav 导航结果 / preview 矩形 / z[...] Z 序快照
  .debug\ .debug2\   调试实例的数据副本 + 调试工具（gitignore，见 §9）
```

规模（改代码前对量级有个数）：`taglens.hpp` 730 · `main.cpp` 664 · `shell.cpp` 741 ·
`sync.cpp` 555 · `json.hpp` 531 · `migrate.hpp` 217 · `tests.cpp` 496 ·
`app.js` 3672 · `style.css` 1006 · `index.html` 337。前端占一半以上——大多数需求
（含 v2.6 以后的每一轮，v2.10 更是**一行 C++ 都没动**）只动 `web\`，
**改前端刷新即生效，不用重启服务**。

**线程模型**：accept 循环每连接一线程；一把 `mu` 守护 store/tasks。慢 op
（`lark.fetch`、`url.probe`——子进程/网络）在**锁外**跑且不改状态；其余 op 短锁
顺序执行，按 `op_effects` 决定落哪个盘（原子写：tmp+rename）。

## 4. 库 API 速览（`taglens::store`，详见头文件注释）

```cpp
// 透镜
create_system(name, activate=true) / rename_system / fork_system(只复制边)
set_archived / delete_system(只删边) / set_active / active / find_system / systems
// 池子（全局）
add_item(label, ref="", kind="", note="", ext="", meta={}) / rename_item
update_item(id, ref, kind, note)     // 在用标签禁止改 kind（会孤儿化边）
set_meta / delete_item(连带所有系统的边) / find_item / items
find_tag(label) / ensure_tag(label)  // 只认 kind=="tag"；find-or-create
find_by_ext(ext)                     // 导入幂等
// 边（第一个参数是 system id；父端必须是标签）
add_edge(sys, child, parent, source="human", confidence=1)  // 成环即抛，报路径
remove_edge(sys, child, parent) / edges_of(sys)
// 解析/查询（按系统，作用于全池）
effective_tags(sys, id, opt) / effective_all(sys, opt)
query(sys, expr, opt)  // 空格AND · OR · - · "精确" · *通配 · name: · has:ref
                       // is:tag(=kind) / is:item / is:tagged / is:untagged
                       // opt: asserted_only（滤 model:* 边）/ min_confidence
// 持久化（库无 I/O）
to_snapshot()  // version=3   /  restore(snapshot)  // 丢弃悬空引用与非标签父的边
```

错误分轨：非法输入抛 `tag_error`（中文人话）；内部不变量用 C++26 contracts。

## 5. HTTP API / op 清单

`GET /api/state`：`{version:2, active, systems[], items[](含 meta/tags直接/effective闭包),
edges[](激活透镜, 无kind字段), tasks[]}`。
`POST /api/op` body `{"op":...}`，出错 `{"ok":false,"error":"人话"}`：

| op | 说明 |
|---|---|
| `item.add {label,ref,kind,note,meta?}` → `{id}` | |
| `item.addmany {items[]}` → `{added,updated,ids}` | 按 ext upsert；刷新 label/ref/meta，**note 留给用户** |
| `item.rename / item.update {id,ref,kind,note} / item.delete {ids[]}` | |
| `item.setmeta {id,meta{}}` | **合并**语义：只动给到的 key，空值=删该 key（整块替换会把飞书条目的 chatId 连坐清掉）。拖拽排序的 `meta.ord` 走这条 |
| `item.open {id}` | ShellExecuteW 打开 ref（本机个人工具的信任边界） |
| `tag.apply {items[],label,source?,confidence?}` → `{id,applied,errors[],replaced[]}` | 批量；只解析/创建标签；items 可为空=只建标签；重复静默跳过，成环/被更具体标签挡住都进 errors；**`replaced` 是这一次顺手取代掉的上级标签名**（v6） |
| `edge.add/del {child,parent,...}` | 激活透镜；父端必须是标签 |
| `query {expr,assertedOnly?,minConfidence?}` → `{ids}` | |
| `lens.add {name,items[]?}` → `{id,added}` | 新建过滤器（可带初始成员） |
| `lens.rename {id,name}` / `lens.del {id}` / `lens.move {id,before}` / `lens.activate {id}` | `activate` 传空 = 「无」看全部 |
| `lens.additem {id,items[]}` / `lens.delitem {id,items[]}` | 增删过滤器成员（幂等） |
| `lark.fetch {what,query?,days?}` → `{candidates[]}` | **锁外**；what=todo/events/chats/msgs（导入对话框用） |
| `lark.chats {query?,page_token?}` → `{chats[],page_token,has_more}` | **锁外**；小飞书面板会话列表：空词=活跃降序全量（含单聊），有词=服务端搜索（仅群聊，接口限制） |
| `lark.chatmsgs {chat,page_token?}` → `{msgs[],page_token,has_more}` | **锁外**；一页 30 条，新的在前；`page_token` 翻更旧一页（防泄密群整体报错，不是空列表——见坑 Q） |
| `lark.resource {msg,key,type}` → `{path,cached}` | **锁外**；消息里的图片/文件 → `assets/lark/<key>[.png]`，**磁盘缓存命中则零网络**；key 只许 `[A-Za-z0-9_.-]`（要拼进路径，防穿越）；落盘目录跟着服务的 `assets_dir` 走，回给前端的是 URL 形态 |
| `lark.send {chat,text}` → `{ok}` | **锁外**；发纯文本（qarg() 丢内嵌双引号、% 有 cmd 展开风险） |
| `lark.doc {url}` → `{title,content,docId}` | **锁外**（几秒）；`docs +fetch --doc-format markdown`。url 里的 `#fragment` 必须先剪掉，否则 CLI 把它当 block range、只回一小段 |
| `lark.restartclient` → `{killed,exe}` | **锁外**；`taskkill /F /IM Feishu.exe` + 重新拉起（exe 从注册的 `feishu://` 处理程序解析）。客户端不再处理深链时唯一有效的修法，见坑 AF。**破坏性动作，界面上先弹确认** |
| `sys.open {url}` → `{ok}` | **锁外**；仅 http(s)，ShellExecuteW 开默认浏览器（消息里的链接点击用） |
| `url.probe {url}` → `{reachable,status,embeddable,reason}` | **锁外**；iframe 预览前探测 |

`/api/state` 的形状（v6）：`{version, active(过滤器 id 或 ""), base, lenses[{id,name,members,created}],
items[{…,tags[],effective[]}], edges[]}`。**`root` 字段 v6 起没有了**（那是 v4/v5
"透镜就是一个标签"时代的取景根），范围现在由前端按 `lenses` 自己算。

这几个 op（`url.probe` / `lark.*` / `sys.open`）在 `main.cpp` 的 `/api/op` 里
**走锁前的早返回分支**，压根不进 `dispatch()`；其余 op 全在 `dispatch()` 里、
短锁顺序执行，由 `op_effects` 决定落哪个盘。加新 op 时先想清楚它属于哪一半：
**要跑子进程/打网络的一律走锁外分支**（否则一次 60s 超时会把整个 UI 卡死）。

**meta 是 `map<string,string>`**（json.hpp 原生支持），所以**前端可以自定新 key，
后端零改动**——v2.9 给消息条目加 `meta.chatId` 就是这么落地的（`item.addmany`
按 `ext` upsert 时 meta 整体刷新）。反过来说 meta 没有 schema 校验，键名拼错
不会报错，只会静默丢功能。

`POST /api/asset`（原始图片字节，Content-Type 定扩展名）→ `{path:"assets/…"}`；
`GET /assets/<name>` 回读。静态文件每请求重读 + `Cache-Control: no-store`
——**改前端刷新即生效，不用重启服务**（只改 `web\` 时别重编译，白等）。

## 6. 数据与持久化

`taglens_data.json`（快照 v5）· `assets/`（贴图）。`taglens_tasks.json` 是
**v2.14 之前**的程序任务存档，程序已经不读它了（留着不删，想看历史还在）。
启动纪律：文件存在但解析失败=**拒绝启动**；启动先试写。加载顺序：
v1 检测（有 `nodes` 键）→ 备份 `.v1.bak` → `migrate_v1_data`；否则
`strip_as_edges`（JSON 层）→ 反射解析 → `enforce_tag_parents` → `restore`。
两个修复幂等，日志会打出数量。

## 7. 飞书接入与认证

一切飞书能力都是 shell out 到本机已登录的 **lark-cli**（`src/sync.cpp`，唯一起
子进程的地方），解析 JSON 后交给上层。**全部钉死 `--as user`**（这些接口拒绝
bot；lark-cli 在用户 token 刷新中途会静默回落 bot——v1 实测踩过，见坑 K）。

**A. 导入路径**（`lark.fetch`，导入对话框；解析器是纯函数、有单测）：

| what | 命令 | meta |
|---|---|---|
| todo | `task +get-my-tasks --complete=false --page-all` + `approval tasks query --topic 1` | due / group,kv（部分失败可用，双失败才报错） |
| events | `calendar +agenda --start <本地ISO> --end <+days>`（GetTimeZoneInformation 算时区偏移） | date,start,end,organizer |
| chats | 空词 `im +chat-list --page-size 50`；有词 `im +chat-search --query` | desc；ref=applink openChatId |
| msgs | `im +messages-search --query`（必填词，一页 30 条） | sender,chat,time,excerpt；ref=message_app_link |

**B. 小飞书面板路径**（v2.7 起，实时展示态；不进池子，除非用户点「收进池子」）：

| op | 命令 | 说明 |
|---|---|---|
| `lark.chats` | 空词 `im +chat-list --sort active_time --types group,p2p --page-size 40`；有词 `im +chat-search --query` | 与导入的 chats 不是同一条命令：**多了活跃排序和单聊**，最像真飞书；`--page-token` 翻页 |
| `lark.chatmsgs` | `im +chat-messages-list --chat-id … --page-size 30 --no-reactions` | 展示文本由 CLI 渲染（发送者名/时间/卡片拆文本），服务端再 `strip_card_markup` 拆 `<card title>` 壳并保留换行 |
| `lark.send` | `im +messages-send --chat-id … --text …` | 纯文本；超时 30s |
| `lark.doc` | `docs +fetch --doc <url> --doc-format markdown --detail simple` | v2.14；正文 markdown（标题在第一行的 `<title>` 里，服务端拆出来）。**url 的 `#fragment` 要先剪掉**——CLI 会当 block range 只回一小段。超时 120s |

**B2. 为什么文档正文不走浏览器**（v2.14，重要）：预览里打开 wiki/docx 会撞
**设备可信**墙，而预览的 WebView2 profile（`.webview2\`）与日常 Edge / 飞书
客户端隔离，在飞书眼里永远是一台没绑定过的新设备 → 每次都停在「立即授权」，
而且确认得在飞书客户端里人工点。那是机器级安全策略，**页面里绕不过去**
（坑 AE）。同一份正文用**用户身份的 API** 拿完全合法（用户本就有权限），
所以 v2.14 起正文自己取自己渲染，网页版只在需要交互（评论/编辑）时才切过去。
前端渲染在 `web/app.js` 的 `mdDoc()`：markdown 自己解析，CLI 残留的 DocxXML
片段走 `DOMParser` + 白名单消毒器重建 DOM（**属性一律不抄**，要用的自己造）。

**C. 身份约定**（改动这些会破坏幂等，务必对齐）：

| kind | `ext` | `ref` | meta |
|---|---|---|---|
| `lark-task` | `lark-task:<guid>` | 网页/applink | due |
| `lark-approval` | `lark-approval:<task_id>` | feishuapp https 页（**唯一能进原生预览的 lark 条目**，见 `webPreviewable`） | group, kv |
| `lark-event` | `lark-event:<event_id>` | applink | date, start, end, organizer |
| `lark-chat` | `lark-chat:<oc_…>` | chat applink | desc |
| `lark-msg` | `lark-msg:<om_…>` | message app link | sender, chat, time, excerpt + **`chatId`（v2.9 起记，定位用）** |

老条目可能**没有 `ext`**（v1 迁移来的、或早期手工建的）——v2.9 的会话定位因此
必须有 `resolveChatId(名字)` 反查兜底（本地列表 → `lark.chats{query}`）。真机
池子里就有这种条目，别假设 ext 一定在。

中文查询词安全（proc 是 CreateProcessW，不过 cmd 链路的 `quoted()` 会丢内嵌
双引号）。认证与进程环境强相关：**在正常用户环境起壳/server**（双击 exe 或
git-bash，别在奇怪的沙箱里）；token 续期失败（code=20064）→ 人工
`lark-cli auth login`。授权墙/设备验证的完整链路见 §2 v2.7.1 / v2.8 与坑 P。

## 8. 前端导览（web/app.js，约 5500 行）

- **状态**（全都是模块顶层的 `const` 对象，**没有框架、没有响应式**——改完状态
  自己调 render）：
  - `state`：/api/state 的原样快照 + `itemById/childrenOf` 索引（`lenses` 是
    一串标签 id；v2.13 起没有 systems，v2.14 起没有 tasks）。
  - `ui = { view(flat|tree|dag，进 localStorage), focus(选中的条目 id →
    主区域), gfocus(图里双击聚焦的点), mode('idle'|'lark'，无选中时主区域放什么),
    docMode('read'|'web'，飞书文档看正文还是看网页),
    ftext, ftags[], fids, expanded(Set 树展开)/expandedInit, vb(图视口),
    gpos/gposSys(按透镜的节点位置缓存) }`。
  - `lk`：小飞书面板的全部状态（会话/消息/游标/轮询计时器/`hit,hitAt,forItem`
    定位态）+ `lkCache`（LRU 20）。
  - `probeCache`：url.probe 按条目缓存，改链接/刷新时清。
  - 持久化在 localStorage 的只有偏好和缓存：`tl.view` / `tl.sidew` /
    `tl.showTags` / `tl.docmode` / 主题 / `tl.doc.<url>`（文档正文缓存）。
    **其余状态刷新即丢**（含图的取景与聚焦）。
- **渲染管线**：任何 op 后 `refresh()`（拉全量 state → renderAll）。
  `renderAll = renderSide + renderPool + renderInspector + renderDatalist`。
  单击选中走 `reflectFocus()` 只翻 class（保滚动位置），不重建列表。
  列表重建包在 `flipList(box, build)` 里（FLIP：量 data-fid 直接子元素）；
  标签组开合、分区折叠**不走重建**，直接翻 class 让 grid 过渡播。
- **交互约定**：单击=选中；双击=打开（item.open）；右键或行尾悬停「⋯」=菜单；
  打标签走右键「标签 ›」子菜单（飞书逻辑：勾选切换不关菜单，`tagSubFor`/
  `parentSubFor` 是生成器）；标题溢出的行悬停跑马灯（`wireMarquee`）；
  侧栏拖宽 `wireSideResize`；ESC 链：菜单→连接卡→对话框们→清选中。
- **过滤两级叠加**（`visibleItems()`）：`ui.ftext` 在**前端**匹配
  label/ref/note/meta 值/类型名（`matchText`）；`ui.ftags`（点标签 chip）拼成
  `query` 表达式发后端、把结果落进 `ui.fids` 这个 id 集合——**闭包传递由后端算**，
  前端只做集合过滤。过滤生效时树视图强制全展开（只记不写 `ui.expanded`）。
  另有 `#chkShowTags`（「平铺含标签」，存 `tl.showTags`）——**默认平铺里不列标签
  条目**，找不到刚建的标签先看这个勾。
- **图**（renderGraph，v2.7 起活体力导向，**v2.9 起长在侧栏里当导航栏**）：
  标签层 + 挂着的条目 + 没挂标签的孤点**一律**画（图是导航，漏画=点不到）。
  只在「链路图」页签渲染：`#graphWrap` 就地替换 `#poolWrap`，右侧大窗格不再有图。
  - `GG` 活体 + `gHeat/gLoop`：rAF 逐帧模拟，能量低自动停帧，拖节点钉住加热
    邻居弹性跟随（wireNodeDrag，<4px 位移算点击）；视图隐藏只停帧（坑 H）。
    位置按透镜缓存 `ui.gpos` 增量不跳位；初始撒点 label 哈希（确定性）。
  - **屏幕恒定尺寸**：`applyVb` 算 `--sc = vb.w / svg.clientWidth`，CSS 里
    半径/线宽/字号全是 `calc(base * var(--sc) * 1px)`——缩放只拉开点距，
    点和字大小不变（侧栏才两百来像素宽，用 svg 单位定尺寸字会缩没）。
    名字截断长度也跟着栏宽走（`capW`，允许名字占 42% 栏宽）。
  - **命中区**（v2.10）：每个节点第一个子元素是透明的 `rect.ghit`，半宽
    `min(--rb + 8, 15)` 屏幕 px；名字 `pointer-events: auto`；
    `.faded` 的节点 / 命中块 / 名字**三处一起**关掉 pointer-events（坑 U）。
  - **取景**：`vbFor` 的补白按**屏幕像素**反解 viewBox
    （`vb.w = raw.w / (1 - padPx/W)`，v2.10；写成 svg 单位的话图一小补白就
    喧宾夺主），面包屑条露头时顶部多让 28px，再按画布长宽比收尾 + MINW 120；
    `fit()` 渲染时取一次、**`GG.autoFit` 在 gLoop 停帧那拍再取一次**
    （力学要几百帧才收敛）；`ResizeObserver(#graphWrap) → reframe()`
    只追平长宽比、保住用户的缩放。
  - **各向异性向心力**：`GG.ar = clientWidth/clientHeight`，竖向向心力乘
    **`GG.ar2 = ar²`**（v2.10 更正；乘一次方只能让团子长到 `√ar`，见坑 S），
    团子自己长成侧栏的长宽比（不然圆团子塞不满竖条）。
  - **聚焦分三档**（`gDbl → graphFocus → focusTiersOf`，v2.10）：
    `.gcore`（双击点）/ 一圈直连邻居（原样亮）/ `.gsub`（沿
    `state.childrenOf` 往下的全部后代 = 子标签底下的内容，浅一档）/
    其余 `.faded`。`GG.fset` = 前三档合集（组内向心力 .012→.05 tween 到中心，
    所以整棵子树一起进取景框），`GG.fdim` = 二圈；组外被赶到
    `GG.ring = hypot(vb.w,vb.h)*.38` 那圈并淡退；镜头 `GG.camT` 帧倒计时
    lerp 跟拍（不能用收敛判据，聚焦簇会一直微动）。退出有三条路，都走
    `graphUnfocus()`：`#graphCrumb` 的「← 全部」/ **双击空白** / ESC。
  - **单击**（`gTap`，200ms 延后让 dblclick 抢）：非标签点 = `focusItem`
    右边开那一项（dag 模式下**不重建图**，只翻选中态）；标签点 = 粘性簇高亮
    （`applyHL` 同 id 早返回，`highlight(id,false)` 熄灭延后 90ms 防闪）。
  - **连线模式**（v2.10）：`startLink / linkMove / linkDown / linkUp /
    linkHit / linkCancel` + 橡皮筋 `line.glink`；`gArmed` = 按住快捷键的预备态
    （`#dag.linkmode`），`gLink` = 会话中（再加 `.linking`，条目点这才淡出并
    交出事件）。成边走 `edge.add {child, parent}`。菜单：`graphNodeMenu(nd)`
    （节点，顶部多一条「连线…」）/ `graphBgMenu()`（空白：返回全部 / 适应视图 /
    连线快捷键 ›）。快捷键存 `localStorage['tl.linkkey']`（alt|ctrl|shift|none）。
    取消的口子：ESC / 右键 / 空白处按下或拖到空白松手 / `renderGraph()` 重建。
  - 标签橙（--g-tag）条目灰、悬停 CSS r 放大、缩远标签淡出（--lblo）；
    滚轮缩放/拖拽平移；`fit()` 在面板 0 尺寸时跳过宽高比适配（防 Infinity）。
- **小飞书**（viewLark，v2.7，v2.7.1 加缓存/预取/右键/md）：`ui.mode` 决定
  无选中时的底视图（**idle|lark**；v2.8 之前是 dag|lark，图搬走后 dag 变 idle）；
  `lk` 状态 + loadLarkChats/loadLarkMsgs/
  sendLarkMsg/pinLarkMsg/pinLarkChat；轮询 20s/120s 只在面板可见时跑
  （showView 是停轮询的唯一豁口）；`mdLark` 迷你 markdown（转义在前），
  链接点击走 sys.open；消息行右键 `larkMsgMenu`；收进池子复用 item.addmany
  （ext 幂等）。缓存 `lkCache`（LRU 20）+ `lkPfPump` 可视预取
  （IntersectionObserver 喂 id，串行 1 并发）。防泄密群显示降级卡
  （错误静音不 toast——call() 第三参 {silent:true}）。
  **v2.9 定位**：`showLarkItem(n)` 是池子里 lark-chat/lark-msg 条目的唯一去处
  （不再给模板信息卡）——会话 id 取 `ext` 或 `resolveChatId(名字)` 反查，
  消息条目的会话 id 存 `meta.chatId`；`selectLarkChat(c, mid)` 记 `lk.hit`，
  `huntMsg` 最多翻 8 页找那条消息，命中 `.hit` 描边 + 一次性 `.flash` +
  滚到视野中央。`lk.forItem` 记「当前是替哪个条目定位的」，轮询刷新时不重跳；
  手点会话即清空（用户自己在翻了）。
- **掀帘**（v2.7.1）：`shellVeilSync`（MutationObserver 盯弹层 hidden）→
  `preview.veil/unveil`——弹层开着时原生预览隐身，避免系统窗口盖住 DOM
  弹层。`webPreviewable(n)` 是「哪些条目走网页预览」的唯一裁判
  （url + lark-approval）。
- **url 预览**（showWeb）双宿主：**壳内**（`shellHost()` 懒探测 chrome.webview）
  一律 `shellSync(url)` 把 `#pvHost` 矩形发给壳、原生视图直接盖内容区
  （不探测不弹卡，applink 例外；非 url 选中时 renderInspector 里
  `shellSync(null)` 收起）；**纯浏览器**才走 `url.probe` → embeddable 挂
  iframe.src，被拒走分屏弹窗（`webCard` 三态 closed/popup/applink，
  openPreview/navPreview/redockPreview 命名复用）。probe 有竞态保护
  （回来时 focus 已变则丢弃）。壳失败回报（pvnav）在 `wireShell` 里弹 toast。
- **主题**：boot 前从 localStorage 设 `html[data-theme]`；切换后需 renderGraph
  （节点色随主题明度变）。
- **对话框**：通用 dlg（askText/askYes，Promise 化）；添加（5 类型页）；编辑
  （按 kind 显隐字段：文字=内容为主、标签=名称+备注）；导入（4 页签+勾选+
  「已在池中」ext 去重徽标）。所有 overlay 依赖顶部的 `[hidden]` 重置（坑 A）。

## 9. 构建 / 运行 / 测试

- 工具链：MSYS2 ucrt64 **g++ 16.1**（`%TMP%\msys64\ucrt64\bin`）+ cmake4/ninja。
  旗标 `-std=c++26 -fcontracts -freflection -O2 -static`，链接
  `-lstdc++exp -lws2_32 -lshell32`。
- `build.cmd` 一把梭并跑单测（期望 `ALL TESTS PASSED`）；壳另有
  `build_shell.cmd`（产出 `build\taglens_shell.exe` + 拷贝 WebView2Loader.dll）。
- 运行：**双击 `build\taglens_shell.exe`**（可带 `--port N`）。端口没人听就
  自动拉起 server（工作目录取项目根：exe 在 build\ 下时取上级）；选中链接
  条目 = 网页直接开在内容区。排障看 `taglens_shell.log`（含 pvnav 导航结果、
  preview 矩形、`z[...]` 子窗 Z 序快照）；`--pvtest <url>` 起壳后自动盖一次
  预览，不点 UI 即可验证原生预览链路（配合 `.debug\shot.ps1` PrintWindow
  截图取证——WebView2 内容抓得到）。
  兜底：手动起服后浏览器访问 127.0.0.1:8787（被拒内嵌的链接走分屏弹窗）——
  `./build/taglens_server.exe --port 8787 --db taglens_data.json --web web`
  （`--config` 参数接受但忽略）。
- e2e：先起服务，`python tests/e2e_journey.py [port] [--with-lark]`
  （期望 `ALL PASSED: 47 ok`；脚本自清理，池子/透镜数回到起点。**注意 e2e 假定
  透镜栏是空的**，所以必须给它一个**全新的空 db**，别拿生产数据的副本跑——第 8/9
  节会因为「透镜栏本来就有几块」整片红，那不是回归）。
  **⚠ 起测试用服务必须给独立数据文件**：`--db` 是**相对 cwd** 解析的，光换
  `--port` 会和正式实例**写同一个 `taglens_data.json`**，两个进程抢写 = 真丢数据
  （v2.9 差点踩实，见 §13 末）。正确姿势：
  `./build/taglens_server.exe --port 8790 --db .debug2/e2e_data.json --web web`
- **UI 调试的两条路**（都在 `.debug\`，gitignore）：
  1. **隔离浏览器实例**：`C:\Users\JDHC\projects\.claude\launch.json` 里
     `taglens-debug`（8790 + `.debug\data.json`）和 `taglens-ui`（8793 +
     `.debug2\data.json`）——真实数据的副本，两个 CC 会话互不打架。数据副本用
     `cp taglens_data.json .debug/data.json`（tasks 同理）刷新。
  2. **CDP 驱动真壳**（唯一能验原生预览/飞书链路的办法）：起壳前设
     `WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=--remote-debugging-port=9333`，然后
     `python .debug\drive.py "<js 表达式>" sleep:2 "<下一个表达式>"`——按顺序在
     taglens 页里求值（awaitPromise，`call/refresh` 等全局函数直接 await），
     末尾汇总 console error/exception。看界面用
     `powershell -File .debug/shot.ps1 out.png`（PrintWindow flag 2，抓得到
     WebView2 合成内容；**路径要用正斜杠**）。其余历史脚本：`cdp_probe.py` /
     `cdp_console.py` / `cdp_html.py`（页内 DOM/console/自截图）、
     `feishu_shot.ps1` / `feishu_reveal.ps1`（截/拉飞书客户端窗口）、
     `verify_fix.py`。`click_shot.ps1`（SendInput 点击）**多屏+前台锁定下不可靠，
     已弃用**——改用 CDP 在页里 `.click()` 再 PrintWindow。
  3. **无头 Edge + CDP 自驱**（v2.10 新增 `.debug2\cdp_drive.py`）：只改
     `web\` 的那类需求不必惊动用户桌面上的壳——这个脚本自己起一个
     `msedge --headless=new`（独立 `--user-data-dir`，420×860）指向调试实例，
     然后按顺序执行命令：`"<js 表达式>"` 求值、`shot:<file.png>`
     真截图（`Page.captureScreenshot`）、`sleep:<s>`、以及**按节点名寻址的
     真鼠标手势** `nclick/ndbl/nrclick/ndrag:<a>|<b>[,alt]`、空白处的
     `bclick/bdbl/brclick`、`key:<Alt|Shift|Escape>:<down|up>`。
     力导向图每次跑完的坐标都不一样，所以坐标必须**在页内现算**，不能写死。
     两个必知：
     - **IDE 预览面板隐藏时不合成帧**，`preview_screenshot` 直接超时
       （坑 H 的又一变体）——要截图就得自己驱一个浏览器。
     - **CDP 的 `Input.dispatchMouseEvent(button:"right")` 不会合成
       `contextmenu` 事件**，右键菜单测不到。改成在页内 dispatch 一个真的
       `new MouseEvent('contextmenu', {clientX, clientY, bubbles:true})`。
     跑完记得收尾：无头 Edge 会留下渲染进程占着 profile 锁，下一次起不来
     （脚本末尾按 profile 路径整棵杀掉）。
  4. **CDP 进「预览视图」**（v2.14.1 新增 `.debug2\shell_cdp.py`）：上面第 2 条
     那个远程调试端口**同时暴露预览视图**，所以飞书那些墙能直接查——这是这轮能
     定位设备可信问题的关键工具。用法
     `python .debug2\shell_cdp.py <ui|pv|list> "<js>" sleep:3 shot:x.png html:x.html cookies:feishu click:x,y nav:<url>`：
     - `pv` = 预览那个 target，可以读 `document.body.innerText`（看清墙的原话）、
       `cookies:feishu`（**含 HttpOnly**，`passport_web_did` 就在这儿）、
       用真鼠标 `click:` 点「去处置 / 立即授权」。**`el.click()` 不算可信手势，
       页面的 `window.open` 会被拦掉，必须走 CDP 的真鼠标事件。**
     - 深链发出去之后看 `taglens_shell.log` 的
       `pvnav: external scheme -> os (...) hr=`。**注意日志里那个 URL 自带
       `(Windows NT 10.0; …)`，用 `[^)]*` 去 grep 会把它截断**（我截断过一次，
       结果拿一条残缺 URL 测了半天）——要用 `external scheme -> os \((.*?)\) hr=`
       这种非贪婪配对。
     - 判客户端到底收没收到，用无害深链做 A/B：`.debug2ire_link.ps1`
       （前后各 PrintWindow 一张飞书主窗）。`.debug2\winsurvey.ps1` 列出飞书
       **所有**顶层窗口 + 显示器布局——飞书主窗经常待在屏幕外（x 是负的），
       别把「截不到窗口」当成「客户端没反应」。
  5. **验收纪律**：见坑 T。**日志全绿 / DOM 断言全过 都不算修好，截图里肉眼
     看见才算。**

## 10. 坑与陷阱（按踩坑顺序，新人必读）

**A. 作者 CSS 的 display 压过 UA 的 `[hidden]{display:none}`**：任何
`el.hidden=true` 对带 `display:` 样式的元素都失效——v1 六个弹窗叠满全屏、整个
UI 卡死就是它。style.css **最顶上**的 `[hidden]{display:none!important}` 别删。

**B. MinGW 产物必须 `-static`**：否则 PATH 无 ucrt64 的进程会加载 Git 自带的
不兼容 `libstdc++-6.dll` 而崩。

**C. cmd 批处理必须 CRLF**：Write 工具默认 LF 会把 `echo` 啃成 `cho`；msys sed
改行尾不可靠，需 python `newline=''` 重写。含中文开头 `chcp 65001 >nul`。
v2 起未改过任何 .cmd（--config 兼容即为此）。

**D. Bash 工具命令串不要内联中文**（转 GBK 写坏）；含中文请求体走文件 +
`curl --data-binary @file`。服务器自身无此问题（CreateProcessW）。

**E. 重编译前先杀 taglens_server.exe**（否则 ld: Permission denied）：
`MSYS2_ARG_CONV_EXCL='*' taskkill /F /T /PID <pid>`；找 PID 用
`netstat -ano | grep 8787` 或 tasklist。**上个 CC 会话后台起的进程可能还活着**
（任务记录没了≠进程没了）。

**F. 内嵌浏览器禁用 prompt/confirm/alert**：一律自绘对话框。

**G. E 盘只读**（DLP 策略，授权也没用）：项目和一切写入都在 C 盘。

**H. 隐藏的预览面板：setTimeout 被强节流（可至 1 次/分钟）、rAF 完全不触发、
**CSS transition/animation 不推进**（会一直卡在起始值——量折叠/移动的“终态”
必须先把 transition 置 none 再同步读布局，否则误判成“没生效”）、
截图不可用、坐标点击不可靠**。预览自动化要直接 `await` 页面全局函数
（call/refresh 都在全局），不用 sleep/rAF 轮询；顶层 `let` 不挂 window，探针用
裸标识符；svg 0 尺寸时防除零。

**I. 旧 v2 JSON 的 as 边必须在 JSON 层剥**（strip_as_edges）：新 edge 结构没有
kind 字段，直接反射解析会把别名边静默变成蕴含边。

**J. iframe 预览不能盲挂 src**：多数站点 X-Frame-Options/CSP 拒绝内嵌，只会
一片空白。先 `url.probe` 读响应头（跟随重定向取最后一跳），不能嵌给原因卡。
飞书 applink 永远走「打开」（会拉起客户端）。同源 127.0.0.1 一定可嵌。

**K. lark-cli 身份回落**：`--as user` 必须钉死（见 §7）。

**L. flat_map 没有 std::erase_if**（此版 libstdc++）：库里用重建法。

**M. CSS 类名撞车（v2.3 宽度崩坏的根因）**：池子分区曾用 `class="side-sec grow"`，
而 `.grow` 同时是树视图分组行的类——分组行的 `align-items:center` 灌进分区，
子元素不再拉伸、按内容自适应，长 URL 把列表撑到 498px 溢出侧栏。分区修饰类已
改名 `.fill`。教训：**通用词类名（grow/row/item）加前缀或先全文搜索**；配套
防御已加：宽度链每层 `min-width:0`、列表 `overflow-x:hidden`、侧栏 overflow
hidden、树缩进用 padding 不用 margin。另注意 `min-width:0` 只降低下限，
nowrap 长文本的 min-content 仍会通过「无 min-width 的中间 flex 层」向上顶。

**N. 编辑表单的字段要么生效要么别显示**：v2.3 初版文字条目显示「类型」选择器
但保存忽略它（用户报「编辑不生效」的来源之一）；现在改类型会走完整更新路径。
保存必给 toast 反馈。

**O. MinGW 上撸 WebView2 的姿势**（v2.5 实测，别绕弯）：官方 `WebView2.h`
在 g++16 下**直接可编**，不需要社区兼容头；但 `__uuidof` 不可用——需要的
IID 从头文件的 `MIDL_INTERFACE("…")` 抄成常量（shell.cpp 顶部即是）；
`WebView2Loader.dll` 别想链 MSVC 的 .lib，**运行时 LoadLibrary +
GetProcAddress** 即可；COM 回调自己实现 AddRef/Release/QI（QI 认 IUnknown +
自身 IID 就够，shell.cpp 里是一个 `Cb<>` 模板）。运行期事实：
- **零尺寸/长期隐藏的 WebView2 会白屏**（渲染器休眠，v2.5 初版右栏一片白的
  根因之一）：隐藏也要给真实 bounds，显示时 put_Bounds→put_IsVisible→
  NotifyParentWindowPositionChanged 踢一脚；`Controller2::
  put_DefaultBackgroundColor` 设深色，白就一眼看出是"没渲染"还是"站点白"。
- **UDF（.webview2\）与日常 Edge profile 隔离**，预览里的登录第一次要重登
  （之后持久）；预览白但日志 `pvnav: ok` ≈ 站点在等登录/SSO。
- **同一 UDF 不能被两个壳实例同时用**，第二个实例 env 创建失败（已弹框）。
- **两个 windowed controller 想叠放：Z 序与创建顺序无关**（v2.5.1 实测
  后建的预览子窗在主视图**下面**，被整个盖住——"日志全绿但屏幕没画面"）。
  要覆盖必须拿到子窗 HWND 显式 `SetWindowPos(HWND_TOP)`；控制器不暴露
  HWND，用探针尺寸法认领（临时 put_Bounds 独特尺寸→GetWindowRect 匹配）。
  诊断：`--pvtest` + 日志 `z[...]` 快照 + PrintWindow(flag 2) 截图。
- **WebView2 给渲染进程硬塞 `--js-flags=--expose-gc`**（宿主端
  edge_embedded_browser 代码，非实验配置，注册表/Local State 都查不到）：
  全局名 `gc` 变成不可配置属性，凡顶层 `const/let gc` 的压缩 bundle
  （PolyGerrit gr-app.js 实锤）解析即炸、页面空白，且**只坏 WebView2 不坏
  Edge**。`--no-expose-gc` 无效（它们并在值尾部，V8 后者生效）；用
  `--expose-gc-as=<别名>` 把名字抢回来（v2.5.3，shell.cpp wWinMain）。
  排障利器：`WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=--remote-debugging-port=9333`
  + `.debug\cdp_*.py`（CDP 看页内 DOM/console/页面自截图；websocket 握手要
  `suppress_origin=True`）。「pvnav ok 但黑屏」先分清「视图没画」还是
  「页面画了个空」：CDP `Page.captureScreenshot` 一锤定音。
- winsock 头必须在 windows.h 前（老规矩）。

**P. 私有化飞书客户端吞 applink 深链**（v2.7 调查）：本机 Feishu.exe 注册了
feishu/lark/x-feishu 协议（--open-url 转发给运行实例），但对
`feishu://applink.feishu.cn/client/*`、租户域、直接命令行的 todo/chat/message
深链**全部静默无视**（PrintWindow 截窗取证：主视图纹丝不动）。别再试图绕过
浏览器直拉客户端；能做的是把预览里页面发起的协议跳转转交系统（壳的
NavigationStarting 拦截），SSO 验证页生成的一次性深链能不能拉起由客户端决定。

**Q. 飞书防泄密群 API 拒读**（code 231203 "Chat open Restricted Mode"）：
chat-messages-list 对开启防泄密的群整体报错，不是空列表；小飞书面板按
错误串含 231203/Restricted 给人话降级卡。发消息不受影响。

**R. 「保住阅读位置」会吃掉「滚到目标」**（v2.9 消息定位）：`loadOlderMsgs`
前插历史后要把视口钉回原消息（`scrollTop = scrollHeight - oldH + oldTop`），
而它内部的 `renderLarkMsgs()` 正好是目标消息第一次出现的那一渲染、已经
`scrollIntoView` 过了——两句一前一后，后者把前者按回去。**DOM 断言全绿
（`.lmsg.hit` 确实在文档里）但用户看到的是别处**，只有截图能发现。
修法：那一次跳过钉视口（`hadHit = lk.hitAt` 判据）。同类陷阱：任何
「渲染后恢复滚动」的代码遇上「渲染中滚到某处」都会撞，先想清楚谁最后写
scrollTop。

**S. svg 单位定尺寸的图塞进窄侧栏 = 字全没了**（v2.9）：viewBox 缩放会把
半径/线宽/字号一起缩，两百多像素宽的侧栏里标签直接不可读。要 Obsidian
那种「缩放只拉开点距」的手感，就得让尺寸**跟着屏幕走**：
`--sc = viewBox.w / svg.clientWidth`，CSS 全写 `calc(base*var(--sc)*1px)`。
另外圆形团子在竖长画布里天然填不满——向心力得按画布长宽比各向异性，
并且 `fit()` 不能只在渲染那一刻取一次景（力学还要跑几百帧才收敛，早取的景
必然留白）。

> **v2.10 更正这条的两个数**——v2.9 写的做法方向对、量不对，实测竖向只填
> 到 40%：
> - **各向异性要乘 `ar²` 不是 `ar`**。一堆互斥的点落在各向异性简谐阱里，
>   平衡半轴满足 `Rx/Ry = √(ky/kx)`；要 `Rx/Ry = ar` 就得 `ky = kx·ar²`。
>   乘一次方只能把团子拉到 `√ar`（ar=0.45 时是 0.67），剩下的差额全变成
>   `vbFor` 竖向补的白。
> - **补白也得跟着屏幕走**，不能是固定 svg 单位。点和字已经是屏幕恒定尺寸了，
>   补白却写死成 svg 单位的话，图一小它就成了主要成分（实测团子 151 单位、
>   补白 76 单位＝50%）。按目标屏幕边距**反解**：
>   `vb.w = raw.w / (1 - padPx/W)`（因为 `sc = vb.w / W`）。
> 两条都改完，259×581 的窄栏里竖向填充 40% → 93%。

**T2/U. SVG 子元素显式设了 `pointer-events`，关父级 `<g>` 是拦不住的**
（v2.10）：`pointer-events` 会继承，但命中测试看的是**元素自己的计算值**。
`.gnode { pointer-events: none }` 对已经写了 `pointer-events: all` 的
`rect.ghit` 和写了 `auto` 的 `text` 完全无效——淡出的背景节点照样抢事件，
表现就是「鼠标锁不到想点的那个点」。要关就三处一起关：
`.gnode.faded, .gnode.faded .ghit, .gnode.faded text { pointer-events: none }`。
同理，连线模式里想把标签点的可点性抢回来，也得连 `.ghit` / `text` 一起写，
并且选择器要压得过 `.faded` 那条（用 `#dag.linkmode …` 提一级 id 特异度）。

**T. 「日志全绿」不等于「用户看得见」——每改一轮必须截图**（贯穿 v2.5–v2.9；
本项目最贵的一条教训，也是用户明确定下的验收标准）：这份代码里已经出现过
**三次**「所有断言都对、屏幕上什么都没有」：
- v2.5.1：put_Bounds / put_IsVisible / 导航全成功、pvnav 全绿 → 预览子窗 Z 序
  排在主视图**下面**，用户看到一片黑（坑 O）；
- v2.5.3：Z 序也对了、CDP 证明预览在渲染 → **页面本身是空的**（expose-gc 撞名，
  SPA 压根没启动）；
- v2.9：`.lmsg.hit` 确实在 DOM 里、scrollTop 有值 → 视口被后一句代码按回去了，
  用户看的是另一段消息（坑 R）。

共同点：**每一层都自证清白，合起来是坏的**。所以纪律是——改完先
`powershell -File .debug/shot.ps1 out.png` 截一张、肉眼确认那个东西真的出现在
画面上，再说「修好了」。另注：截图工具有过一帧滞后，**数值断言以 DOM 内省为准、
结论以补拍的截图为准**。

**V. CSS 变量只定义在一个主题里 = 另一个主题下整条声明失效**（v2.11）：
`--g-tag/--g-item/--g-line/--g-dim` 原来只写在 `html[data-theme="light"] #dag`
块里，深色下全靠 `var(--x, 兜底值)`。v2.11 给节点上色写了
`color-mix(in srgb, var(--k-lark) 62%, var(--g-item))`——**没带兜底**，深色下
`--g-item` 未定义 → 整条 `stroke` 声明无效 → 飞书那种只靠 stroke 上色的空心环
**完全看不见**（同一条规则里的 `fill: none` 却照样生效，所以是"透明"不是"变色"）。
修法：把图的配色 token 在 `#dag` 上定义一份基线，两个主题都有。
教训：**要参与 `color-mix` / `calc` 的变量，必须在所有主题下都有定义**，
不然失效方式很隐蔽（不报错、不回退，就是没了）。

**W. `calc()` 里混单位会让整条 transform 静默失效**（v2.11）：折叠角标写了
`translate(…, calc(0px - var(--rb) - 3) * …)`——`0px` 减无量纲数是类型错误，
整条 `transform` 被丢掉，角标堆在节点正中间。改成
`calc(-1 * (var(--rb) + 2) * var(--sc) * 1px)`。DOM 里角标**确实存在**
（断言全过），只有量 `getComputedStyle(...).transform === 'none'` 才发现——
又一次「每层自证清白、合起来是坏的」。

**X. 无头 Chromium 被 kill 会丢掉刚写的 localStorage**（v2.11 测试工具坑）：
`.debug2\cdp_drive.py` 每次跑完是硬杀进程，localStorage 的落盘是异步的，
**上一次运行里写的偏好下一次未必还在**。所以「持久化」这类断言必须在
**同一次运行内** setItem → `location.reload()` → 再断言，别跨运行验。
（产品本身没问题，是测试姿势的问题。）

**Y. lark-cli 找不到 = 所有飞书功能一起哑掉，而且错误是一坨乱码**（v2.11.1，
本项目排障最费时的一类）：lark-cli 是 `npm i -g` 装的，住在 `%APPDATA%\npm`，
**这个目录只在用户 PATH 里**。两种情况会让服务看不见它：
- 服务是从一个 PATH 不全的环境起来的（§7 那句「在正常用户环境起壳」就是说这个；
  实测：从沙箱化的 bash 里 `start taglens_shell.exe`，服务继承了那份 PATH）；
- **用户 PATH 本身被改坏**（真事：整条被截成三项，`%APPDATA%\npm` 和
  `%LOCALAPPDATA%\Microsoft\WindowsApps` 一起没了 → 飞书拉不到、`python`
  不认、oh-my-posh 也不加载了，三个症状同一个根因）。
症状很难认：cmd 的「不是内部或外部命令」是 **GBK** 编码，经 UTF-8 管道送到
界面上是一坨方块，完全看不出是"找不到命令"。
修法（v2.11.1 已做）：`sync.cpp` 的 `lark_bin()` 解析一次并缓存——先 `where
lark-cli`，再退到 `%APPDATA%\npm\lark-cli.cmd`；`lark_cmd()` 统一拼命令，
找不到时抛一句能照着做的人话。**所有 lark-cli 调用都必须走 `lark_cmd()`**，
别再写裸的 `"lark-cli …"` 字面量。

**Z. 掀帘名单写错一个 id，弹层就永远被原生预览盖住**（v2.11.1）：
`shellVeilSync` 里那份选择器名单曾经写了 `#import`，而真实 id 是 `#imp`——
导入对话框好几个版本都没被掀过帘。v2.11 新增设置台时同样漏了 `#settings`，
用户报「有网页时设置界面被挡住」。名单现在收敛成**一个** `VEIL_LAYERS` 常量，
`shellVeilSync` 和 MutationObserver 共用；**加任何新弹层都必须往里加一条**，
否则壳内它会被原生预览整块盖掉（浏览器里看不出问题——预览是 iframe，
所以这类 bug 只在壳里复现）。
测法：装 `chrome.webview` 桩后**要再调一次 `wireShell()`**（boot 时没有 host
它直接 return 了，观察者压根没建），然后翻 hidden 看有没有发 veil/unveil。

**AA. 两个 `flex:1` 抢同一块剩余空间**（v2.11.1）：底栏里 `#sbMain` 已经是
`flex:1`，旁边又留了个 `.spacer`（也是 `flex:1`），两个一人一半，右边空出一截。
Flex 里想让某一块吃满剩余宽度，就别再放 spacer。

**AB. SVG 的 `scale` 会把 `stroke-width` 一起放大**（v2.11.2）：图标是
`±1` 归一化 path + `scale: calc(--rb × --sc)` 撑到屏幕恒定尺寸。这时
`.gnode .gsym { stroke-width: calc(var(--sc)*4px) }` 是**局部单位**，会被
scale 再乘一遍（≈4×）——选中态一给 `stroke: var(--acc)`，那条边就有十几个
用户单位宽，整个图标糊成一大坨橙色（用户原话「特别大的一个橙色图表」）。
两条规矩：
- 给缩放过的 path 写描边，宽度必须**除掉 scale**：
  `calc(var(--sc)*1.4px / max(var(--rb)*var(--sc), .001))`；
- 这条补偿的选择器要压得过 `.gnode .gsym`（0,2,0），所以写成
  `.gnode path.gsym`（0,2,1），不然又被那条 4px 赢回去。
顺带一条设计取舍：**选中态不要改图形本身**（填色/描边都会毁掉形状可读性），
另加一个 `circle.gsel` 的圈套在外面——圆的 `r` 直接就是屏幕恒定的，不掺 scale。

**AC. 批量改文件的脚本"中途退出 = 一条都没写"**（v2.13 踩过，v2.14 又踩一次）：
习惯写成「读全文 → 若干次 `assert`/`sub` → 最后一次性写盘」。只要中间任何一条
没匹配上就 `sys.exit`，**前面已经成功的替换也一起没落盘**——而脚本打印的是
"BAD: <没匹配的那条>"，很容易读成"只有那一条没做"。v2.13 那次 `wireLensDrop()`
定义了却从没被调用；v2.14 这次 `ui.docMode` 和 `showView` 的 viewDoc 一起丢了，
表现是**所有视图一起隐藏**（`showView(id)` 的 id 不在名单里 → 名单里的全设
hidden，目标那个没人管），排查了两轮才想起来是同一个坑。规矩：批量替换要么
**每条独立写盘**，要么最后**逐条 grep 回验**。

**AD. 主区域的 flex 项忘了 `min-width: 0`，一段长内容能把侧栏挤出屏幕**
（v2.14 读正文时暴露）：`#content { flex: 1 }` 的 `min-width` 默认是 `auto`
= 内容的 min-content 宽。正文里一张宽表格 / 一段长代码就能把 `#content` 顶宽，
`main` 是 flex 行，于是整页横向溢出、侧栏被推出可视区（截图上看着像"布局崩了"）。
`#side` 早就写了 `overflow: hidden` 防这个，`#content` 一直没写——因为在这之前
主区域里就没有过"能自己变宽"的内容。另：`#insHead` 那排小按钮在极窄主区下
放不满，给它 `overflow: hidden`，宁可截掉也别顶穿整页。

**AI. 用自己发的窗口消息当证据 = 验了个假**（v2.17，最贵的一条）：
v2.16 给自绘标题栏写了 `WM_NCHITTEST`，还专门做了 `.debug2/hittest.ps1` 逐点
验证——每个点都答对，但**真鼠标一次也走不到那段代码**。因为客户区被 WebView2 的
子窗（`Chrome_WidgetWin_0`）铺满，鼠标消息直接进子窗，父窗永远收不到 NCHITTEST；
`SendMessage(WM_NCHITTEST)` 是我们自己发给父窗的，当然答得对。
**判定窗口消息的路由，必须用真输入或真交互来验**（或者至少确认那条消息真的会
到达你写的那个窗口过程）。带子窗的宿主要拖动，标准做法是让网页主动发
`ReleaseCapture + WM_NCLBUTTONDOWN(HTCAPTION)`，不要跟命中测试较劲。

**AG. 从这个 shell 用 `curl -d` 发中文 = 数据被写成 GBK**（v2.15 踩到，
差点当成产品 bug）：git-bash 里 `curl -X POST -d '{"label":"任务"}'` 的命令行会被
按控制台代码页转一遍，服务端收到的是 GBK 字节。后果很隐蔽：`ensure_tag("任务")`
按字节比不上现有标签，于是**又建了一个同名标签**，然后"打子标签会取代父标签"这条
规则看着像没生效（其实是两个不相干的新标签）。数据文件也会因此含非法 UTF-8。
规矩：**任何带中文的请求都用 Python 发**（`json.dumps` 默认 ASCII 转义，永远安全），
要么 `curl -d @file` 读一个用 UTF-8 写好的文件。别再直接 `-d '{...中文...}'`。

**AH. CSS 同特异性时是"后写的赢"，`.mbox input{width:100%}` 会吃掉后来的行内控件**
（v2.15）：过滤器挑选列表里的勾选框被撑成整行宽，勾跑到行中央、名字被挤出可视区，
看着像"列表渲染坏了"。`.pickrow input` 和 `.mbox input` 都是 (0,1,1)，而 `.mbox input`
在文件里更靠后 → 它赢。改成 `#pickList .pickrow input`（0,2,1）才压得住。
**在对话框里放自定义行控件时，先想一遍 `.mbox` 那几条通用规则会不会先把你打了。**

**AE. WebView2 预览 profile 在飞书眼里是一台"新设备"**（v2.14 定性，v2.14.1 补正）：
`.webview2\` 与日常 Edge / 飞书客户端的 profile 隔离，所以第一次开 L4 文档一定
撞设备可信墙。**但这道墙是能过去的**（见坑 AF），过一次就持久。要正文最快还是
走 API（`lark.doc`，不依赖任何授权）；要真网页（评论/编辑/最新样式）就过一次墙。

**AF. 飞书客户端跑久了会不再处理 `--open-url` 深链——这才是"点了授权没反应"
的真凶**（v2.14.1，本轮花了最长时间的一条）：
设备可信这条链路是这样的：文档页「禁止预览 → 去处置」→ `security.feishu.cn`
挑战页 →「立即授权」→ 页面发一条
`lark://applink.feishu.cn/client/security/bind_device?challenge[nonce]=…`
→ 壳的 `onPvNavStart` 取消导航、`ShellExecuteW` 交给系统 → 注册表把它交给
`Feishu.exe -- --open-url="%1"` → 客户端静默给这台"设备"背书 → 刷新页面即读。
两条容易把人带偏的事实：
- **客户端处理成功是完全静默的**（`challengeType:7` + `needCertVerify:false`）：
  不弹窗、不发消息、`账号安全中心` 里也不会多一条。所以「点了没反应」是**正常
  表现**，刷新一下就能看到正文。（上一轮 v2.8 把 `账号安全中心` 里的
  「授权操作通知」当成了这条链路的证据——那些其实是 lark-cli 的 **OAuth** 通知，
  与设备授权无关。已更正。）
- **真正会坏的是客户端**：跑久了它就不再处理 `--open-url` 了。判定方法是发一条
  无害深链做 A/B：`feishu://applink.feishu.cn/client/chat/open?openChatId=oc_…`
  ——正常时客户端会跳到那个会话，坏了就毫无反应（ShellExecuteW 仍然返回 >32，
  因为"启动处理程序"是成功的，别拿返回值当证据）。**唯一有效的修法是重启客户端**
  （冷启动带 `--open-url` 也没用，得先让它整个重起来）。所以有了 op
  `lark.restartclient` 和预览上方那条提示带的「重启飞书客户端」按钮。
排查这条链路的正确姿势见 §9 的「CDP 进预览」。

## 11. 待办 / 已知限制

- [ ] **未提交**（见 §12）。
- [ ] **终端是"起外部窗口"，不是嵌进来**（v2.17）：菜单里的终端 / Claude Code /
      cc-switch 都是 `sh.run` 起一个独立窗口（带工作区 cwd）。真嵌一个终端面板
      要 ConPTY（`CreatePseudoConsole` + 管道 + 一个读写端点）配 xterm.js 渲染，
      xterm.js 还得先 vendored 进 `web/`。用户要的"集成"可能是这个，待确认。
- [ ] **「每个透镜一个独立池子」没做**（v2.17 用户第 6 条）：与 v6 刚落地的
      「一个全局池子 + 过滤器」直接冲突（`snapshot.items` 是全局的，`lens` 只有
      成员引用）。要做就是给 item 加 lens 归属 + 又一次迁移，而且现有 27 条目
      归谁没法猜——等用户明确。
- [ ] **「批量导入…」入口其实还在**：v2.8 说「批量导入按钮退役」，指的是
      飞书面板右上角那个入口没了；但**新条目对话框里的 `#addToImport`
      仍然打开 `#imp` 手动导入对话框**，且这是 **飞书待办/日程 的唯一入口**
      （会话/消息已全自动，待办/日程还没做自动同步）。要么给待办/日程也补
      自动同步再删这条路，要么把两处措辞对齐——**产品上「退役了又没退役」这个
      状态本身是欠账**（本文档 §2 已按实况标注，别再照 v2.8 那句话理解）。
- [ ] 消息定位最多往上翻 8 页（约 240 条）；更早的消息只提示「继续向上滚」。
- [ ] **导入对话框**的「消息」页签走 `messages-search`，一页 30 条**无翻页**
      （小飞书面板的消息流是有 `page_token` 翻页的，两条路别搞混）。
      待办/日程也都是一次性拉取，没有增量。
- [ ] 会话/消息 applink 需本机装飞书客户端；纯浏览器跳网页版/下载页。
      且本机私有化客户端**吞裸 applink 深链**（坑 P），「在飞书打开」实际能不能
      拉起会话由客户端决定，不是我们能修的。
- [ ] `url.probe` 是匿名 HEAD 探测：个别站点匿名/登录态返回的反内嵌头不同。
      **这条只影响纯浏览器模式**——壳里选中链接走原生预览（顶层浏览上下文），
      压根不探测、也没有内嵌限制。纯浏览器里 iframe 的第三方 cookie 分区可能
      呈未登录态（浏览器策略，管不了）；被拒站点走分屏预览窗（顶层窗口），
      登录态天然完整。
- [ ] 壳的预览 profile（`.webview2\`）与日常 Edge **隔离**：每个站点首次要在
      预览里登录一次（平台限制，WebView2 不能共用 Edge 用户 profile）。
      同一个 UDF 也不能被两个壳实例同时用（第二个会弹框失败）。
- [ ] 池子几千条后 `/api/state` 全量返回会变大；届时做增量/分页。
- [ ] lark token 长期自动续期未实测；变红就 `lark-cli auth login`。
- [ ] 迁移自 v1 的旧导入条目没有 meta，卡片回退显示 note；重新导入勾一次即补全。
- [ ] Styrene/Tiempos/Berkeley Mono 本机未装则回退系统字体（观感略降）。

## 12. Git 状态与提交建议

```
18c79e1  (HEAD) fix(sync): pin lark-cli to --as user; add live end-to-end journey test   ← v1 最后一版
10b2957  chore: ignore clice-generated header context
078d8ed  fix: server unreachable during manual sync + unclosable dialog stack
```

**v1→v2.9 的全部工作都还在工作树里，一次提交都没打。** 实况（`git status`）：

```
 M .gitignore  CMakeLists.txt  README.md  build.cmd
 M include/taglens/taglens.hpp
 M src/main.cpp  src/sync.cpp  src/sync.hpp  src/tasks.cpp  src/tasks.hpp
 M tests/tests.cpp  tests/e2e_journey.py
 M web/app.js  web/index.html  web/style.css
 D start_taglens.cmd                      ← v2.5.1 退役，壳自己拉 server
?? HANDOVER.md  build_shell.cmd  src/migrate.hpp  src/shell.cpp  third_party/
```

已跟踪部分 `16 files changed, 6086 insertions(+), 3079 deletions(-)`；未跟踪新增
`shell.cpp` 741 + `migrate.hpp` 217 + `build_shell.cmd` 19 + 本文档 800 余行。
运行期产物（`taglens_*.json`、`assets/`、`.debug/`、`.debug2/`、`*.v1.bak`、
`build*/`、`.webview2/`、`taglens_shell.log`）已在 `.gitignore` 里。

**提交前需要一个决定**：`third_party/webview2/` 里除了 `WebView2.h`（52k 行）和
LICENSE，还有**二进制 `WebView2Loader.dll`**。要么连 dll 一起提（离线可构建、
仓库里多个二进制），要么改成 build 时从 nupkg 抽取并把 dll 加进 gitignore。
现在的 `build_shell.cmd` 假设 dll 就在那儿。

建议的提交信息（若一次性提交）：

```
rewrite(v2.9): global item pool + per-lens tag edges, live feishu pane
(chats/msgs/send, pin-to-pool, item-to-real-chat locating), WebView2 shell
with in-content native preview, CCD dark sidebar (flat/tree/graph tabs),
force-directed lineage graph as sidebar navigation, feishu-style tag menu
```

真要拆的话，天然的切分是：① 库+迁移（`taglens.hpp` / `migrate.hpp` / `tests.cpp`）
② 应用层 op（`main.cpp` / `sync.*` / `tasks.*`）③ 原生壳（`shell.cpp` /
`third_party` / `build_shell.cmd`，删 `start_taglens.cmd`）④ 前端（`web/`）
⑤ 文档（`README.md` / `HANDOVER.md`）——前端那 4000 行的 diff 拆不动，认了。
要回看 v1（collection/promote/as 别名/连线模式/旧 UI）翻 `18c79e1`。

## 13. 验证证据（按轮次累积，最新一轮在本节末尾 v2.9）

这一节是**「已经验过什么」的档案**，不是回归测试清单——它的用处是：改到某块
之前先看这块当初是怎么验的、验到什么程度，别把已经踩平的坑重新踩一遍。

- 单测 `build\taglens_tests.exe` → **ALL TESTS PASSED**（库语义、标签父强制、
  meta 往返、5 个 lark 解析器、plain_excerpt UTF-8 截断、v1 迁移、strip_as_edges、
  enforce_tag_parents 幂等、probe 头解析 7 例）。
- e2e `python tests/e2e_journey.py 8790` → **ALL PASSED: 40 ok**（v2.4 只动
  前端、API 面未变，故未跑 --with-lark 的 2 项；上一轮 42/42 含真实 lark）。
- 浏览器实测（8790 调试实例，真实数据副本；面板隐藏，全部走同步布局断言）：
  - 拖宽：272 → 拖 +100px = 372（拖动中 `body.resizing`）→ 落 `tl.sidew` →
    双击复原 272 → reload 后宽度记忆生效；
  - 空心圈 9px 圆、类型色描边（kd-text 灰），池子/任务/透镜/「全部」共 13 个，
    池子内 checkbox 数 = 0，`#selbar` 已不存在；
  - 树视图组行 12px/`--mut` vs 条目 13px，子序 `gname|chev|spacer|gcount|⋯`，
    `.gkids-in` 缩进 14px，顶层 `gwrap` 带 data-fid；
  - 折叠：标签组 146.25 → 0 → 146.25，分区 60.25 → 0 → 60.25（padding 同收），
    开合不重建 DOM（wrap.isConnected 全程 true）；
  - 跑马灯：溢出 140px 的行悬停 → `.mq.on`、`--mq-d:-140px`、`--mq-t:6.75s`，
    移到别的行即停；
  - 飞书式标签子菜单：右键条目菜单 = 打开/复制链接/标签›/编辑…/删除；
    子菜单 5 标签带色点、已挂的「分离屏」右侧 ✓；点「主机」→ tags 变
    [分离屏,主机] 且**菜单保持打开**、勾原地出现；再点 → 移除、勾消失；
  - 平铺缩进 class、单击选中→insHead、深浅主题往返、控制台零报错。
- 分屏预览窗（v2.4.1，8790 实测，window.open 打桩记录调用）：
  - 状态机全流转：closed 卡（分屏预览为主按钮）→ 点击后首开**带定位
    features**（popup=yes,left/top/width/height）→ popup 卡（带到前面/贴回
    右侧）；选另一被拒链接自动导航（**复用无 features**、url 正确）；重选同
    条目跳过；「刷新」强制重导航；「贴回右侧」close+带 features 重开；
    模拟关窗后再选回 closed 卡；
  - applink 专属卡（「打开」变主按钮、不开分屏、无 open 调用）；
  - 同源 iframe 回归：真实 probe → embeddable → iframe 挂上、卡隐藏；
  - 测试条目已清理、控制台零报错。真实窗口的贴缘坐标在预览面板里量不到
    （screenX/outerWidth 为 0），公式分支已验证，实际观感需在 8787 点开确认。
- WebView2 壳（v2.5.1 内容区覆盖形态）：
  - 编译：官方 WebView2.h + g++16 `-static` 零警告（坑 O）；
  - 冒烟（`taglens_shell.exe --port 8790` 连调试服）——taglens_shell.log 全绿：
    root 推导 → `server: already listening` → 窗口 → `wv2: env ok` →
    `main controller ok -> http://127.0.0.1:8790/` → `preview controller ok` →
    **`pvnav: ok (err=0)`**（NavigationCompleted 诊断链路生效）→
    **`msg: preview.close`**（主视图加载了 web UI 且 boot 同步消息穿透
    WebMessage 通道 = web↔host 端到端通）；
  - 前端消息流（stub chrome.webview + wireShell）：选中链接**立即**发
    `{op:'preview',url,rect}`、无卡片、pvHost 顶上、状态行「原生预览 ·」→
    重选同条只发 `preview.rect` → 换条目发新 `preview` → 「刷新」发
    `preview.reload` → applink 收预览出专属卡 → 取消选中/选非链接发
    `preview.close` → 宿主回报 `{ev:'pvnav',ok:false}` 弹「预览加载失败」
    toast；全部 op 序列与期望一致；
  - rect 数值在隐藏预览面板里量不到（viewport 0×0，坑 H 又一变体）——公式与
    收发链路已验，实际对位在真窗口确认；宿主对零矩形有保护 + ResizeObserver
    布局出现后补发；
  - 浏览器模式回归（摘 stub）：closed 卡「分屏预览」/popup 卡（带到前面/
    贴回右侧）+ features 原样；e2e 40/40、控制台零报错。
- 壳内覆盖预览真机验证（v2.5.2，8790 调试实例，PrintWindow 截图 + 日志）：
  - 修前 `z[pvtest]`：MAIN top+0 / PREVIEW top+1——预览矩形、可见性、导航
    全对但被主视图盖死（bug 本体，用户「点开链接右侧显示不出来」的根因）；
  - 修后 `z[pv-ok]` / `z[pvtest]`：PREVIEW top+0，截图可见预览页面真实渲染
    在内容区矩形上；SendInput 点进主视图后再截图，预览仍在顶层（Z 序不被抢）；
  - 真实点选链路（用户在真机点 gerrit 条目）：web 发
    `preview rect=272,125 992x656`（矩形合理）、pvnav ok——前端量矩形与
    消息链路本来就通，纯 Z 序问题。
- expose-gc 撞名修复验证（v2.5.3，真机截图为准——教训：**每改一轮必截图，
  肉眼看到界面才算修好**，日志/DOM 全绿都可能是假阳性）：
  - 修前：pvnav ok + Z 序正确 + 矩形正确，截图仍全黑；CDP 页面自截图 =
    纯 #1f1e1b（页面画了个空）；`typeof gc` = function（native，
    configurable:false）；渲染进程命令行 `--js-flags=--expose-gc`；
  - `--no-expose-gc` 尝试：渲染进程实测 `--js-flags="--no-expose-gc
    --expose-gc"`（它们追加在后，无效）；
  - `--expose-gc-as=__wv2GcShim` 后：`typeof gc` = object（gr-app.js 自己的
    const gc 声明成功），gr-app 有 shadowRoot，**窗口截图可见完整 Gerrit UI**；
  - 终验（干净产品实例，无调试参数）：SendInput 真实点击侧栏「aipl开发分支」
    → 截图：状态行「原生预览」+ 内容区 Gerrit 顶栏/搜索/404 权限卡/页脚，
    对位精确。未登录 404 卡属 gerrit 正常行为，SIGN IN 一次即持久。
  - 调试工具沉淀在 `.debug\`：shot.ps1（PrintWindow 截窗）、click_shot.ps1
    （SendInput 点击+截图；**多屏+前台锁定下不可靠，弃用**——改用 CDP 在页里
    `.click()` 再 PrintWindow）、cdp_probe.py / cdp_console.py / cdp_html.py
    （CDP 取 DOM/console/网络/页面自截图）、verify_fix.py（一把梭核对）。
- v2.6 验证（紧凑导航栏 + 力导向图，截图为准）：
  - 浏览器实例（`.claude/launch.json` 新增 `taglens-ui`，8793 + `.debug2\`
    数据副本，与其它会话的 8790 调试服互不打架）：全图力导向布局、悬停
    飞书=自己+邻居亮橙其余淡出、点标签=链路视图、✕=回全图、浅色主题
    配套灰调、控制台零报错；链接条目=一条杠（点+标题+刷新/打开/⋯/✕）+
    分屏卡原样；
  - 壳内（8787 真实数据，CDP 页内 .click() 选中 aipl 条目 + PrintWindow）：
    34px 导航栏下**整块**都是原生 gerrit 预览（已登录态，change 页可交互），
    对位精确、预览区域显著变大；
  - 注意：preview_screenshot 有过一帧滞后（截图≠最新 DOM），断言以 DOM
    内省为准、视觉以补拍为准。
- v2.7 验证（活体图 / 协议转发 / 小飞书，真机截图 + CDP 取证）：
  - 图活化：CDP 合成拖拽「飞书」标签 120px，**未被拖的邻居条目自行位移
    14+ 单位**（弹簧跟随），拖拽中截图簇被拉长、松手截图回弹成新平衡态；
    标签橙点/条目灰点肉眼可分；悬停高亮邻居其余淡出（截图）；
  - 协议转发：预览页 `location.href='feishu://...'` → 日志
    `pvnav: external scheme -> os (...) hr=42`（ShellExecuteW 成功）、
    页面留在原地；
  - applink 调查：feishu:// 公网/租户域、lark://、直接 --open-url 四连测，
    PrintWindow 截飞书主窗全程不动 → 客户端吞深链实锤（坑 P）；
  - 小飞书（壳内 CDP 驱动 + 截图）：30 会话加载、选「高通平台Z03构建通知群」
    30 条真实消息渲染（卡片拆壳、链接可点、@提及、bot 底色）、单条
    「收进池子」→ /api/state 出现 `lark-msg:om_…` 条目（label/meta 齐）、
    全员群防泄密 → 降级卡且无原始错误 toast；发送链路未对真实群实测
    （别拿同事群当靶场），代码路径同 CLI 手测。
- v2.7.1 验证（浏览器实例 + chrome.webview 桩，用户桌面零打扰）：
  - 授权：预览里驱动真实 OAuth——accounts.feishu.cn 同意页点「授权」→
    直达 arashivision.feishuapp.cn 流程中心（真实待办数据），全程无设备
    墙无跳转需求；`msg: preview rect=…1097x706` 与用户授权墙截图同尺寸，
    实锤墙当时就在预览里（frame 转发补上后按钮不再哑）；
  - 掀帘：桩记录 op 序列 = 菜单开 `preview.veil` → 关 `preview.unveil`；
  - md：mdLark 六项断言全过 + 实况截图（嵌入式软件中心欢迎消息：粗体/
    列表/蓝链）；全局右键 defaultPrevented=true；消息右键菜单五项齐；
  - 缓存/预取：首载 1556ms → 缓存命中 10ms、预取命中 16ms（点从未打开
    过的可视会话瞬时出 29 条）。
- v2.8 验证（CDP 驱动壳 + PrintWindow 截飞书客户端）：
  - 授权链路端到端：wiki 条目 → 文档 chrome 已渲染 + 「禁止预览/去处置」
    → security.feishu.cn 挑战页原地接管 → 点立即授权 → 日志
    `external scheme -> os (lark://…bind_device?challenge[nonce]=…) hr=42`
    + `reveal Feishu.exe -> hwnd=…` → 截飞书窗口：从最小化被拉起到前台，
    消息列表出现「账号安全中心 · 授权操作通知」（时间与点击吻合）——
    客户端**真实收到**授权请求；最后的确认是用户的安全决策，不代点。
  - 三段单选（平铺/标签/链路图 + 激活态）、idle 空态 + .vin tween、
    链路图页签 9 节点、普通行圈圈 rgb(120,115,95)=--faint 中性灰、
    会话右键三项、输入框右键四项（粘贴/复制/剪切/全选）全过；
  - 自动导入：会话滚到底翻页 40→74；消息上滚历史 30→60 且视口钉在
    原消息（scrollTop 12766 非 0）；lark.chats API ok/has_more/token 正常。
- v2.9 验证（壳内真实数据 8787，CDP 驱动 `.debug\drive.py` + PrintWindow
  截图；**每一条都以截图肉眼看见为准**，见 `.debug\r6_*.png`）：
  - **图进侧栏**（r6_c）：`{view:'dag', graphHidden:false, poolHidden:true}`，
    9 节点连边画在三段单选下方、**中文标签清晰可读**（`--sc` 屏幕恒定生效），
    右侧大窗格是 idle 空态不再被图占；`#viewDag` 已从 DOM 消失。
  - **取景**：初次 fit 后团子只有 171×157 / 视口 273×416（40% 空白）→
    autoFit 收敛重取 + 各向异性向心力后 **团子 151×210、`GG.ar`=0.655、
    视口 227×347**（宽度铺满、竖向按侧栏比例长开）。
  - **双击聚焦**（r6_d/r6_e）：双击「gerrit」→ `fset`=[gerrit, aipl开发分支,
    分离屏开发分支]、`.faded` 6 个、`.gcore` 1 个、面包屑「gerrit · 相连 2」；
    2.5s 后**聚焦簇质心 (-1,-3) ≈ 原点**（tween 到中心成功）、
    **无关点平均半径 223 ≈ ring 236**（退到四周）、镜头中心 (-2,-4) 跟上；
    「← 全部」一点全部复原。
  - **单击开条目**（r6_f）：单击非标签点「z03构建群」→ `ui.focus` 就位、
    `viewLark` SHOWN、右边**真实会话「高通平台Z03构建通知群」被选中**、
    30 条真实消息渲染——不是模板卡。
  - **消息定位**（r6_h）：先翻 4 页把 90 条前的一条消息收进池子（meta.chatId
    落库），reload 后单击该条目 → 自动选会话 + 翻到 150 条历史 + 命中那条
    **2026-07-27 04:25** 的消息，`.lmsg.hit` 描边并滚到视野内
    （relTop 37 / 视口高 624）。修「钉视口」bug 前同一路径 scrollTop 停在
    35877（消息在 DOM 里但看的是 08-04 那段，**截图是唯一发现方式**）。
  - **孤点**：未挂标签的 3 条（任务指南 / 高通烧录编译 / 那条飞书消息）现在
    也进图，节点数 9→12。
  - 三页签回归：平铺 8 行 / 标签 10 行 / 链路图 12 点，来回切 `ui.vb` 保留
    不跳；`node --check web/app.js` 通过；全程控制台零报错。
  - 单测 `build\taglens_tests.exe` → **ALL TESTS PASSED**；
    e2e `python tests/e2e_journey.py 8790` → **ALL PASSED: 40 ok**。
    **跑 e2e 务必给独立数据文件**（`--db .debug2\e2e_data.json --tasks
    .debug2\e2e_tasks.json`）：server 的 `--db` 默认相对 cwd，直接
    `--port 8790` 起会和 8787 的正式实例**写同一个 taglens_data.json**，
    两个进程抢写 = 真丢数据。本轮起过一次即刻杀掉，跑完核对 items 12 /
    edges 7 与起点一致。

- v2.10 验证（链路图四改；8793 调试实例 + `.debug2\cdp_drive.py` 驱无头 Edge，
  **每一条都以 `.debug2\g*.png` 里肉眼看见为准**；全程没碰 8787 的正式实例，
  也没打扰用户桌面）：
  - **铺满**（g1/g2/g11）：259×581 的窄栏里 `ar`=0.446 / `ar2`=0.199，
    团子 215×533 屏幕 px = **竖向 93%、横向 78%**（改前是「一团卡在中间」，
    团子长宽比 0.40 ≈ 窗格 0.45，说明 ar² 那步确实让团子长成了窗格的比例）；
    467×459 的宽栏（侧栏拖到 480）不回归，深浅两主题各截一张（g9/g10）。
  - **命中区**（探针）：条目点中心外 5 / 9 / 10px 处 `elementFromPoint`
    全部命中 `rect.ghit`，13px 处让开——半径 3px 的点现在有 11px 的命中区
    （改前 7.5px）。14 个节点 14 块 `.ghit`。
  - **聚焦分层**（g3）：双击标签 `z03` → `core=[z03]`、
    `sub=[z03构建群, V851开发手册, aipl开发分支, 分离屏开发分支]`（正是两个
    子标签 `主机`/`分离屏` 底下挂的东西）、`faded` 7 个、4 条 `.gsub` 边，
    面包屑「z03 · 相连 2 · 子项 4」；截图里二圈明显更浅但看得清。
  - **双击空白**：`ui.gfocus → null`、`.faded`/`.gsub` 归零、面包屑收起。
    单击非标签点仍是右边开那一项（`ui.focus` 就位 + `viewLark` 显示真实会话）。
  - **连线**（g4/g5/g6/g7/g8）：
    - 右键条目 → 菜单首项「连线…（按住 Alt 拖也行）」；点它进模式：
      5 个标签点全部亮成 accent、条目点 opacity .16、源点带光圈、
      提示条「把「试用期计划」归到哪个标签下？…」、「适应」按钮让位；
    - 点标签 `z03` → edges 13→14、toast「「试用期计划」已归到「z03」下」、
      橡皮筋/类名全部收干净；
    - 按住 Alt = 预备态（标签亮起、条目压暗但**仍可点**——见 §2 那个设计坑），
      Alt 拖 `请查收新员工…` → `主机` 松手 → edges 14→15 + toast；
    - **成环**：Alt 拖 `z03` → `主机`（`主机` 是 `z03` 的子标签）→ 后端拒绝，
      toast「会导致循环，已拒绝: z03 → 主机 → z03」，edges 不变、图不脏；
    - 取消三条路（ESC / 空白处按下 / 拖到空白松手）全部把会话、橡皮筋、
      `.linkmode` 收干净；
    - 空白右键 → 菜单「适应视图 / 连线快捷键 ›」，子菜单
      `Alt✓ / Ctrl / Shift / 关闭`；切到 Shift 后 **Alt 不再进预备态、
      Shift 进**，reload 后 `linkKey='shift'` 仍在、节点菜单文案同步变成
      「连线…（按住 Shift 拖也行）」。
  - 回归：三页签来回切（平铺 9 行 / 标签 5 组 / 链路图 14 点 + 14 命中块）、
    ESC 链两级（有图内聚焦先退聚焦，没有才清主区域选中）、`node --check
    web/app.js` 通过、**全程控制台零报错**；测试造的 2 条边已 `edge.del`
    删回 13 条（正式数据本来就没碰）。
  - 单测 `build\taglens_tests.exe` → **ALL TESTS PASSED**（本轮 C++ 侧零改动，
    跑一遍确认没被误伤）。

- v2.11 验证（八连改；8795 调试实例 + `.debug2\cdp_drive.py` 驱无头 Edge，
  截图在 `.debug2\m*.png` / `g2*.png` / `s*.png` / `f*.png`；**全程没碰 8787
  的正式实例**，`.debug2\data.json` 是从正式数据 cp 过来的副本）：
  - **消息渲染**（m5_guide）：「任务指南」那条真实消息——四段各自成行、
    两条 Gerrit 链接**连同 `[#1]` 嵌套方括号整条可点**、末尾云文档链接正常，
    `.lmsg.hit` 描边并滚到视野内。群卡片（m4_cards）：29 张卡片全部渲染成
    标题条+正文、113 个链接、23 个 `@名字`（open_id 已吞）、
    **正文里 `](http` 的残留 = 0**。
  - **图片**（m3_imgs）：p2p 会话里 4 张真图渲染出来（`naturalWidth>0`，
    截图肉眼可见照片），`assets/lark/` 按 key 落盘；同一 key 第二次请求
    `cached:true`、1.4s → 0.2s。`/assets/lark/<png>` 回 200 / 542411 字节，
    `..` 穿越和别的子目录都回 404。
  - **缓存预热**（c1_warm）：boot 后 22s 内 2 个池子会话进常驻缓存
    （msgCounts 30 / 59——消息条目那个已经翻到目标那一页），
    localStorage 存了 65KB；单击「任务指南」**173ms 内**（含 120ms 人为等待）
    命中并高亮，对比冷路径 ~1.5s+翻页。
  - **图**（g21_shapes / g23_fold / f2_fold）：14 个节点 3 类形状
    （标签实心圆 / 链接菱形 / 飞书空心环）配色各异且统一；标签半径随分量
    4.5→11.5（z03 `gw=1` 最大最亮、飞书 `gw=.167` 最小）；Ctrl+单击 z03 →
    14→6 个点、`.gfold` 虚线外圈 + 角标「8」（transform 修好后偏到右上）、
    **gerrit ~ z03 冒出虚线合成边**且 title 写「经由 2 个被折叠的条目相连」；
    再 Ctrl+单击复原；同一次运行内 reload 后折叠态仍在。
  - **底栏 / 设置台**（s1 / s2）：底栏「taglens · 浏览器 · host」+ ◐ ? ⚙，
    点开向上弹菜单 6 项；设置台左导航 7 项（两组）+ 右侧内容，快捷键节 12 个
    绑定全部显示，录制/冲突提示/恢复默认可用。
  - **拖拽**：平铺视图把第 1 行拖到第 3 行之后 → 顺序确实变了，9 个条目
    `meta.ord` 落盘（1024 间隔）；标签视图把「V851开发手册」拖到 gerrit 组 →
    `tags` 从 `[分离屏]` 变成 `[gerrit]`（旧边删了），toast 正确。
  - 单测 `build\taglens_tests.exe` → **ALL TESTS PASSED**（新增 4 组消息解析
    罐头用例：`<p>` 换行、卡片壳、image/file 保 key、deleted 跳过）；
    e2e `python tests/e2e_journey.py 8796`（**独立数据文件**）→
    **ALL PASSED: 40 ok**。全程控制台零报错。

- v2.11.1 四修（2026-08-07 用户反馈）：
  - **飞书全哑**：根因是用户 PATH 被截断（`%APPDATA%\npm` 没了），不是 taglens
    的 bug——但 taglens 现在自己扛住了（坑 Y）。验证：**故意在一个不含 npm 的
    PATH 环境里起服务**，`lark.chats` 照样返回真实会话列表。
  - **设置台被原生预览盖住**：`VEIL_LAYERS` 收敛成一份并补上 `#settings`
    （顺带修好了 `#imp` 那个老笔误）。验证（chrome.webview 桩 + 再调
    `wireShell()`）：开设置 → `preview.veil`，关 → `preview.unveil`，
    开导入 → `preview.veil`。
  - **节点换成图标**：消息=气泡、链接=外链、文件=文档、图片=相框、日历、对勾，
    标签仍是圆点；条目半径 3.2→5.6（图标要认得出得有这个尺寸）。截图确认
    「任务指南」是绿色气泡、url 条目是蓝色外链框。
  - **标签发光**：三层 `drop-shadow` 按 `--gw` 叠出恒星的内芯+外晕，长度乘
    `--sc` 保持屏幕恒定；只给 `.gsym` 上滤镜（给整个 `<g>` 会把名字也糊亮）。
    截图确认 z03（gw=1）有明显光晕、飞书（gw=.167）几乎不发光。
  - **底栏填满**：去掉多余的 `.spacer`（坑 AA）。

- v2.11.2 四修（2026-08-07 用户反馈）：
  - **选中的点变成一大坨橙色**：坑 AB（scale 把描边一起放大）。改成外挂一个
    `circle.gsel` 选中环、悬停放大从 1.4→1.15。实测选中点的图形 11×11px。
  - **图标别五颜六色**：条目图标一律哑光灰（`--g-item`），类型靠**形状**认；
    颜色只留给状态（悬停/选中 accent、标签暖橙）。更贴 Anthropic 那套克制的
    暖中性 + 单一强调色。实测 `.gitem .gsym` 的 fill 只剩两种：常态灰 + 选中橙。
  - **图片改回点开再加载**：`tl.autoimg` 默认关，占位块写「图片 · 点击查看」，
    点一下才走 `lark.resource`；设置台「飞书 › 自动加载图片」可以打开。
    实测进会话 0 张自动加载 / 11 个占位，点一个 → 1 张出图。
  - **换会话给 tween**：`selectLarkChat` 挂 `.lswap`（重播前先摘 class 再强制
    回流，否则同名 class 不会重新触发动画），`lswapin` 淡入 + 上移 6px。
  - **拖拽照 CC desktop 重做**：跟指针走的提示条 `#dragTip`（组上显示
    「移到「X」下」/ Ctrl 时「再挂一份到…」，行间显示「移到这里」）、自绘拖影
    `.dragghost`（系统那张半透明截图太糊）、组行高亮 + 整组套圆角框
    `.gwrap.dropgroup`、落点是带圆头的细线而不是 inset 阴影。
    **坑**：document 级 dragover 里 `ev.target` 可能就是 document 本身，
    没有 `closest`，要先判存在。
  - 顺带修好用户机器上被截断的 PATH（见坑 Y；备份在 `.debug2\userpath.bak.txt`）。

- v2.11.3 三修（2026-08-07 用户反馈）：
  - **图标改成线稿 + 圆头圆角**：之前是实心块（方框、折角文档、尖角日历），
    观感生硬。现在全部 `fill:none` + `stroke-linecap/linejoin: round`，
    单一线宽（1.55 屏幕 px，除掉 scale）——圆润克制，是 Anthropic 那套线条语言。
    条目半径 5.6，26px 放大图确认过每个形状都对。
    顺带把上色收敛到**一个变量 `--gc`**：状态规则只改 `--gc`，形状规则各按自己
    的方式用（圆点 `fill`、线稿 `stroke`）。改线稿之前每条状态规则都写 `fill`，
    换成描边后就得每条再补一遍 `stroke`，特异度必然打架。
  - **拖拽改成"空开一格"**（照 CC desktop，不再画细线）：落点插一个
    `#dropSlot` 虚线空位，`slotgrow` keyframes 从 0 长到 30px，把下面的行推开，
    腾出位置给拖着的那一项。落点变了才搬（dragover 每帧都触发，不判就一直抖）。
    悬在标签上时**整组加深**（`.gwrap.dropgroup` 叠 26% 黑 + accent 内描边），
    组行本身提亮 —— 和 CC 的那张图一致。
  - **飞书报错不再是乱码**：`proc.cpp` 新增 `to_utf8()`——先判是不是合法 UTF-8，
    不是就按 **ANSI 代码页**（这台机 936/GBK）翻一遍。cmd 自己的报错走的是
    ANSI，原样进 JSON 就是一坨方块，v2.11 排这个 bug 被坑了两次。
    另加设置台「飞书 › 连接自检」按钮，直接把原始错误贴出来。
    **本轮没能复现用户报的"又拉不到"**：live 8787 的 `lark.chats` /
    `lark.chatmsgs` / `lark.resource` 三个 op 全部正常，5 个并发 lark-cli 也全
    成功（排除 `~/.lark/locks` 争用）；调试实例上走真实点击也拿到 40 会话 /
    30 消息。判断是修好之前的残留观察，但把"下次再出就能看懂"这条补上了。

- **v2.11.3→v2.12 透镜语义大改**（2026-08-07 用户要求；**动了库 + 数据格式**）：
  透镜从「各自持有一整套标签关系」改成「**取景范围**」：
  - **关系变成全局唯一的一套**，都挂在 `snapshot.base` 那个 system 下。
    应用层所有边的读写/查询一律用 `store.base()`，**再也不要用 `active()`**
    ——active 现在只表示"选中了哪个取景范围"。
  - `system` 加 `root`（收窄到的标签 id，空 = 不收窄）；新 op
    `system.setroot {id, root}`；`system.activate {id:""}` = 「无透镜」。
  - `active` **允许为空**，`ensure_active_valid()` 不再硬挑一个顶上；
    归档当前透镜就退回「无」。
  - `delete_system` **不再删边**（关系是全局的，不该跟着某块透镜陪葬）；
    base 被删时 `ensure_base_valid()` 把边搬到另一个 system。
  - `system.fork` 退役旧义（没有"另一套关系"可复制了），改成**复制取景范围**。
  - 收窄的实现放在**前端**：`/api/state` 照旧返回全量（标签菜单等都要全量），
    多给一个 `root`；前端 `scopeSet()` 算出子树 id 集合，三个视图共用
    `inScope()` 过滤。收窄时「未打标签」整节和图上的孤点都不画——它们本来
    就不在任何标签底下。
  - **迁移 v3→v4**（`merge_edge_systems`，纯函数 + 单测）：把所有透镜的边合并
    到 base（边最多的那块当 base，绝大多数情况 id 不变），按 (child,parent)
    去重，**并且查环**——两块透镜各有 X→Y 和 Y→X 时合并会成环，库层 restore
    不查环，这里不拦就会留下一张非法的图。首次迁移前把原文件备份成 `*.v3.bak`。
    真机实测：只有一块透镜有 11 条边，另两块是空的 → 0 重复 0 成环，无损。

- v2.12 验证：单测 **ALL TESTS PASSED**（新增 root 校验、active 可空、
  合并去重/拒环三组）；e2e **ALL PASSED: 46 ok**（第 8/9 节按新合同重写，
  多了 6 条：范围落库、范围只能是标签、范围可清空、「无」合法、无透镜下
  关系照旧、fork 复制范围）。真机数据迁移后 14 条目 / 11 条边一条不少，
  `.v3.bak` 已生成。UI 实测：选中 root=z03 的透镜后，范围集合 8 个（**不含
  z03 自己**），平铺 6 行、标签视图顶层变成「分离屏 / 主机」、链路图 z03 消失
  只剩子树；点「无」回到 14 个节点全图。

- **v2.12→v2.13 透镜再简化 + 两个 bug**（2026-08-07 用户反馈）：
  - **透镜不再是独立实体，直接就是标签**（用户嫌 v4 那层 `root` 是多余的中间层）。
    `snapshot.lenses` = 一串标签 id，`active` = 选中的标签 id。新 op
    `lens.add / lens.del / lens.move / lens.activate`；`system.*` 那一套整体
    退役（system 现在纯内部）。任务挂的也改成透镜标签，`prune_systems` 按
    透镜栏剪。迁移 v4→v5（`retire_lens_systems`）：**旧透镜全部删掉**
    （用户明确要求），只留 base 一个 system，透镜栏和 active 清空，
    备份 `*.v4.bak`。
    交互：把标签**拖进「透镜」那一栏**就是加一块透镜（拖非标签会拒绝并说明）；
    透镜行之间互拖调顺序；右键「移出透镜栏」。
  - **bug：直属于范围标签的条目会整个消失**。收窄时范围标签自己不画，于是
    「父端 = 范围标签」的那些边在树视图/图里两头都接不住（父不在 `tagIds`
    里）。修法：单独收一遍 `e.parent === scopeRoot()` 的条目——树视图里排在
    标签组前面当"第一层"，图里补成节点。**收窄的实现里，凡是按"父端在不在
    范围内"分支的地方，都要记得范围标签自己是被摘掉的那一个。**
  - **bug：先折子标签、再折父标签，子标签赖着不走**。`renderGraph` 算完
    `hidden` 之后无脑把**所有**折叠标签都从 hidden 里捞回来（"折叠标签自己
    当然还在"），于是已经折叠的子标签也被捞了回来，看起来像父标签折不动。
    修法：只捞**没有被别的折叠标签罩住**的那些。

- v2.13 验证：单测 **ALL TESTS PASSED**（透镜=标签那组：幂等、只收标签、
  排序、删标签连带清透镜栏和 active）；e2e **ALL PASSED: 47 ok**（第 8/9/10-11
  节按 v5 合同重写）。真机数据迁移：26 条目 / 25 条边一条不少，退役旧透镜 2 块，
  `.v4.bak` 已生成。UI 实测：拖 z03 进透镜栏 → 选中后范围 8 项（不含 z03），
  **任务指南 / z03构建群 这两个直属条目在树视图顶层和图上都在**（bug 1）；
  无透镜下先折「主机」（24 点、主机仍在）再折「z03」→ 18 点、**主机消失**（bug 2）。

- **v2.13→v2.14 删任务 + 标签可拖 + 飞书文档读正文**（2026-08-10 用户反馈）：
  - **「程序任务」这套概念整个删掉**。删 `src/tasks.hpp/.cpp`、`task.*` 六个 op、
    `--tasks` 参数（保留但忽略，老快捷方式不至于起不来）、`state.tasks`、
    侧栏任务分区与 `taskMenu`、v1 任务文件迁移（`looks_like_v1_tasks` /
    `migrate_v1_tasks` 一并退役——那次一次性迁移 2026-08-05 就跑完了，
    `taglens_tasks.json.v1.bak` 还在盘上）。`app::app_error` 原来住在 tasks.hpp
    里，独立成 `src/app_error.hpp`；**`sync.cpp` 原来是靠 tasks.hpp 顺带吃到
    `<taglens/taglens.hpp>` 的**，删完就编不过了，补了直接 include。
  - **标签节点在「标签」「链路图」里也能拖**。`wireRowDrag` 拆成
    `wireRowDragSource`（dragstart/dragend）+ 落点那一半：标签组行只要源那半
    （标签之间没有"顺序"可调，落在标签行上一律是改挂，那是 `wireTagDrop`
    的活；两套 dragover 挂同一行会互相抢 `.dropinto`）。成环在前端先拦
    （`dropRefusal` 走 `descOf`），红边 + 说明，不用等后端红 toast；
    另外 `tag.apply` 是**批量 op，成环装在 `errors[]` 里返回 ok 不抛**，
    以前不看这一眼会在什么都没发生时报"已改挂"。
    图上没有 HTML5 拖放（SVG 不吃 `draggable`），所以复用已有的
    mousemove 拖节点：拖出画布悬到 `#secLens` 上时 `elementFromPoint` 自己
    做命中，此时**冻住节点不再跟指针跑**（不然一松手点被甩到画布外）。
  - **飞书文档在 taglens 里读到真正的正文**（用户第 3 条：授权起不来）。
    根因不是 bug：wiki/docx 要过**设备可信**墙，而预览的 WebView2 profile
    是独立 profile，在飞书眼里永远是一台没绑过的新设备，于是每次都停在
    「立即授权」——那是机器级安全策略，**页面里绕不过去**（v2.7.1/v2.8 那条
    深链 + revealHandlerWindow 的链路仍在，但每次都要用户在客户端确认一次）。
    换条路：正文用**用户身份的 API** 取（`lark-cli docs +fetch --doc-format
    markdown`，用户本来就有这篇文档的权限），新 op `lark.doc`（锁外），前端
    `mdDoc()` 自己渲染。CLI 的 markdown 导出会残留一批 DocxXML 片段
    （`<callout>/<table>/<grid>/<figure>/<source>/<cite>/<chat_card>`）——
    走 `DOMParser` + **白名单消毒器**重建 DOM（属性一律不抄，要用的自己造），
    绝不把远端 HTML 塞进 innerHTML。图片是带签名的直链（约 1 小时过期），
    所以正文缓存进 localStorage 先上屏、每次打开都后台重取一遍。
    **url 里的 `#fragment` 必须先剪掉**：CLI 会把它当 block range，只回一小段
    （「主机烧录soc」那条就是 `#share-…`，不剪只有 134 字）。
    头部一枚「看网页 ⇄ 读正文」，选择记 localStorage。

- v2.14 验证：单测 **ALL TESTS PASSED**（新增 `parse_lark_doc` 三组：标题拆壳、
  无壳原样、空正文报人话/失败抛）；e2e **ALL PASSED: 47 ok**（`task.*` 改成
  断言"未知操作"、`state` 里不再有 `tasks`、新增 `lark.doc` 空链接报人话）。
  真机 UI（8803 跑生产数据副本，CDP 截图）：
  - 四篇飞书文档全部读到正文——高通8625 LE构建指导（11785 字 / 32 图）、
    V851开发手册（13513）、AIPL 日志导出手册（15784）、主机烧录soc（带
    `#share-` 的那条，剪掉 fragment 后拿到全文 32 图）；截图 `.debug2/n4_doc_wide.png`
    （标题+正文+真图片）、`n5_table.png`（表格 + 带语言标的代码块）、
    `n6_callout.png`（高亮块 + 📄 文档引用 chip）。
  - 「看网页 ⇄ 读正文」来回切并落 localStorage。
  - 树视图 15 个标签组行全部 `draggable`；拖「主机」进透镜栏 → 透镜栏多一条；
    拖 z03 到它的子标签「主机」上 → `dropbad` + 「不能把「z03」挂到自己的
    子标签下」；拖 gerrit 到主机 → 边真的建上了。
  - 图上拖「分离屏」节点到透镜栏 → 加成透镜；拖非标签（V851）过去 →
    toast「只有标签能当透镜」、透镜数不变、**节点仍在视口内**（没被甩出去）。
  - **壳内那条路**（stub 掉 `chrome.webview` 记 postMessage，然后重调
    `wireShell()` —— 见坑 Z 的测试注记）：选普通链接 → 发 `preview`（照旧）；
    从链接切到飞书文档 → 发 **`preview.close`** 且 `viewDoc` 可见（原生预览
    是系统窗口，不收起来会盖住正文）；文档在「看网页」模式下 → 又发 `preview`。
  - 真机重启后 `taglens_shell.log` 有 `msg: preview.close`；`/api/state`
    已经没有 `tasks` 键；生产数据 26 条目 / 26 条边一条没动。

- **v2.14→v2.14.1 设备可信墙打通**（2026-08-10 用户反馈：「点击授权后我飞书客户端
  没有任何消息，我无法进行授权」）：
  - **先把链路查清了**（工具见 §9 第 4 条）：预览里 wiki 页 → 「禁止预览 / 去处置」
    → `security.feishu.cn/conditionalaccess/deny/?…deviceChallenge={nonce,challengeType:7}`
    → 「立即授权」→ 页面顶层导航到
    `lark://applink.feishu.cn/client/security/bind_device?challenge[nonce]=…&uid=…`
    → 壳取消导航、ShellExecuteW 交给系统 → `Feishu.exe -- --open-url="%1"`。
    每一环都是对的，`hr=42`（>32 = 成功启动处理程序）。
  - **两个把人带偏的发现**：① 客户端处理成功**完全静默**——`needCertVerify:false`
    的挑战不弹窗、不发消息、`账号安全中心` 里也不会多一条，所以「没有任何消息」
    有一半是正常表现；② 上一轮 v2.8 拿来当证据的那两条「授权操作通知」其实是
    **lark-cli 的 OAuth 通知**，跟设备授权无关（已在坑 AF 更正）。
  - **真凶**：这台机器的飞书客户端**已经不处理 `--open-url` 了**。用无害深链
    A/B 测出来的——`chat/open` 也一样毫无反应（warm / cold / ShellExecute /
    直接 `--open-url` 四种打法全试过）。**把客户端整个重启之后，同一条
    bind_device 深链立刻生效**，设备静默通过，刷新页面就看到正文；再测
    `chat/open`，客户端正常跳会话了。
  - **顺手确认了一件重要的事**：用户日常 Edge 里同一篇 L4 文档是**能看的**——
    所以设备可信是**按浏览器 profile** 记的，不是机器级（v2.7.1 那句"机器级"
    是错的），`.webview2\` 这个 profile 需要自己过一次，过完持久。
  - **落到产品里**：① 壳在转发外部协议时给界面发
    `{ev:"extlink",scheme,kind}`（`kind="bind_device"` 特判）；② 预览**上方**
    挤出一条提示条（不能做浮层——原生预览压着一切 DOM，坑 Z），写明"客户端不会
    弹窗，等两三秒点重新加载"，带「重新加载」和「重启飞书客户端」两个按钮，
    4 秒后还自动帮刷一次；③ 新 op `lark.restartclient`（kill + 按注册表解析出的
    exe 重新拉起，界面上先弹确认）；④ 被我们主动取消的导航会以
    `OPERATION_CANCELED` 回到 `NavigationCompleted`，那不是失败，别再弹
    「预览加载失败」。
  - 按用户要求**默认仍是「读正文」**（`lark.doc`，不依赖任何授权），网页版一键切。

- v2.14.1 验证：单测 **ALL TESTS PASSED**；e2e **ALL PASSED: 47 ok**。真机：
  - 预览里 `高通8625 LE构建指导`（L4-机密）**网页版正文完整显示**——截图
    `.debug2/u1_final.png`（飞书原生 UI：目录树、分享/编辑按钮、真图片），
    `blocked=false`；另外三篇 L4 文档同样 `blocked=false`。
  - 提示条实测：触发 `extlink` 后 `#pvNotice` 从 hidden 变可见、文案正确，
    `#pvHost` 高度 710 → 669（说明壳按新矩形把原生预览下移了，提示条没被盖住）。
  - `lark.restartclient` 实测返回 `{"killed":true,"ok":true,"exe":"…\Feishu.exe"}`；
    重启后 `chat/open` 深链恢复（客户端跳到 `账号安全中心`，截图
    `.debug2/t2_applink_now.png`）。

- **v2.14.1→v2.15 七连改**（2026-08-10 用户清单）：
  - **① 深色标题栏**：`darkFrame()` 走 DWM 的 `DWMWA_USE_IMMERSIVE_DARK_MODE` +
    `CAPTION_COLOR/BORDER_COLOR/TEXT_COLOR`（Win11 22000+）。**没有改成自绘无边框
    窗口**——那样要自己接管拖动/双击最大化/贴边分屏/高对比度，代价远大于收益。
    `dwmapi.dll` 是运行时 LoadLibrary，老系统拿不到就静默保持系统默认。
  - **② 顶栏**：搜索和飞书从侧栏搬到 `<header>`（照 CC desktop：左边一个折叠侧栏
    的图标钮、中间带放大镜的搜索框、右边飞书）。折叠靠 `body.sidehid`
    把 `#side` 宽度收到 0（`Ctrl+B`，状态进 localStorage）；收完 `setTimeout(reframe)`
    重新量一次原生预览的矩形，不然预览还盖在旧位置。
  - **③ 「新条目」进右键**：侧栏那个按钮删了，入口是 `newItemEntries(intoTag)`，
    挂在平铺/标签的空白处（`#poolWrap` 的 contextmenu，命中 `.prow/.grow` 就让行
    自己处理）、标签行、链路图空白处、图上标签节点。**在标签上新建 = 建完自动
    挂到它下面**（`add.intoTag`，submitAdd 收尾时 applyTag 一下）。
  - **④ 透镜 → 过滤器（v6）**：库层 `struct lens{id,name,members[]}`，配套
    `add_lens/rename_lens/delete_lens/lens_add/lens_del/move_lens`；`delete_item`
    顺手从所有过滤器成员里剪掉。**范围计算在前端 `scopeOf()`**，返回
    `{inc, struct, all}` 三个集合——`inc` 是"包含"（挑中的项 + 挑中标签的整棵子树），
    `struct` 是"只画"（inc 的祖先标签，画淡一档 `.structonly` / `.gstruct`）。
    三个视图都改成"标签看 `all`、条目看 `inc`"，`renderTree` 里那句
    `if (!inScope(e.parent)) return` 是关键：父端画不出来的边根本没处挂。
    挑选对话框 `#pick` 的列表按标签层级缩进（`tagTreeOrder()`）。
    迁移 `migrate_lens_filters` **必须在 JSON 层做**（`lenses` 元素从字符串变成
    对象，反射解析撞上字符串会直接吃掉）；每块旧透镜变成同名过滤器、成员就是
    原来那个标签，语义等价。
  - **⑤ 平铺默认含标签**：`#chkShowTags` 连同设置台那一行一起删了。标签本来就是
    条目，藏一半只会让人找不到。
  - **⑥ 标签父子互斥**：规则做在库层 `add_edge` 里（不是 app 层），因为这是
    "一个条目身上的标签集合"的语义不变量。两个方向**故意不对称**：打更具体的 →
    静默取代上级并把被取代的返回给调用方（`tag.apply` 转成 `replaced[]`，界面
    toast「已用 X 取代更笼统的 Y」）；打上级 → 抛 `tag_error` 并说清是谁挡的。
    成环回滚那条路要**把被取代删掉的边还回去**，否则一次失败的插入会顺手吃边。
    历史数据由 `prune_redundant_edges` 清一遍（幂等，有单测）。
  - **⑦ 层级标签菜单**：菜单从「`#menu` + 单个 `#submenu`」改成**面板栈**
    （`MENU_PANELS`，预置 6 层）。`buildPanel(level, entries)` 认 `sub` 是数组
    或生成器；有 `fn` 又有 `sub` 的项，**点自己 = 执行，悬停才展开**（打标签和
    往里钻是两件事）。`closeFrom(level)` 收深层。`tagTreeEntries()` 按
    根标签 → 悬停展开子标签生成，`tagSubFor` / `parentSubFor` 共用。

- v2.15 验证：单测 **ALL TESTS PASSED**（新增过滤器增删改排序/成员剪除、父子互斥
  两个方向、`migrate_lens_filters` 幂等、`prune_redundant_edges` 幂等）；
  e2e **ALL PASSED: 53 ok**（第 8/9 节按 v6 合同重写，新增 9b 节验父子互斥）。
  真机（8804 跑生产数据副本，CDP 截图）：
  - 迁移无损：27 条目 / 27 条边一条不少，4 块旧透镜 → 4 个同名过滤器，
    `.v5.bak` 已生成；生产库同样迁移干净。
  - 顶栏/折叠：`.debug2/w1_top.png`（顶栏 + 过滤器列表 + 平铺含标签）、
    折叠后 `#side` 宽度实测 0。
  - 过滤器语义：选「任务」→ `inc` 21 项、`struct` 3 个（gerrit / aipl / ilgx），
    树视图里这 3 个是**淡体斜字**且底下只有被包含的那几项
    （`.debug2/w2_tree.png`）；图上同样淡一档（`w3_dag.png`）。
  - 右键：平铺空白 → `＋ 新条目… | 文字/链接/文件/图片 › | ＋ 新建过滤器…`；
    标签行 → `＋ 新条目…（挂到「任务」下）` 打头；图上空白也有。
  - 层级标签菜单：第 1 层是根标签（任务/aipl/gerrit/ilgx），悬停「任务」
    第 2 层出它的 6 个子标签（`w6_tagsub.png`）。
  - 父子互斥（真机 API）：挂「任务」→ 再挂子标签「日志可观测性优化」得
    `replaced=['任务']`、最终只剩子标签；反过来再打「任务」被拒，
    错误原话「「任务」是「日志可观测性优化」的上级标签，已经隐含在里面了……」。

- **v2.15→v2.16 三连修**（2026-08-11 用户反馈）：
  - **自绘标题栏**（`shell.cpp` 的 `WM_NCCALCSIZE` / `WM_NCHITTEST`）。做法是
    Chromium 那套，**不是"无边框窗口自己实现一切"**：
    · `WM_NCCALCSIZE`(wParam=TRUE) 返回 0 → 非客户区没了，客户区 == 窗口矩形；
      **窗口样式仍然保留 `WS_OVERLAPPEDWINDOW`**，所以 Aero Snap、贴边分屏、
      最大化动画、系统菜单一个没丢（这就是不能改 `WS_POPUP` 的原因）。
    · **最大化时必须往里缩一个边框厚度**（`SM_CXSIZEFRAME + SM_CXPADDEDBORDER`，
      按 DPI 取），不缩的话内容会被挤出屏幕外。
    · `WM_NCHITTEST` 自己判：外圈报 HT{LEFT,TOP,BOTTOMRIGHT,…}（拖边改大小），
      顶栏空白报 HTCAPTION（拖窗口 + 双击最大化），**web 上报的"有控件的洞"报
      HTCLIENT**。洞不报的话那几个按钮永远点不到——这是这套东西最容易翻车的点。
    · 洞怎么来：web 每次布局用 `ResizeObserver` 把 `#topbar .nodrag` 的矩形
      （物理 px）发过来（`{op:"caption",h,holes[]}`）。**WebView2 没有
      `-webkit-app-region: drag`**（那是 Electron 的），只能这么报。
    · 创建窗口后要 `SetWindowPos(..., SWP_FRAMECHANGED)` 踢一次，否则第一帧还
      留着旧的非客户区。最大化状态变了回报 `{ev:"winstate",max}`，界面换图标 +
      重报洞（客户区原点变了）。
  - **子菜单飞到底部**：v2.15 的面板栈只给 `#menu`/`#submenu` 写了样式（CSS 按
    id 选），`#submenu2..5` 没有 `position: fixed`，于是变成页面最下面一条横着
    的 div。**加面板就得同时加样式**——改成按 `.menupanel` 类选，以后再加层不用动 CSS。
  - **侧栏两块各自滚**：`#sideScroll` 改成 `overflow: hidden` 的 flex 列；
    `#secLens` 封顶 38% 高、`#lensList` 自己滚；`#secPool` 占满剩余，seg 那条
    `flex: none` 钉住、`#poolWrap` 自己滚。两个滚动区都上 `scrollbar-gutter: stable`
    ——**滚动条出现不再改变行宽**（用户原话："滑动条出来后三视图 UI 会被压缩一点"）。
    链路图那块要 `#side.dagmode #poolWrap { display: none }`，否则图会多一条滚动条。

- v2.16 验证：单测 **ALL TESTS PASSED**；e2e **ALL PASSED: 53 ok**。真机（壳）：
  - **命中测试逐点验过**（`.debug2/hittest.ps1`，直接给窗口发 `WM_NCHITTEST`，
    比"拿鼠标试"精确）：顶栏空白 → HTCAPTION；logo / 飞书 / 关闭钮 → HTCLIENT；
    左右边缘 → HTLEFT / HTRIGHT；内容区 → HTCLIENT。
  - 最大化按钮实测生效、图标换成"还原"、内容铺满不溢出（`.debug2/z3_max.png`）。
  - 子菜单：第 2 层 `position: fixed`，贴在第 1 层右边、和锚点对齐
    （`.debug2/z4_scroll.png` 里同时能看到三层菜单）。
  - 滚动：池子列表滚 200px 后 seg 仍在原位（top=230 不变）、宽度不变（313px）；
    塞 8 个过滤器后透镜列表自己出滚动条（封顶 167px），seg 照样在它下面。

- **v2.16→v2.17 九连（做完 7 条）**（2026-08-14 用户清单）：
  - **① 顶栏拖不动**（坑 AI）：v2.16 那套 `WM_NCHITTEST` 判 HTCAPTION 是**死代码**。
    `.debug2/hittest.ps1` 当时"验过"，但那是我们自己 `SendMessage` 去问的——
    真鼠标落在 **WebView2 的子窗**上，父窗压根收不到 NCHITTEST。改成网页那边
    `mousedown` 时发 `{op:"win.drag"}`，宿主 `ReleaseCapture()` +
    `SendMessageW(WM_NCLBUTTONDOWN, HTCAPTION, …)`，之后拖动/贴边分屏/Aero Snap
    全是系统原生行为。`WM_NCCALCSIZE` 也从"吃掉整个非客户区"改成**只吃标题栏**
    （左右下边框留给系统，那三条边系统自己能拉）；上边缘因此成了客户区，网页在
    顶部 4px 内发 `HTTOP` 补上。**教训：验窗口消息路由，别用自己发的消息当证据。**
  - **② 拖项到标签打不上**（v6 后遗症）：原顺序是"先 tag.apply(新) 再 edge.del(旧)"。
    v6 的父子互斥让这个顺序必错——拖到**下级**标签时新标签会顺手删掉旧边，随后的
    `edge.del` 抛「边不存在」，异常被 catch 吞掉**连 refresh 都不跑**；拖到**上级**
    标签时 tag.apply 直接被拒。改成**先摘旧的再打新的**（拖动语义是"移动"不是
    "再加一个"），失败时把旧标签还回去。顺带给平铺里的标签行挂上 `wireTagDrop`。
  - **③ 删预览顶部栏**：`#insHead` 整条删掉。动作挪进 `itemMenu`（读正文⇄看网页 /
    刷新预览 / 关掉预览）。**为什么入口只能在侧栏**：原生预览是系统窗口、压在 DOM
    之上，预览区域里的右键网页收不到。
  - **④ 工作区 + 文件夹视图**：服务端只加**无状态**的 `fs.list`（一次一层）；工作区
    路径存前端 localStorage，"实时"靠 2.5s 轮询（只在文件夹视图可见时跑）——
    服务端零后台线程那条不变量不破。`fs.pick` 用 PowerShell 的
    `FolderBrowserDialog`（**-STA 必须给**）——这台机器的 MinGW include 是精简版，
    **没有 shlobj.h / IFileOpenDialog**，原生对话框编不出来。
    路径**一律 fsNorm 成反斜杠**：混着 `/` 和 `\` 写会让 `ui.fsOpen` 那个 Set 查不中，
    表现是"点展开没反应"（我自己踩了一次）。
  - **⑤ 缓存标签页**：`preview.close` 不再 `Navigate(about:blank)`，改成
    `put_IsVisible(FALSE)` + **`put_IsMuted(TRUE)`**（QI 到 `ICoreWebView2_8`，
    老 runtime 拿不到就只是不静音）。`preview` 收到同一个 url 时直接显示，
    日志打 `preview cache hit`。真要丢页面走新的 `preview.drop`（右键那条用）。
  - **⑥ 集成三件套**（先探明这台机器的实际安装形态再写，别照"应该有"写）：
    · Windows Terminal：`wt.exe` 在 PATH（WindowsApps 垫片），`-d <工作区>` 起；
    · **Claude Code 这台机器上没有 CLI**，装的是 MSIX 桌面版
      `Claude_pzs8sxrjxfjjc!Claude`。MSIX 的 exe 在 WindowsApps 下**按路径起会被拒**，
      正解是 `explorer shell:AppsFolder\<AUMID>`。代码里 CLI 优先、桌面版兜底
      （桌面版自己管项目目录，带不了 cwd）；
    · cc-switch：桌面版装在 `%LOCALAPPDATA%\Programs\CC Switch\cc-switch.exe`，
      不在 PATH，另有 AUMID `com.ccswitch.desktop`；两条都试。
    `sh.run` 会 `ExpandEnvironmentStringsW`——ShellExecuteW 自己不展开 `%VAR%`。
  - **注**：⑥ 是**起外部窗口**，不是把终端嵌进 taglens。真嵌要 ConPTY + xterm.js
    （得先把 xterm.js vendored 进来），是另一件事，见 §11 待办。

- v2.17 验证：单测 **ALL TESTS PASSED**；e2e **ALL PASSED: 57 ok**（新增 `fs.list`
  坏路径/能读、`sh.run` 空名/起不来四条）。真机（壳）：
  - 文件夹视图读到 32 行，展开 `src/` 后 43 行、含 `main.cpp`；
  - 预览缓存：同一篇飞书文档收起再打开，日志 `msg: preview cache hit`（零加载）；
  - 三件套实测 `ok:true`：wt 在工作区开、cc-switch 起来了、Claude 桌面版起来了
    （测完顺手把开出来的窗口关了）；
  - `#insHead` 已不存在，飞书文档铺满整个右侧（`.debug2/aa1_nohead.png`）。

## 14. 接手指南（接手的第一个小时）

### 14.1 先跑起来（约 10 分钟）

1. **别急着编译**，先看服务是不是已经在跑：`netstat -ano | grep 8787`。
   在跑就直接双击 `build\taglens_shell.exe`（它探到端口有人听就不会重复起服）。
2. 要重新构建：`build.cmd`（顺带跑单测，期望 `ALL TESTS PASSED`）+
   `build_shell.cmd`（产出壳 + 拷 WebView2Loader.dll）。
   **编译前先杀掉在跑的 `taglens_server.exe` / `taglens_shell.exe`**，
   否则 ld 报 Permission denied（坑 E——上个会话起的进程很可能还活着）。
   工具链不在 PATH 里就先
   `export PATH="$(cygpath -u "$TMP/msys64/ucrt64/bin"):$PATH"`。
3. 冒烟：壳起来后侧栏能看到条目 → 点一个链接条目，网页应该**直接出现在中间**。
   出不来先看 `taglens_shell.log` 的 `pvnav:` 和 `z[...]` 两行（坑 O 全家）。

### 14.2 认清三条边界（读代码前先有的心理模型）

- **库 / 应用 / 前端**：`include\taglens\taglens.hpp` 是纯语义库（无 I/O，
  可复用，改它要跟着改 `tests.cpp`）；`src\` 是这台机器上的应用层；`web\` 是
  全部交互。**近几轮 90% 的需求都只改 `web\app.js`。**
- **server / shell**：`taglens_server.exe` 只做 HTTP + JSON + 子进程；
  `taglens_shell.exe` 只做窗口 + 两个 WebView2 + 消息转发。两者之间是
  `chrome.webview` 的 `{op:…}` 消息协议（`wireShell` ↔ `shell.cpp` 的
  `on_web_message`），**新增壳能力就是加一个 op 名**。
- **锁内 / 锁外**：见 §5 结尾。打网络或起子进程的 op 必须走锁外早返回分支。

### 14.3 改动前的三个自检

1. **这事该在哪层做？** 能在前端做完的别动 C++（重编译 + 杀进程 + 重启，
   代价是刷新的 20 倍）。要存新字段先想 `meta` 够不够（`map<string,string>`，
   加 key 后端零改动）。
2. **会不会碰不变量？** §1 那张表是硬的：只有 `kind=="tag"` 能当父端、边按透镜
   隔离、`ext` 幂等、服务端不许长后台线程。
3. **怎么证明改好了？** 写下这一条的**验收判据**再动手。判据必须是用户视角的
   （「截图里能看到真实的飞书文档」），不是实现视角的（「pvnav 返回 ok」）——
   坑 T 的三次事故都是判据选错。

### 14.4 提交与交接

工作树还没提交（§12），要打第一个提交请先读那节的 dll 决定。
每轮改完请顺手更新本文档的：§2（加一段演进说明，讲**为什么**不是**改了啥**）、
§10（新踩的坑）、§13（这一轮怎么验的）、§11（新发现的限制）。
**文档与代码不符比没文档更糟**：本文档 v2.9 那次通读就揪出六处已经说不准的
旧话（`app.js` 行数、`ui.mode` 取值、早已删掉的 `start_taglens.cmd`、早已做完的
「双视图壳未排期」……），而写下它们的时候每一句都是对的。
