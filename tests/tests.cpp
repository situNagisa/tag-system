// Invariant and behavior tests for the taglens v2.1 library and the app layer
// (JSON reflection, lark import parsers, migrations).
#include <print>
#include <string>
#include <vector>

#include <taglens/taglens.hpp>

#include "../src/json.hpp"
#include "../src/migrate.hpp"
#include "../src/proc.hpp"
#include "../src/sync.hpp"
#include "../src/app_error.hpp"

using namespace taglens;

static int failures = 0;

#define CHECK(cond)                                                     \
	do {                                                                \
		if (!(cond)) {                                                  \
			::std::println("FAIL {}:{}  {}", __FILE__, __LINE__, #cond); \
			failures++;                                                 \
		}                                                               \
	} while (0)

#define CHECK_THROWS(expr)                                                            \
	do {                                                                              \
		bool thrown = false;                                                          \
		try {                                                                         \
			expr;                                                                     \
		} catch (tag_error const&) {                                                  \
			thrown = true;                                                            \
		}                                                                             \
		if (!thrown) {                                                                \
			::std::println("FAIL {}:{}  expected tag_error: {}", __FILE__, __LINE__, \
			               #expr);                                                    \
			failures++;                                                               \
		}                                                                             \
	} while (0)

#define CHECK_THROWS2(etype, expr)                                                   \
	do {                                                                             \
		bool thrown = false;                                                         \
		try {                                                                        \
			expr;                                                                    \
		} catch (etype const&) {                                                     \
			thrown = true;                                                           \
		}                                                                            \
		if (!thrown) {                                                               \
			::std::println("FAIL {}:{}  expected {}: {}", __FILE__, __LINE__, #etype, \
			               #expr);                                                   \
			failures++;                                                              \
		}                                                                            \
	} while (0)

static auto contains(::std::vector<::std::string> const& v, ::std::string const& x) -> bool {
	for (auto&& s : v)
		if (s == x) return true;
	return false;
}

int main() {
	// ============================================================ library v2.1
	store s;
	auto const A = s.create_system("A").id;

	// pool items & per-system implication closure (tags tag tags)
	auto const pic = s.add_item("fanart.png", "e:/x.png", "file").id;
	auto const samus = s.add_item("character:samus", "", item::tag_kind).id;
	auto const metroid = s.add_item("series:metroid", "", item::tag_kind).id;
	auto const nintendo = s.add_item("company:nintendo", "", item::tag_kind).id;
	s.add_edge(A, samus, metroid);
	s.add_edge(A, metroid, nintendo);
	s.add_edge(A, pic, samus);
	{
		auto const eff = s.effective_tags(A, pic);
		CHECK(eff.contains(samus));
		CHECK(eff.contains(metroid));
		CHECK(eff.contains(nintendo));
	}

	// ONLY TAGS MAY BE PARENTS: a file cannot be used as a label
	{
		auto const other = s.add_item("readme.txt", "e:/r.txt", "file").id;
		CHECK_THROWS(s.add_edge(A, other, pic));  // pic is kind=file
		try {
			s.add_edge(A, other, pic);
		} catch (tag_error const& e) {
			CHECK(::std::string(e.what()).find("不是标签") != ::std::string::npos);
		}
		s.delete_item(other);
	}

	// a tag that is in use cannot be demoted to a content kind
	CHECK_THROWS(s.update_item(samus, "", "text", ""));
	s.update_item(nintendo, "", item::tag_kind, "顶层公司标签");  // same kind ok
	CHECK(s.find_item(nintendo)->note == "顶层公司标签");

	// THE v2 CONTRACT: a new system sees every item and none of the edges
	auto const B = s.create_system("B", false).id;
	CHECK(s.items().size() == 4);
	CHECK(s.edges_of(B).empty());
	CHECK(s.effective_tags(B, pic).empty());
	CHECK(s.query(B, "character:*").empty());
	CHECK(s.query(B, "").size() == 4);  // pool is global, edges are not

	// same items can carry a DIFFERENT structure in B
	s.add_edge(B, samus, nintendo);
	CHECK(s.effective_tags(B, samus).contains(nintendo));
	CHECK(!s.effective_tags(B, samus).contains(metroid));
	CHECK(s.effective_tags(A, samus).contains(metroid));  // A unchanged

	// edge validation
	CHECK_THROWS(s.add_edge(A, pic, samus));              // duplicate
	CHECK_THROWS(s.add_edge(A, samus, samus));            // self
	CHECK_THROWS(s.add_edge(A, pic, "nope"));             // unknown item
	CHECK_THROWS(s.add_edge("nope", pic, samus));         // unknown system

	// cycle rejection carries the path
	try {
		s.add_edge(A, nintendo, samus);
		CHECK(false);
	} catch (tag_error const& e) {
		CHECK(::std::string(e.what()).find("→") != ::std::string::npos);
	}
	CHECK(s.edges_of(A).size() == 3);  // rolled back

	// query language
	CHECK(contains(s.query(A, "character:samus"), pic));
	CHECK(contains(s.query(A, "name:fanart*"), pic));
	CHECK(contains(s.query(A, "has:ref"), pic));
	CHECK(contains(s.query(A, "is:tag"), samus));
	CHECK(!contains(s.query(A, "is:tag"), pic));
	CHECK(contains(s.query(A, "is:untagged"), nintendo));  // nothing above it
	CHECK(contains(s.query(A, "\"character:samus\""), pic));
	CHECK(contains(s.query(A, "company:* -name:fanart*"), samus));
	CHECK(!contains(s.query(A, "company:* -name:fanart*"), pic));
	CHECK(contains(s.query(A, "name:fan* OR name:zzz"), pic));
	CHECK_THROWS((void)s.query(A, "\"unclosed"));
	CHECK_THROWS((void)s.query(A, "(a OR"));

	// provenance filtering
	{
		auto const ai_tag = s.add_item("状态:AI猜的", "", item::tag_kind).id;
		s.add_edge(A, pic, ai_tag, "model:demo@1", 0.5);
		CHECK(contains(s.query(A, "状态:*"), pic));
		CHECK(!contains(s.query(A, "状态:*", {.asserted_only = true}), pic));
		CHECK(!contains(s.query(A, "状态:*", {.min_confidence = 0.8}), pic));
		s.remove_edge(A, pic, ai_tag);
		s.delete_item(ai_tag);
	}

	// fork copies edges, not items
	{
		auto const before_items = s.items().size();
		auto const F = s.fork_system(A, "A-fork").id;
		CHECK(s.items().size() == before_items);
		CHECK(s.edges_of(F).size() == s.edges_of(A).size());
		s.remove_edge(F, pic, samus);
		CHECK(s.edges_of(F).size() + 1 == s.edges_of(A).size());  // fork detached
		s.delete_system(F);
	}

	// delete_system keeps the pool; delete_item cleans every system
	{
		auto const before_items = s.items().size();
		auto const T = s.create_system("temp", false).id;
		s.add_edge(T, pic, nintendo);
		s.delete_system(T);
		CHECK(s.items().size() == before_items);
		auto const tmp = s.add_item("everywhere", "", item::tag_kind).id;
		s.add_edge(A, tmp, samus);
		s.add_edge(B, samus, tmp);
		s.delete_item(tmp);
		for (auto&& e : s.edges_of(A)) CHECK(e.child != tmp && e.parent != tmp);
		for (auto&& e : s.edges_of(B)) CHECK(e.child != tmp && e.parent != tmp);
	}

	// find_tag / ensure_tag: content items with the same label are invisible
	{
		auto const file_dup = s.add_item("重名", "e:/dup.txt", "file").id;
		CHECK(!s.find_tag("重名"));
		auto const t1 = s.ensure_tag("重名").id;   // creates a NEW tag item
		CHECK(t1 != file_dup);
		CHECK(s.find_item(t1)->is_tag());
		CHECK(s.ensure_tag("重名").id == t1);       // reuses it
		s.delete_item(file_dup);
		s.delete_item(t1);
	}

	// ext identity + meta
	{
		auto const e1 = s.add_item("导入的", "https://x", "lark-task", "", "lark-task:abc",
		                           {{"due", "2026-08-30"}})
		                    .id;
		CHECK(s.find_by_ext("lark-task:abc")->id == e1);
		CHECK(s.find_by_ext("lark-task:abc")->meta.at("due") == "2026-08-30");
		CHECK(!s.find_by_ext("lark-task:zzz"));
		CHECK(!s.find_by_ext(""));
		s.set_meta(e1, {{"due", "2026-09-01"}, {"x", "y"}});
		CHECK(s.find_item(e1)->meta.size() == 2);
		s.delete_item(e1);
	}

	// item field updates
	{
		auto const u = s.add_item("改前", "", "text", "旧备注").id;
		s.rename_item(u, "改后");
		s.update_item(u, "e:/f.txt", "file", "新备注");
		auto const got = s.find_item(u);
		CHECK(got->label == "改后" && got->ref == "e:/f.txt" && got->kind == "file" &&
		      got->note == "新备注");
		CHECK_THROWS(s.rename_item(u, "   "));
		s.delete_item(u);
	}
	CHECK_THROWS(s.add_item("   "));

	// snapshot roundtrip: aggregates AND through reflection JSON (incl. meta)
	{
		auto const snap = s.to_snapshot();
		CHECK(snap.version == 6);
		auto const text = tj::to_value(snap).dump();
		auto const back = tj::from_value<snapshot>(tj::value::parse(text));
		auto const s2 = store::restore(back);
		CHECK(s2.items().size() == s.items().size());
		CHECK(s2.systems().size() == s.systems().size());
		CHECK(s2.edges_of(A).size() == s.edges_of(A).size());
		CHECK(s2.active() == s.active());
		CHECK(s2.find_item(nintendo)->note == "顶层公司标签");
	}

	// restore tolerance: dangling refs AND non-tag parents dropped, active repaired
	{
		snapshot bad;
		bad.systems.push_back({.id = "s1", .name = "唯一", .created = 1, .archived = false});
		bad.items.push_back({.id = "i1", .label = "ok", .created = 1});
		bad.items.push_back({.id = "f1", .label = "afile", .ref = "e:/f", .kind = "file",
		                     .created = 1});
		bad.edges.push_back({.system_id = "s1", .child = "i1", .parent = "ghost"});
		bad.edges.push_back({.system_id = "ghost", .child = "i1", .parent = "i1"});
		bad.edges.push_back({.system_id = "s1", .child = "i1", .parent = "f1"});  // non-tag
		bad.active = "ghost";
		auto const r = store::restore(bad);
		CHECK(r.edges_of("s1").empty());
		// v4：active 是「取景范围」，可以为空（=「无透镜」看全部）。指向不存在
		// 的透镜时清成空，而**不再**硬挑一个顶上。
		CHECK(r.active().empty());
		CHECK(r.base() == "s1");   // 关系总得挂在一个存在的 system 下
		auto const empty = store::restore({});
		CHECK(empty.systems().size() == 1);  // default system materialized
	}

	// v4：透镜 = 取景范围。归档当前透镜 -> 退回「无」，不再自动跳到别的透镜
	{
		store t;
		auto const one = t.create_system("one").id;
		t.create_system("two", false);
		t.set_archived(one, true);
		CHECK(t.active().empty());
		CHECK_THROWS(t.set_active(one));  // archived
		t.set_active("");                 // 「无」是合法选择
		CHECK(t.active().empty());
	}

	// v6：透镜 = **过滤器**（一组挑进来的项）。标签和普通项都能当成员，
	// 语义差别在读的时候（标签 = 含它标记的一切），库层只管这组集合。
	{
		store t;
		auto const z = t.ensure_tag("z03").id;
		auto const h = t.ensure_tag("主机").id;
		auto const doc = t.add_item("a.md", "", "file").id;

		CHECK_THROWS(t.add_lens("   "));            // 名字不能空
		auto const f1 = t.add_lens("在做的").id;
		auto const f2 = t.add_lens("参考").id;
		CHECK(t.lenses().size() == 2);
		CHECK(t.lenses()[0].id == f1);

		t.lens_add(f1, z);
		t.lens_add(f1, doc);                        // **普通项也能进**（v5 只收标签）
		t.lens_add(f1, z);                          // 幂等
		CHECK(t.find_lens(f1)->members.size() == 2);
		CHECK_THROWS(t.lens_add(f1, "ghost"));      // 成员必须是真实条目
		t.lens_del(f1, doc);
		CHECK(t.find_lens(f1)->members == ::std::vector<::std::string>{z});

		t.rename_lens(f1, "在做的·改");
		CHECK(t.find_lens(f1)->name == "在做的·改");
		CHECK_THROWS(t.rename_lens(f1, "  "));

		t.set_active(f1);
		CHECK(t.active() == f1);
		CHECK_THROWS(t.set_active(z));              // 标签不是过滤器 id 了
		t.set_active("");                           // 「无」是合法选择
		CHECK(t.active().empty());

		t.move_lens(f2, f1);                        // 拖到 f1 前面
		CHECK(t.lenses()[0].id == f2);

		t.set_active(f1);
		t.lens_add(f2, h);
		t.delete_item(h);                           // 删条目 = 从所有过滤器里剪掉
		CHECK(t.find_lens(f2)->members.empty());
		CHECK(t.active() == f1);                    // 但过滤器本身还在
		t.delete_lens(f1);
		CHECK(t.active().empty());                  // 删掉选中的那块 -> 退回「无」
		CHECK_THROWS(t.delete_lens(f1));
	}

	// v6：**一个条目身上的标签之间不许有蕴含关系**。
	//   打上更具体的 -> 静默取代已有的上级；已经挂了更具体的再打上级 -> 拒绝。
	{
		store t;
		auto const sys = t.create_system("S").id;
		auto const big = t.ensure_tag("z03").id;
		auto const small = t.ensure_tag("z03构建").id;
		t.add_edge(sys, small, big);                 // z03构建 是 z03 的子标签
		auto const doc = t.add_item("log.txt", "", "file").id;

		t.add_edge(sys, doc, big);                   // 先挂笼统的
		auto const gone = t.add_edge(sys, doc, small);   // 再挂具体的 -> 取代
		CHECK(gone.size() == 1);
		CHECK(gone[0] == big);
		auto const dt = [&](::std::string const& child) {
			::std::vector<::std::string> out;
			for (auto&& e : t.edges_of(sys))
				if (e.child == child) out.push_back(e.parent);
			return out;
		};
		CHECK(dt(doc).size() == 1);
		CHECK(dt(doc)[0] == small);

		// 反过来：已经挂着子标签，再挂父标签 -> 失败（人话里带上是谁挡的）
		CHECK_THROWS(t.add_edge(sys, doc, big));
		try {
			t.add_edge(sys, doc, big);
		} catch (tag_error const& e) {
			::std::string const m = e.what();
			CHECK(m.find("z03构建") != ::std::string::npos);
		}
		// 不相干的标签照旧能并存
		auto const other = t.ensure_tag("重要").id;
		t.add_edge(sys, doc, other);
		CHECK(dt(doc).size() == 2);
	}

	// v6 迁移：旧的「透镜 = 一串标签 id」原地变成同名过滤器（成员 = 那个标签）。
	// **在 JSON 层做**：lenses 的元素类型变了，反射解析撞上字符串会直接吃掉。
	{
		auto v5 = tj::value::parse(R"({"version":5,"active":"t1","base":"s1",
			"lenses":["t1","t2"],
			"systems":[{"id":"s1","name":"S","created":1,"archived":false}],
			"items":[{"id":"t1","label":"z03","kind":"tag","created":1},
			         {"id":"t2","label":"主机","kind":"tag","created":1}],
			"edges":[]})");
		CHECK(app::migrate_lens_filters(v5) == 2);
		auto const snap = tj::from_value<snapshot>(v5);
		CHECK(snap.lenses.size() == 2);
		CHECK(snap.lenses[0].id == "lens:t1");
		CHECK(snap.lenses[0].name == "z03");          // 名字沿用那个标签
		CHECK(snap.lenses[0].members == ::std::vector<::std::string>{"t1"});
		CHECK(snap.active == "lens:t1");              // 选中的那块跟着换成过滤器 id
		// 已经是新形态的再跑一遍不该动它（迁移是幂等的）
		CHECK(app::migrate_lens_filters(v5) == 0);
	}

	// v6 迁移：历史数据里「父子标签同时挂着」的冗余边清掉，留最具体的那个
	{
		snapshot sn;
		sn.systems.push_back({.id = "s1", .name = "S", .created = 1});
		sn.items.push_back({.id = "big", .label = "z03", .kind = "tag", .created = 1});
		sn.items.push_back({.id = "small", .label = "z03构建", .kind = "tag", .created = 1});
		sn.items.push_back({.id = "d", .label = "log", .created = 1});
		sn.items.push_back({.id = "e", .label = "other", .created = 1});
		sn.edges.push_back({.system_id = "s1", .child = "small", .parent = "big"});
		sn.edges.push_back({.system_id = "s1", .child = "d", .parent = "big"});    // 冗余
		sn.edges.push_back({.system_id = "s1", .child = "d", .parent = "small"});
		sn.edges.push_back({.system_id = "s1", .child = "e", .parent = "big"});    // 不冗余
		CHECK(app::prune_redundant_edges(sn) == 1);
		CHECK(sn.edges.size() == 3);
		for (auto&& ed : sn.edges) CHECK(!(ed.child == "d" && ed.parent == "big"));
		CHECK(app::prune_redundant_edges(sn) == 0);   // 幂等
	}

	// v4 迁移：多块透镜的边合并成全局一套（去重 + 拒环）
	{
		snapshot sn;
		sn.systems.push_back({.id = "a", .name = "A", .created = 1});
		sn.systems.push_back({.id = "b", .name = "B", .created = 1});
		sn.items.push_back({.id = "t1", .label = "T1", .kind = "tag", .created = 1});
		sn.items.push_back({.id = "t2", .label = "T2", .kind = "tag", .created = 1});
		sn.items.push_back({.id = "i1", .label = "I", .created = 1});
		sn.edges.push_back({.system_id = "a", .child = "i1", .parent = "t1"});
		sn.edges.push_back({.system_id = "a", .child = "t1", .parent = "t2"});
		sn.edges.push_back({.system_id = "b", .child = "i1", .parent = "t1"});   // 重复
		sn.edges.push_back({.system_id = "b", .child = "t2", .parent = "t1"});   // 会成环
		auto const m = app::merge_edge_systems(sn);
		CHECK(sn.base == "a");       // 边最多的那块当 base
		CHECK(m.dropped == 1);
		CHECK(m.cyclic == 1);
		CHECK(sn.edges.size() == 2);
		for (auto&& e : sn.edges) CHECK(e.system_id == "a");
	}

	// ============================================================ lark parsers
	{
		auto const tasks = app::parse_lark_tasks(R"({"ok":true,"data":{"items":[
			{"guid":"g-1","summary":"写周报","url":"https://applink.feishu.cn/t/1","due_at":"2026-08-30T00:00:00+08:00","completed":false},
			{"guid":"","summary":"没有guid要跳过"},
			{"guid":"g-2","summary":"改bug","url":"https://applink.feishu.cn/t/2"}]}})");
		CHECK(tasks.size() == 2);
		CHECK(tasks[0].label == "写周报");
		CHECK(tasks[0].kind == "lark-task");
		CHECK(tasks[0].ext == "lark-task:g-1");
		CHECK(tasks[0].meta.at("due") == "2026-08-30");
		CHECK(!tasks[1].meta.contains("due"));
	}
	{
		auto const aps = app::parse_lark_approvals(R"({"ok":true,"data":{"tasks":[
			{"task_id":"t-9","title":"试用期计划","link":"https://x/9",
			 "definition_group_name":"人事","summaries":[{"key":"员工","value":"徐奥"}]}]}})");
		CHECK(aps.size() == 1);
		CHECK(aps[0].kind == "lark-approval");
		CHECK(aps[0].ext == "lark-approval:t-9");
		CHECK(aps[0].meta.at("group") == "人事");
		CHECK(aps[0].meta.at("kv") == "员工:徐奥");
	}
	{
		auto const evs = app::parse_lark_events(R"({"ok":true,"data":[
			{"event_id":"e-1_0","summary":"训练营课堂","app_link":"https://applink.feishu.cn/e/1",
			 "start_time":{"datetime":"2026-08-06T18:30:00+08:00"},
			 "end_time":{"datetime":"2026-08-06T19:30:00+08:00"},
			 "event_organizer":{"display_name":"金锐锋"}}]})");
		CHECK(evs.size() == 1);
		CHECK(evs[0].kind == "lark-event");
		CHECK(evs[0].ext == "lark-event:e-1_0");
		CHECK(evs[0].meta.at("start") == "08-06 18:30");
		CHECK(evs[0].meta.at("end") == "08-06 19:30");
		CHECK(evs[0].meta.at("date") == "08-06");
		CHECK(evs[0].meta.at("organizer") == "金锐锋");
	}
	{
		auto const chats = app::parse_lark_chats(R"({"ok":true,"data":{"chats":[
			{"chat_id":"oc_abc","name":"嵌入式软件中心","description":"部门大群"}]}})");
		CHECK(chats.size() == 1);
		CHECK(chats[0].kind == "lark-chat");
		CHECK(chats[0].ref ==
		      "https://applink.feishu.cn/client/chat/open?openChatId=oc_abc");
		CHECK(chats[0].ext == "lark-chat:oc_abc");
		CHECK(chats[0].meta.at("desc") == "部门大群");
	}
	{
		auto const msgs = app::parse_lark_messages(R"({"ok":true,"data":{"messages":[
			{"message_id":"om_1","chat_id":"oc_x","chat_name":"训练营交流群",
			 "content":"<card title=\"x\">你好\n世界</card>","create_time":"2026-08-05 15:28",
			 "message_app_link":"https://applink.feishu.cn/client/chat/open?openChatId=oc_x&position=259",
			 "sender":{"name":"多维表格助手"}}]}})");
		CHECK(msgs.size() == 1);
		CHECK(msgs[0].kind == "lark-msg");
		CHECK(msgs[0].ext == "lark-msg:om_1");
		CHECK(msgs[0].label == "多维表格助手：你好 世界");
		CHECK(msgs[0].meta.at("sender") == "多维表格助手");
		CHECK(msgs[0].meta.at("chat") == "训练营交流群");
		CHECK(msgs[0].meta.at("time") == "2026-08-05 15:28");
		CHECK(msgs[0].meta.at("excerpt") == "你好 世界");
	}
	{
		CHECK_THROWS2(app::app_error,
		              app::parse_lark_tasks(R"({"ok":false,"error":"token_missing"})"));
	}

	// 飞书文档正文（v2.14）：标题从正文第一行的 <title> 拆出来，正文里就不留
	{
		auto const d = app::parse_lark_doc(R"({"ok":true,"data":{"document":{
			"document_id":"doc-1","revision_id":7,
			"content":"<title>高通8625 LE构建指导</title>\n\n#   前置条件\n\n正文"}}})");
		CHECK(d.ok);
		CHECK(d.title == "高通8625 LE构建指导");
		CHECK(d.doc_id == "doc-1");
		CHECK(d.content.starts_with("#   前置条件"));
		CHECK(d.content.find("<title>") == ::std::string::npos);
	}
	{
		// 没有标题壳时原样保留；空正文要报人话而不是给个空白页
		auto const d = app::parse_lark_doc(
		    R"({"ok":true,"data":{"document":{"content":"# 只有正文"}}})");
		CHECK(d.ok && d.title.empty() && d.content == "# 只有正文");
		auto const e = app::parse_lark_doc(
		    R"({"ok":true,"data":{"document":{"content":""}}})");
		CHECK(!e.ok && !e.error.empty());
		CHECK_THROWS2(app::app_error,
		              app::parse_lark_doc(R"({"ok":false,"error":"permission_denied"})"));
	}

	// 小飞书面板的消息解析（v2.11）：块级标签要变成换行、实体要解码、
	// 图片/文件的资源 key 必须留给前端
	{
		// 「任务指南」那条的真实形状：<p> 包着的富文本。以前 <p> 被直接吃掉
		// 且不补换行，四段挤成一行 = 用户报的「markdown 渲染出错」
		auto const r = app::parse_chat_messages(R"({"ok":true,"data":{"messages":[
			{"message_id":"om_1","msg_type":"text","create_time":"2026-08-04 21:54",
			 "sender":{"name":"陈泰若","sender_type":"user"},
			 "content":"<p>第一段</p><p>第二段</p><p></p><p>第四段 a &amp; b</p>"}]}})");
		CHECK(r.msgs.size() == 1);
		CHECK(r.msgs[0].text == "第一段\n第二段\n\n第四段 a & b");
	}
	{
		// 卡片壳照旧拆成【标题】，正文里的换行保留
		auto const r = app::parse_chat_messages(R"({"ok":true,"data":{"messages":[
			{"message_id":"om_2","msg_type":"interactive","create_time":"t",
			 "sender":{"name":"DevOps","sender_type":"app"},
			 "content":"<card title=\"构建成功\">一行\n二行\n</card>"}]}})");
		CHECK(r.msgs[0].text == "【构建成功】\n一行\n二行");
		CHECK(r.msgs[0].stype == "app");
	}
	{
		// image/file 保住 key（前端拿它走 lark.resource 拉真图）
		auto const r = app::parse_chat_messages(R"({"ok":true,"data":{"messages":[
			{"message_id":"om_3","msg_type":"image","create_time":"t",
			 "sender":{"name":"徐奥"},"content":"[Image: img_v3_0214b_f59-dcd7g]"},
			{"message_id":"om_4","msg_type":"file","create_time":"t",
			 "sender":{"name":"徐奥"},"content":"[File: file_v3_abc]"},
			{"message_id":"om_5","msg_type":"image","create_time":"t",
			 "sender":{"name":"徐奥"},"content":"没有 key 的怪形状"}]}})");
		CHECK(r.msgs.size() == 3);
		CHECK(r.msgs[0].text == "![图片](img_v3_0214b_f59-dcd7g)");
		CHECK(r.msgs[1].text == "[文件](file_v3_abc)");
		CHECK(r.msgs[2].text == "[图片]");   // 抠不出 key 就退回占位
	}
	{
		// 删除的消息跳过；防泄密群那种整体失败由 check_ok 抛
		auto const r = app::parse_chat_messages(R"({"ok":true,"data":{"has_more":true,
			"page_token":"tok","messages":[
			{"message_id":"om_6","msg_type":"text","deleted":true,"content":"x",
			 "sender":{"name":"a"}}]}})");
		CHECK(r.msgs.empty());
		CHECK(r.has_more);
		CHECK(r.page_token == "tok");
	}

	// plain_excerpt: markup stripped, whitespace collapsed, UTF-8-safe cut
	{
		CHECK(app::plain_excerpt("<b>你好</b>\n\n  世界", 100) == "你好 世界");
		auto const cut = app::plain_excerpt("一二三四五", 7);  // 7 bytes = 2⅓ chars
		CHECK(cut == "一二…");                                  // never a torn code point
		CHECK(app::plain_excerpt("   ", 10).empty());
	}

	// url probe header parsing (pure; the curl part is env-dependent)
	{
		auto r = app::parse_probe_headers(
		    "HTTP/1.1 301 Moved\r\nlocation: /x\r\n\r\nHTTP/1.1 200 OK\r\nserver: nginx\r\n\r\n");
		CHECK(r.ok && r.status == 200 && r.embeddable);
		r = app::parse_probe_headers("HTTP/1.1 200 OK\r\nX-Frame-Options: DENY\r\n\r\n");
		CHECK(!r.embeddable && r.reason.find("DENY") != ::std::string::npos);
		r = app::parse_probe_headers("HTTP/1.1 200 OK\r\nx-frame-options: sameorigin\r\n\r\n");
		CHECK(!r.embeddable);
		r = app::parse_probe_headers(
		    "HTTP/1.1 200 OK\r\nContent-Security-Policy: frame-ancestors 'self'; img-src *\r\n\r\n");
		CHECK(!r.embeddable);
		r = app::parse_probe_headers(
		    "HTTP/1.1 200 OK\r\ncontent-security-policy: frame-ancestors *\r\n\r\n");
		CHECK(r.embeddable);
		r = app::parse_probe_headers("HTTP/1.1 403 Forbidden\r\n\r\n");
		CHECK(!r.embeddable && r.status == 403);
		r = app::parse_probe_headers("");
		CHECK(!r.ok);
	}

	// local_iso_day: shape only (value depends on the machine's clock/zone)
	{
		auto const d = app::local_iso_day(0, false);
		CHECK(d.size() == 25);
		CHECK(d[10] == 'T');
		CHECK(d[19] == '+' || d[19] == '-');
		CHECK(d.substr(11, 8) == "00:00:00");
		CHECK(app::local_iso_day(0, true).substr(11, 8) == "23:59:59");
	}

	// ============================================================ migrations
	{
		// v2 file with an as-edge: stripped before parsing
		auto v2file = tj::value::parse(R"({
			"version":2,"active":"s1",
			"systems":[{"id":"s1","name":"甲","created":1,"archived":false}],
			"items":[{"id":"a","label":"A","kind":"tag","created":1},
			         {"id":"b","label":"B","kind":"tag","created":1}],
			"edges":[{"system_id":"s1","child":"a","parent":"b","kind":"as","source":"human","confidence":1},
			         {"system_id":"s1","child":"a","parent":"b","kind":"is","source":"human","confidence":1}]})");
		CHECK(app::strip_as_edges(v2file) == 1);
		auto snap = tj::from_value<snapshot>(v2file);
		CHECK(snap.edges.size() == 1);
	}
	{
		// v2 edge whose parent is a content item -> re-pointed at a new tag
		snapshot snap;
		snap.systems.push_back({.id = "s1", .name = "甲", .created = 1});
		snap.items.push_back({.id = "f", .label = "主机", .ref = "https://g/1",
		                      .kind = "url", .created = 1});
		snap.items.push_back({.id = "c", .label = "z03", .kind = "", .created = 1});
		snap.edges.push_back({.system_id = "s1", .child = "c", .parent = "f"});
		auto const fixed = app::enforce_tag_parents(snap);
		CHECK(fixed == 1);
		CHECK(snap.items.size() == 3);  // tag "主机" created
		auto const r = store::restore(snap);
		auto const t = r.find_tag("主机");
		CHECK(t.has_value());
		CHECK(r.edges_of("s1").size() == 1);
		CHECK(r.edges_of("s1")[0].parent == t->id);
		CHECK(r.find_item("f")->kind == "url");  // the url item is untouched
		// idempotent: second run changes nothing
		auto snap2 = r.to_snapshot();
		CHECK(app::enforce_tag_parents(snap2) == 0);
	}
	{
		auto const v1 = tj::value::parse(R"({
			"active":"sysA",
			"systems":[{"id":"sysA","name":"甲","created":1,"archived":false},
			           {"id":"sysB","name":"乙","created":2,"archived":false}],
			"nodes":[
				{"id":"n1","system_id":"sysA","label":"报告.docx","ref":"e:/r.docx","created":10},
				{"id":"n2","system_id":"sysB","label":"报告.docx","ref":"e:/r.docx","created":11},
				{"id":"n3","system_id":"sysA","label":"状态:草稿","ref":"","created":12},
				{"id":"n4","system_id":"sysB","label":"别名源","ref":"","created":13}],
			"edges":[
				{"system_id":"sysA","child":"n1","parent":"n3","kind":"is","source":"human","confidence":1,"created":20},
				{"system_id":"sysB","child":"n4","parent":"n3","kind":"as","source":"human","confidence":1,"created":21}],
			"collections":[{"id":"c1","system_id":"sysA","name":"x","query":"y","patch":{}}]})");
		CHECK(app::looks_like_v1_data(v1));
		auto const m = app::migrate_v1_data(v1);
		CHECK(m.merged_items == 1);
		CHECK(m.dropped_collections == 1);
		// as-edge dropped; the is-edge re-pointed at an auto-created tag
		// (n3 was ref-less -> kind "" -> not a tag)
		auto const s2 = store::restore(m.snap);
		// v5：active 是**标签 id**，v1 迁移给的是 system id → 清成「无」
		CHECK(s2.active().empty());
		auto const doc = s2.items();
		auto const tag = s2.find_tag("状态:草稿");
		CHECK(tag.has_value());
		CHECK(s2.edges_of("sysA").size() == 1);
		CHECK(s2.edges_of("sysA")[0].parent == tag->id);
		CHECK(s2.edges_of("sysB").empty());
	}

	if (failures) {
		::std::println("\n{} FAILURE(S)", failures);
		return 1;
	}
	::std::println("ALL TESTS PASSED");
	return 0;
}
