// taglens server: tag store + task aggregation + static web UI over localhost.
//
// Threading model: one accept loop (http.cpp) + one background sync thread.
// `mu` guards store / tasks / config / sync statuses. The slow half of a sync
// (subprocess fetches) runs WITHOUT the lock; only the merge takes it.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <print>
#include <string>
#include <thread>
#include <vector>

#include <taglens/taglens.hpp>

#include "http.hpp"
#include "json.hpp"
#include "sync.hpp"
#include "tasks.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace tl = ::taglens;

namespace {

// ---------------------------------------------------------------- files

auto read_file(::std::string const& p, bool& ok) -> ::std::string {
	::std::ifstream f(p, ::std::ios::binary);
	if (!f) {
		ok = false;
		return {};
	}
	ok = true;
	return {::std::istreambuf_iterator<char>(f), ::std::istreambuf_iterator<char>()};
}

auto file_exists(::std::string const& p) -> bool {
	::std::ifstream f(p, ::std::ios::binary);
	return static_cast<bool>(f);
}

void write_file_atomic(::std::string const& path, ::std::string const& data) {
	auto const tmp = path + ".tmp";
	{
		::std::ofstream f(tmp, ::std::ios::binary | ::std::ios::trunc);
		if (!f) throw app::app_error("无法写入: " + tmp);
		f.write(data.data(), static_cast<::std::streamsize>(data.size()));
		if (!f.good()) throw app::app_error("写入失败: " + tmp);
	}
	::std::remove(path.c_str());
	if (::std::rename(tmp.c_str(), path.c_str()) != 0)
		throw app::app_error("无法替换数据文件: " + path);
}

auto dir_of(::std::string const& p) -> ::std::string {
	auto const i = p.find_last_of("/\\");
	return i == ::std::string::npos ? ::std::string(".") : p.substr(0, i);
}

auto mime_of(::std::string const& p) -> ::std::string {
	auto const ends = [&](char const* s) {
		auto const n = ::std::strlen(s);
		return p.size() >= n && p.compare(p.size() - n, n, s) == 0;
	};
	if (ends(".html")) return "text/html; charset=utf-8";
	if (ends(".js")) return "text/javascript; charset=utf-8";
	if (ends(".css")) return "text/css; charset=utf-8";
	if (ends(".json")) return "application/json; charset=utf-8";
	if (ends(".svg")) return "image/svg+xml";
	if (ends(".png")) return "image/png";
	if (ends(".ico")) return "image/x-icon";
	return "application/octet-stream";
}

// ---------------------------------------------------------------- app state

struct server_state {
	tl::store store;
	app::task_store tasks;
	app::app_config config;
	::std::vector<app::source_status> statuses;
	::std::mutex mu;
	::std::atomic<bool> syncing{false};
	::std::string db_path, tasks_path, config_path;

