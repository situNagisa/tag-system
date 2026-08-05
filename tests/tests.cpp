// Invariant and behavior tests for the taglens library and the app-layer
// JSON (parser + P2996 reflection mapping).
#include <print>
#include <string>
#include <vector>

#include <taglens/taglens.hpp>

#include "../src/json.hpp"
#include "../src/proc.hpp"
#include "../src/sync.hpp"
#include "../src/tasks.hpp"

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
	store s;
	auto const A = s.create_system("A").id;

	// nodes & is-edges: implication closure
	auto const item = s.add_node(A, "fanart.png", "e:/x.png").id;
	auto const samus = s.add_node(A, "character:samus").id;
	auto const metroid = s.add_node(A, "series:metroid").id;
	auto const nintendo = s.add_node(A, "company:nintendo").id;
	s.add_edge(samus, metroid, edge_kind::is);
	s.add_edge(metroid, nintendo, edge_kind::is);
	s.add_edge(item, samus, edge_kind::is);
	{
		auto const eff = s.effective_tags(item);
		CHECK(eff.contains(samus));
		CHECK(eff.contains(metroid));
		CHECK(eff.contains(nintendo));
	}

	// cycle rejection, and the error message carries the cycle path
	CHECK_THROWS(s.add_edge(nintendo, samus, edge_kind::is));
	try {
		s.add_edge(nintendo, samus, edge_kind::is);
	} catch (tag_error const& e) {
		CHECK(::std::string(e.what()).find("→") != ::std::string::npos);
	}
	CHECK_THROWS(s.add_edge(samus, samus, edge_kind::is));

	// duplicates and cross-system edges rejected
	CHECK_THROWS(s.add_edge(samus, metroid, edge_kind::is));
	auto const B = s.create_system("B", false).id;
	auto const b_node = s.add_node(B, "b-node").id;
	CHECK_THROWS(s.add_edge(b_node, samus, edge_kind::is));

	// as: alias chain, out-degree limit, alias cycles, projected cycles
	auto const alias1 = s.add_node(A, "rei ayanami").id;
	auto const canon1 = s.add_node(A, "ayanami rei").id;
	s.add_edge(alias1, canon1, edge_kind::as);
	CHECK(s.canonical(alias1) == canon1);
	auto const other = s.add_node(A, "other-tag").id;
	CHECK_THROWS(s.add_edge(alias1, other, edge_kind::as));   // out-degree > 1
	CHECK_THROWS(s.add_edge(canon1, alias1, edge_kind::as));  // alias cycle
	auto const x = s.add_node(A, "x").id;
	auto const y = s.add_node(A, "y").id;
	s.add_edge(x, y, edge_kind::is);
	CHECK_THROWS(s.add_edge(y, x, edge_kind::as));  // alias merge would close an is-loop

	// both alias spellings are searchable
	auto const item2 = s.add_node(A, "evafan.png").id;
	s.add_edge(item2, alias1, edge_kind::is);
	CHECK(contains(s.query(A, "\"ayanami rei\""), item2));
	CHECK(contains(s.query(A, "\"rei ayanami\""), item2));

	// query language
	CHECK(contains(s.query(A, "series:*"), item));
	CHECK(contains(s.query(A, "series:*"), samus));  // a tag is an entity too
	CHECK(!contains(s.query(A, "-series:*"), item));
	CHECK(contains(s.query(A, "series:* OR \"ayanami rei\""), item2));
	CHECK(contains(s.query(A, "name:character:*"), samus));
	CHECK(contains(s.query(A, "has:ref"), item));
	CHECK(!contains(s.query(A, "has:ref"), samus));
	CHECK(contains(s.query(A, "(series:* OR is:untagged) -name:*.png"), samus));
	CHECK_THROWS((void)s.query(A, "(unclosed"));

	// provenance: inferred edges are dropped by asserted_only / min_confidence
	auto const item3 = s.add_node(A, "clip.mp4").id;
	s.add_edge(item3, samus, edge_kind::is, "model:demo@1", 0.6);
	CHECK(contains(s.query(A, "character:samus"), item3));
	CHECK(!contains(s.query(A, "character:samus", {.asserted_only = true}), item3));
	CHECK(!contains(s.query(A, "character:samus", {.min_confidence = 0.9}), item3));
	CHECK(contains(s.query(A, "character:samus", {.min_confidence = 0.5}), item3));

	// collections: query base + manual patch, patch wins
	auto const col = s.create_collection(A, "c1", "series:*").id;
	CHECK(contains(s.materialize(col), item));
	s.patch_collection(col, item, -1);
	CHECK(!contains(s.materialize(col), item));
	auto const loner = s.add_node(A, "loner").id;
	s.patch_collection(col, loner, 1);
	CHECK(contains(s.materialize(col), loner));
	s.patch_collection(col, loner, 0);
	CHECK(!contains(s.materialize(col), loner));

	// fork isolation: mutating the fork leaves the source untouched
	auto const F = s.fork_system(A, "A2").id;
	CHECK(s.query(F, "series:*").size() == s.query(A, "series:*").size());
	::std::string f_samus;
	for (auto&& n : s.nodes_of(F))
		if (n.label == "character:samus") f_samus = n.id;
	CHECK(!f_samus.empty());
	s.delete_node(f_samus);
	CHECK(contains(s.query(A, "character:samus"), item));

	// promote: closure travels, labels dedupe, inferred edges stay behind
	auto const C = s.create_system("C", false).id;
	s.promote(A, {item}, C);
	{
		// both the item and character:samus itself carry series:metroid —
		// a tag is an entity too
		auto const ids = s.query(C, "series:metroid");
		CHECK(ids.size() == 2);
		bool has_fanart = false;
		for (auto&& id : ids)
			if (s.find_node(id)->label == "fanart.png") has_fanart = true;
		CHECK(has_fanart);
	}
	s.promote(A, {item}, C);  // idempotent by label
	{
		int cnt = 0;
		for (auto&& n : s.nodes_of(C))
			if (n.label == "character:samus") cnt++;
		CHECK(cnt == 1);
	}
	s.promote(A, {item3}, C);  // its only tag edge is inferred
	{
		auto const ids = s.query(C, "name:clip.mp4");
		CHECK(ids.size() == 1);
		if (!ids.empty()) CHECK(s.effective_tags(ids[0]).empty());
	}
	s.promote(A, {item3}, C, {.include_inferred = true});  // explicit opt-in carries it
	{
		auto const ids = s.query(C, "name:clip.mp4");
		CHECK(ids.size() == 1);
		if (!ids.empty()) CHECK(!s.effective_tags(ids[0]).empty());
	}
	CHECK_THROWS(s.promote(A, {item}, A));  // same system

	// archive & active switching
	s.set_active(A);
	s.set_archived(A, true);
	CHECK(s.active() != A);
	CHECK_THROWS(s.set_active(A));
	s.set_archived(A, false);
	s.set_active(A);

	// snapshot/restore roundtrip
	auto const snap = s.to_snapshot();
	auto s2 = store::restore(snap);
	CHECK(s2.query(A, "series:*").size() == s.query(A, "series:*").size());
	CHECK(contains(s2.query(A, "\"rei ayanami\""), item2));
	CHECK(s2.canonical(alias1) == canon1);
	CHECK(s2.active() == s.active());

	// restore tolerates orphans: unknown owners are dropped, active is fixed up
	{
		auto broken = snap;
		broken.nodes.push_back({.id = "orphan1", .system_id = "no-such-system", .label = "z"});
		broken.edges.push_back({.system_id = A, .child = "orphan1", .parent = samus});
		broken.active = "no-such-system";
		auto s3 = store::restore(broken);
		CHECK(!s3.find_node("orphan1").has_value());
		CHECK(s3.find_system(s3.active()).has_value());
	}
	{
		auto const s4 = store::restore(snapshot{});
		CHECK(s4.systems().size() == 1);  // empty snapshot -> fresh default system
		CHECK(s4.find_system(s4.active()).has_value());
	}

	// delete cascades: edges vanish with the node
	s.delete_node(samus);
	CHECK(!contains(s.query(A, "series:metroid"), item));
	CHECK(s.effective_tags(item).empty());
	(void)s.materialize(col);  // stale patches must not crash

	// ---------------------------------------------------------------- json
	{
		// parser: escapes, surrogate pairs, nested structure
		auto const v = tj::value::parse(
		    R"({"s":"a\"b\\c\nd 你好 😀","n":-1.5e2,"b":true,)"
		    R"("nul":null,"arr":[1,2,3],"o":{"k":"v"}})");
		CHECK(v.str("s") == "a\"b\\c\nd 你好 😀");
		CHECK(v.num("n") == -150.0);
		CHECK(v.boolean("b") == true);
		CHECK(v.get("nul").is_null());
		CHECK(v.items().empty());  // v itself is an object, not an array
		CHECK(v.get("arr").items().size() == 3);
		CHECK(v.get("o").str("k") == "v");
		CHECK_THROWS2(tj::json_error, (void)tj::value::parse("{\"unclosed\":"));
		CHECK_THROWS2(tj::json_error, (void)tj::value::parse("[1,2] junk"));
		// dump/parse roundtrip keeps unicode and integral formatting
		auto const text = v.dump();
		CHECK(tj::value::parse(text).str("s") == v.str("s"));
		CHECK(text.find("-150") != ::std::string::npos);  // integral stays integral
	}
	{
		// reflection mapping: full snapshot -> JSON text -> snapshot -> store
		auto const snap2 = s.to_snapshot();
		auto const text = tj::to_value(snap2).dump();
		auto const back = tj::from_value<snapshot>(tj::value::parse(text));
		CHECK(back.active == snap2.active);
		CHECK(back.systems.size() == snap2.systems.size());
		CHECK(back.nodes.size() == snap2.nodes.size());
		CHECK(back.edges.size() == snap2.edges.size());
		CHECK(back.collections.size() == snap2.collections.size());
		auto s5 = store::restore(back);
		CHECK(s5.query(A, "\"rei ayanami\"").size() == s.query(A, "\"rei ayanami\"").size());
		CHECK(s5.canonical(alias1) == canon1);
		// enum members serialize as their identifier
		CHECK(text.find("\"kind\":\"as\"") != ::std::string::npos);
		// tolerant from_value: missing fields keep defaults
		auto const partial = tj::from_value<edge>(tj::value::parse(R"({"child":"c1"})"));
		CHECK(partial.child == "c1");
		CHECK(partial.source == "human");
		CHECK(partial.confidence == 1.0);
		CHECK(partial.kind == edge_kind::is);
	}

	// ---------------------------------------------------------------- tasks
	{
		app::task_store ts;
		// sync inserts; local marks survive later syncs
		app::task g1{.id = "gerrit:100", .title = "fix foo", .url = "http://g/100",
		             .state = "open", .detail = "CR+1"};
		app::task g2{.id = "gerrit:101", .title = "add bar", .state = "open"};
		ts.upsert_synced("gerrit", {g1, g2});
		CHECK(ts._tasks.size() == 2);
		CHECK(ts.find("gerrit:100")->source == "gerrit");
		ts.set_done("gerrit:100", true);
		ts.link_system("gerrit:100", A);
		g1.title = "fix foo v2";
		g1.state = "merged";
		ts.upsert_synced("gerrit", {g1});  // 101 disappears from the source
		CHECK(ts.find("gerrit:100")->title == "fix foo v2");
		CHECK(ts.find("gerrit:100")->state == "merged");
		CHECK(ts.find("gerrit:100")->done == true);          // human mark survives
		CHECK(ts.find("gerrit:100")->systems.size() == 1);   // association survives
		CHECK(ts.find("gerrit:100")->stale == false);
		CHECK(ts.find("gerrit:101")->stale == true);         // missed -> stale, not deleted
		ts.upsert_synced("gerrit", {g1, g2});
		CHECK(ts.find("gerrit:101")->stale == false);        // reappears -> fresh again

		// manual tasks
		CHECK_THROWS2(app::app_error, ts.add_manual("  ", ""));
		auto const m = ts.add_manual("随手记一条", "https://example.com");
		CHECK(m.id.starts_with("manual:"));
		CHECK(ts.find(m.id)->state == "open");
		ts.remove(m.id);
		CHECK(!ts.find(m.id));
		CHECK_THROWS2(app::app_error, ts.remove(m.id));

		// prune drops associations to deleted systems
		auto const tmp_sys = s.create_system("临时", false).id;
		ts.link_system("gerrit:100", tmp_sys);
		CHECK(ts.find("gerrit:100")->systems.size() == 2);
		s.delete_system(tmp_sys);
		ts.prune_systems(s);
		CHECK(ts.find("gerrit:100")->systems.size() == 1);
		ts.unlink_system("gerrit:100", A);
		CHECK(ts.find("gerrit:100")->systems.empty());

		// persistence roundtrip
		auto const tmp_path = ::std::string("taglens_test_tasks.json");
		ts.save(tmp_path);
		auto const ts2 = app::task_store::load(tmp_path);
		::std::remove(tmp_path.c_str());
		CHECK(ts2._tasks.size() == ts._tasks.size());
		CHECK(ts2.find("gerrit:100")->done == true);
		CHECK(app::task_store::load("no_such_file.json")._tasks.empty());
	}

	// ---------------------------------------------------------------- proc
	{
		auto const r = app::run_capture("echo hello-taglens", 10000);
		CHECK(r.exit_code == 0);
		CHECK(!r.timed_out && !r.spawn_failed);
		CHECK(r.out.find("hello-taglens") != ::std::string::npos);

		auto const t = app::run_capture("ping -n 30 127.0.0.1 > nul & echo late", 400);
		CHECK(t.timed_out == true);  // job kill reaps the whole tree, no hang
	}

	// ---------------------------------------------------------------- sync parsers
	{
		// lark tasks (shape of `lark-cli task +get-my-tasks --format json`)
		auto const lt = app::parse_lark_tasks(
		    R"({"ok":true,"data":{"items":[)"
		    R"({"completed":false,"due_at":"2026-08-30T08:00:00+08:00","guid":"g-1",)"
		    R"("summary":"课程学习","url":"https://applink.feishu.cn/todo?guid=g-1"},)"
		    R"({"completed":false,"guid":"","summary":"畸形行"}]}})");
		CHECK(lt.size() == 1);  // empty guid dropped
		CHECK(lt[0].id == "lark-task:g-1");
		CHECK(lt[0].title == "课程学习");
		CHECK(lt[0].state == "open");
		CHECK(lt[0].detail == "截止 2026-08-30");

		// lark approvals (shape of `lark-cli approval tasks query --topic 1`)
		auto const la = app::parse_lark_approvals(
		    R"({"ok":true,"data":{"tasks":[{"task_id":"t-9","title":"试用期计划",)"
		    R"("definition_group_name":"aPaaS","link":"https://x/task?id=9",)"
		    R"("summaries":[{"key":"员工","value":"某人"}],"status":1}]}})");
		CHECK(la.size() == 1);
		CHECK(la[0].id == "lark-approval:t-9");
		CHECK(la[0].state == "pending");
		CHECK(la[0].detail.find("aPaaS") != ::std::string::npos);
		CHECK(la[0].detail.find("员工:某人") != ::std::string::npos);

		// gerrit: XSSI prefix, labels, url building, state mapping
		app::gerrit_config gc{.base = "https://gerrit.example.com/", .user = "u",
		                      .http_password = "p"};
		auto const gt = app::parse_gerrit_changes(
		    ")]}'\n"
		    R"([{"_number":4321,"subject":"fix: 关键修复","project":"proj/x",)"
		    R"("branch":"main","status":"NEW",)"
		    R"("labels":{"Code-Review":{"recommended":{}},"Verified":{"rejected":{}}}},)"
		    R"({"_number":4400,"subject":"merged one","project":"p2","branch":"dev",)"
		    R"("status":"MERGED","labels":{}}])",
		    gc);
		CHECK(gt.size() == 2);
		CHECK(gt[0].id == "gerrit:4321");
		CHECK(gt[0].url == "https://gerrit.example.com/c/proj/x/+/4321");
		CHECK(gt[0].state == "open");
		CHECK(gt[0].detail.find("CR+1") != ::std::string::npos);
		CHECK(gt[0].detail.find("V-2") != ::std::string::npos);
		CHECK(gt[1].state == "merged");
		CHECK(app::gerrit_query_url(gc, "is:open owner:self") ==
		      "https://gerrit.example.com/a/changes/?q=is:open+owner:self&o=LABELS");
		CHECK_THROWS2(app::app_error, app::parse_gerrit_changes(R"({"not":"array"})", gc));

		// jenkins: nested job path, building flag, result mapping
		app::jenkins_config jc{.base = "https://ci.example.com", .user = "u", .token = "t"};
		CHECK(app::jenkins_api_url(jc, "folder/app") ==
		      "https://ci.example.com/job/folder/job/app/api/json?tree=lastBuild[number,result,building,url,timestamp]");
		auto const jt = app::parse_jenkins_job(
		    R"({"lastBuild":{"number":88,"result":"FAILURE","building":false,)"
		    R"("timestamp":1754300000000}})",
		    "folder/app", jc);
		CHECK(jt.size() == 1);
		CHECK(jt[0].id == "jenkins:folder/app");
		CHECK(jt[0].state == "failure");
		CHECK(jt[0].detail == "#88");
		CHECK(jt[0].updated == 1754300000);
		auto const jb = app::parse_jenkins_job(R"({"lastBuild":{"number":89,"building":true}})",
		                                       "folder/app", jc);
		CHECK(jb[0].state == "building");
		auto const jn = app::parse_jenkins_job(R"({})", "folder/app", jc);
		CHECK(jn[0].state == "pending");

		// enabled gates: empty credentials mean the source stays off
		CHECK(!app::gerrit_enabled(app::gerrit_config{}));
		CHECK(app::gerrit_enabled(gc));
		CHECK(!app::jenkins_enabled(app::jenkins_config{.base = "https://x"}));  // no jobs
		CHECK(app::jenkins_enabled(app::jenkins_config{.base = "https://x", .jobs = {"j"}}));

		// config json roundtrip via reflection, defaults preserved
		app::app_config cfg;
		cfg.gerrit.base = "https://g";
		auto const cfg2 = tj::from_value<app::app_config>(
		    tj::value::parse(tj::to_value(cfg).dump()));
		CHECK(cfg2.sync_minutes == 5);
		CHECK(cfg2.gerrit.base == "https://g");
		CHECK(cfg2.gerrit.queries.size() == 2);  // default queries survive the trip
		CHECK(cfg2.lark.enabled == true);
	}

	if (failures == 0) {
		::std::println("ALL TESTS PASSED");
		return 0;
	}
	::std::println("{} FAILURE(S)", failures);
	return 1;
}