	void save_store() {
		write_file_atomic(db_path, tj::to_value(store.to_snapshot()).dump());
	}
	void save_tasks() { tasks.save(tasks_path); }
	void save_config() { write_file_atomic(config_path, tj::to_value(config).dump()); }
};

// ---------------------------------------------------------------- state json

auto state_json(server_state& st) -> tj::value {
	auto out = tj::value::obj();

	auto sys = tj::value::arr();
	for (auto&& s : st.store.systems()) {
		auto v = tj::value::obj();
		v.set("id", s.id).set("name", s.name).set("archived", s.archived)
		    .set("active", s.id == st.store.active());
		sys.push(::std::move(v));
	}
	out.set("systems", ::std::move(sys));
	out.set("active", st.store.active());

	auto const act = st.store.active();
	auto eff = st.store.effective_all(act);
	auto nodes = tj::value::arr();
	for (auto&& n : st.store.nodes_of(act)) {
		auto v = tj::value::obj();
		v.set("id", n.id).set("label", n.label).set("ref", n.ref)
		    .set("canonical", st.store.canonical(n.id));
		auto ef = tj::value::arr();
		for (auto&& t : eff[n.id]) ef.push(t);
		v.set("effective", ::std::move(ef));
		nodes.push(::std::move(v));
	}
	out.set("nodes", ::std::move(nodes));

	auto edges = tj::value::arr();
	for (auto&& e : st.store.edges_of(act)) {
		auto v = tj::value::obj();
		v.set("child", e.child).set("parent", e.parent)
		    .set("kind", tl::kind_name(e.kind)).set("source", e.source)
		    .set("confidence", e.confidence);
		edges.push(::std::move(v));
	}
	out.set("edges", ::std::move(edges));

	auto cols = tj::value::arr();
	for (auto&& c : st.store.collections_of(act)) {
		auto v = tj::value::obj();
		v.set("id", c.id).set("name", c.name).set("query", c.query);
		auto p = tj::value::obj();
		for (auto&& [nid, action] : c.patch) p.set(nid, action);
		v.set("patch", ::std::move(p));
		cols.push(::std::move(v));
	}
	out.set("collections", ::std::move(cols));

	out.set("tasks", tj::to_value(st.tasks._tasks));
	auto sync = tj::value::obj();
	sync.set("syncing", st.syncing.load());
	sync.set("sources", tj::to_value(st.statuses));
	out.set("sync", ::std::move(sync));
	out.set("config", tj::to_value(st.config));
	return out;
}

// ---------------------------------------------------------------- sync

auto log_line(::std::string_view const msg) -> void {
	auto const t = ::std::chrono::system_clock::now();
	::std::println(stderr, "[{:%H:%M:%S}] {}",
	               ::std::chrono::floor<::std::chrono::seconds>(t), msg);
	::std::fflush(stderr);
}

auto do_sync(server_state& st) -> tj::value {
	auto res = tj::value::obj();
	if (st.syncing.exchange(true)) {
		res.set("ok", false).set("error", "同步已在进行中");
		return res;
	}
	log_line("sync: start");
	auto const t0 = ::std::chrono::steady_clock::now();
	app::app_config cfg_copy;
	{
		::std::lock_guard lk(st.mu);
		cfg_copy = st.config;
	}
	auto out = app::fetch_all(cfg_copy);  // slow: subprocesses, NO lock held
	{
		::std::lock_guard lk(st.mu);
		for (auto&& [src, fresh] : out.by_source) st.tasks.upsert_synced(src, fresh);
		st.tasks.prune_systems(st.store);
		for (auto&& ns : out.statuses) {
			::std::erase_if(st.statuses, [&](auto&& s) { return s.source == ns.source; });
			st.statuses.push_back(ns);
		}
		try {
			st.save_tasks();
		} catch (::std::exception const& e) {
			::std::println(stderr, "WARN: 任务落盘失败: {}", e.what());
		}
	}
	st.syncing = false;
	auto const secs = ::std::chrono::duration_cast<::std::chrono::seconds>(
	                      ::std::chrono::steady_clock::now() - t0)
	                      .count();
	::std::string summary;
	for (auto&& s : out.statuses)
		summary += ::std::format(" {}:{}", s.source, s.ok ? "ok" : s.error);
	log_line(::std::format("sync: done in {}s —{}", secs, summary));
	res.set("ok", true).set("sources", tj::to_value(out.statuses));
	return res;
}

// ---------------------------------------------------------------- dispatch

struct op_effects {
	bool store_mutated = false;
	bool tasks_mutated = false;
};

auto dispatch(server_state& st, tj::value const& rq, op_effects& fx) -> tj::value {
	auto const op = rq.str("op");
	auto res = tj::value::obj();
	res.set("ok", true);
	auto& s = st.store;
	auto& ts = st.tasks;
	fx.store_mutated = true;  // most ops mutate the tag store; exceptions clear it

	auto const qopt = [&] {
		return tl::query_options{.asserted_only = rq.boolean("assertedOnly"),
		                         .min_confidence = rq.num("minConfidence", 0)};
	};

	if (op == "system.create") {
		res.set("id", s.create_system(rq.str("name"), rq.boolean("activate", true)).id);
	} else if (op == "system.fork") {
		res.set("id", s.fork_system(rq.str("id"), rq.str("name")).id);
	} else if (op == "system.archive") {
		s.set_archived(rq.str("id"), rq.boolean("archived", true));
	} else if (op == "system.delete") {
		s.delete_system(rq.str("id"));
		ts.prune_systems(s);
		fx.tasks_mutated = true;
	} else if (op == "system.activate") {
		s.set_active(rq.str("id"));
	} else if (op == "node.add") {
		res.set("id", s.add_node(s.active(), rq.str("label"), rq.str("ref")).id);
	} else if (op == "node.rename") {
		s.rename_node(rq.str("id"), rq.str("label"));
	} else if (op == "node.delete") {
		s.delete_node(rq.str("id"));
	} else if (op == "edge.add") {
		s.add_edge(rq.str("child"), rq.str("parent"), tl::kind_from_name(rq.str("kind", "is")),
		           rq.str("source", "human"), rq.num("confidence", 1));
	} else if (op == "edge.del") {
		s.remove_edge(rq.str("child"), rq.str("parent"),
		              tl::kind_from_name(rq.str("kind", "is")));
	} else if (op == "tag.apply") {
		auto const item = s.find_node(rq.str("item"));
		if (!item) throw tl::tag_error("节点不存在");
		auto const label = rq.str("label");
		auto const t = s.find_by_label(s.active(), label, true);
		auto const tid = t ? t->id : s.add_node(s.active(), label).id;
		s.add_edge(item->id, tid, tl::kind_from_name(rq.str("kind", "is")),
		           rq.str("source", "human"), rq.num("confidence", 1));
		res.set("id", tid);
	} else if (op == "query") {
		fx.store_mutated = false;
		auto ids = tj::value::arr();
		for (auto&& id : s.query(s.active(), rq.str("expr"), qopt())) ids.push(id);
		res.set("ids", ::std::move(ids));
	} else if (op == "col.create") {
		res.set("id", s.create_collection(s.active(), rq.str("name"), rq.str("query")).id);
	} else if (op == "col.setquery") {
		s.set_collection_query(rq.str("id"), rq.str("query"));
	} else if (op == "col.patch") {
		s.patch_collection(rq.str("id"), rq.str("node"), static_cast<int>(rq.num("action", 0)));
	} else if (op == "col.delete") {
		s.delete_collection(rq.str("id"));
	} else if (op == "col.materialize") {
		fx.store_mutated = false;
		auto ids = tj::value::arr();
		for (auto&& id : s.materialize(rq.str("id"), qopt())) ids.push(id);
		res.set("ids", ::std::move(ids));
	} else if (op == "promote") {
		::std::vector<::std::string> ids;
		for (auto&& v : rq.get("nodeIds").items())
			if (v.is_str()) ids.push_back(v.as_str());
		auto const n = s.promote(rq.str("src", s.active()), ids, rq.str("dst"),
		                         {.include_closure = rq.boolean("includeClosure", true),
		                          .include_inferred = rq.boolean("includeInferred", false)});
		res.set("copied", n);
	} else if (op == "task.add") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		res.set("id", ts.add_manual(rq.str("title"), rq.str("url")).id);
	} else if (op == "task.done") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		ts.set_done(rq.str("id"), rq.boolean("done", true));
	} else if (op == "task.hide") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		ts.set_hidden(rq.str("id"), rq.boolean("hidden", true));
	} else if (op == "task.delete") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		ts.remove(rq.str("id"));
	} else if (op == "task.newsystem") {
		auto const* t = ts.find(rq.str("id"));
		if (!t) throw app::app_error("任务不存在");
		auto name = rq.str("name");
		if (name.empty()) name = t->title;
		auto const sys = s.create_system(name, true);
		auto const seed = s.add_node(sys.id, t->title, t->url);
		ts.link_system(t->id, sys.id);
		fx.tasks_mutated = true;
		res.set("system", sys.id).set("seed", seed.id);
	} else if (op == "task.linksystem") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		if (!st.store.find_system(rq.str("system"))) throw app::app_error("系统不存在");
		ts.link_system(rq.str("id"), rq.str("system"));
	} else if (op == "task.unlinksystem") {
		fx.store_mutated = false;
		fx.tasks_mutated = true;
		ts.unlink_system(rq.str("id"), rq.str("system"));
	} else if (op == "config.get") {
		fx.store_mutated = false;
		res.set("config", tj::to_value(st.config));
	} else if (op == "config.set") {
		fx.store_mutated = false;
		st.config = tj::from_value<app::app_config>(rq.get("config"));
		if (st.config.sync_minutes < 1) st.config.sync_minutes = 1;
		st.save_config();
	} else {
		throw app::app_error("未知操作: " + op);
	}
	return res;
}

}  // namespace

int main(int argc, char** argv) {
	// UTF-8 strings (error messages carry Chinese) render garbled in a GBK console otherwise
	SetConsoleOutputCP(65001);

	int port = 8787;
	server_state st;
	st.db_path = "taglens_data.json";
	st.tasks_path = "taglens_tasks.json";
	st.config_path = "taglens_config.json";
	::std::string web;
	for (int i = 1; i < argc; i++) {
		::std::string const a = argv[i];
		auto const next = [&]() -> ::std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--port") port = ::std::atoi(next().c_str());
		else if (a == "--db") st.db_path = next();
		else if (a == "--tasks") st.tasks_path = next();
		else if (a == "--config") st.config_path = next();
		else if (a == "--web") web = next();
	}

	auto const exe_dir = dir_of(argv[0]);
	::std::string web_root;
	for (auto&& c : {web, ::std::string("web"), exe_dir + "/web", exe_dir + "/../web"})
		if (!c.empty() && file_exists(c + "/index.html")) {
			web_root = c;
			break;
		}

	// load stores; a present-but-unparsable file is FATAL (never overwrite it)
	try {
		bool ok = false;
		auto const data = read_file(st.db_path, ok);
		st.store = ok ? tl::store::restore(tj::from_value<tl::snapshot>(tj::value::parse(data)))
		              : tl::store::restore({});
	} catch (::std::exception const& e) {
		::std::println(stderr, "FATAL: 数据文件 '{}' 存在但无法解析 ({})", st.db_path, e.what());
		::std::println(stderr, "拒绝启动（首次变更会覆盖它）。");
		return 1;
	}
	try {
		st.tasks = app::task_store::load(st.tasks_path);
	} catch (::std::exception const& e) {
		::std::println(stderr, "FATAL: 任务文件 '{}' 存在但无法解析 ({})", st.tasks_path,
		               e.what());
		return 1;
	}
	try {
		bool ok = false;
		auto const data = read_file(st.config_path, ok);
		if (ok) st.config = tj::from_value<app::app_config>(tj::value::parse(data));
	} catch (::std::exception const& e) {
		::std::println(stderr, "WARN: 配置文件解析失败，使用默认配置 ({})", e.what());
	}
	try {
		st.save_store();  // verify writability up front, like refusing a bad db
	} catch (::std::exception const& e) {
		::std::println(stderr, "FATAL: 无法写入数据文件 '{}' ({})", st.db_path, e.what());
		return 1;
	}

	// background sync: first pass shortly after startup, then every sync_minutes
	::std::thread([&st] {
		::std::this_thread::sleep_for(::std::chrono::seconds(3));
		for (;;) {
			(void)do_sync(st);
			int minutes = 5;
			{
				::std::lock_guard lk(st.mu);
				minutes = st.config.sync_minutes;
			}
			::std::this_thread::sleep_for(::std::chrono::minutes(minutes));
		}
	}).detach();

	app::http_handler const h = [&](app::http_request const& rq) -> app::http_response {
		app::http_response rs;
		if (rq.path == "/api/state") {
			if (rq.method != "GET") {
				rs.status = 405;
				rs.body = R"({"ok":false,"error":"GET only"})";
				return rs;
			}
			::std::lock_guard lk(st.mu);
			rs.body = state_json(st).dump();
			return rs;
		}
		if (rq.path == "/api/op") {
			if (rq.method != "POST") {
				rs.status = 405;
				rs.body = R"({"ok":false,"error":"POST only"})";
				return rs;
			}
			try {
				auto const in = tj::value::parse(rq.body);
				if (in.str("op") == "tasks.sync") {
					// slow path: runs subprocesses, must NOT hold the lock
					rs.body = do_sync(st).dump();
					return rs;
				}
				op_effects fx;
				::std::lock_guard lk(st.mu);
				auto const out = dispatch(st, in, fx);
				if (fx.store_mutated) st.save_store();
				if (fx.tasks_mutated) st.save_tasks();
				rs.body = out.dump();
			} catch (::std::exception const& e) {
				log_line(::std::format("op error: {} — body: {}", e.what(),
				                       rq.body.substr(0, 120)));
				auto out = tj::value::obj();
				out.set("ok", false).set("error", e.what());
				rs.body = out.dump();
			}
			return rs;
		}
		if (rq.method != "GET") {
			rs.status = 405;
			rs.content_type = "text/plain";
			rs.body = "method not allowed";
			return rs;
		}
		auto const rel = rq.path == "/" ? ::std::string("/index.html") : rq.path;
		if (rel.find("..") != ::std::string::npos || web_root.empty()) {
			rs.status = 404;
			rs.content_type = "text/html; charset=utf-8";
			rs.body = web_root.empty()
			              ? "<h1>web root not found</h1><p>start with --web &lt;dir&gt;</p>"
			              : "<h1>404</h1>";
			return rs;
		}
		bool ok = false;
		auto data = read_file(web_root + rel, ok);
		if (!ok) {
			rs.status = 404;
			rs.content_type = "text/html; charset=utf-8";
			rs.body = "<h1>404</h1>";
			return rs;
		}
		rs.content_type = mime_of(rel);
		rs.body = ::std::move(data);
		return rs;
	};

	auto const banner = [&] {
		::std::println("taglens 任务管理器已启动。");
		::std::println("  浏览器打开:  http://127.0.0.1:{}", port);
		::std::println("  db     = {}", st.db_path);
		::std::println("  tasks  = {}", st.tasks_path);
		::std::println("  config = {}", st.config_path);
		::std::println("  web    = {}", web_root.empty() ? "<none>" : web_root);
		::std::println("  (保持此窗口开启; Ctrl+C 退出)");
		::std::fflush(stdout);
	};
	if (!app::serve(port, h, banner)) {
		::std::println(stderr,
		               "ERROR: 无法监听 127.0.0.1:{}\n"
		               "很可能 taglens 已在运行——直接打开 http://127.0.0.1:{} 即可。\n"
		               "否则说明端口被占用；用 --port 8790 重试。",
		               port, port);
		return 1;
	}
	return 0;
}
