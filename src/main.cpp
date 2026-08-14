// taglens v2 server: global item pool + tag edges + static web UI over
// localhost.
//
// Threading model: one accept loop (http.cpp), one thread per connection.
// `mu` guards the store. The only slow op (lark.fetch — subprocesses) is
// special-cased to run WITHOUT the lock and mutates nothing; everything else
// is a short critical section.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <direct.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <print>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <taglens/taglens.hpp>

#include "http.hpp"
#include "json.hpp"
#include "migrate.hpp"
#include "proc.hpp"
#include "sync.hpp"
#include "app_error.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <shellapi.h>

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
	if (ends(".jpg") || ends(".jpeg")) return "image/jpeg";
	if (ends(".gif")) return "image/gif";
	if (ends(".webp")) return "image/webp";
	if (ends(".ico")) return "image/x-icon";
	return "application/octet-stream";
}

auto widen(::std::string const& s) -> ::std::wstring {
	if (s.empty()) return {};
	auto const n =
	    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	::std::wstring w(static_cast<::std::size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
	return w;
}

// 飞书客户端的 exe：先按注册的 feishu:// 协议处理程序找（最准，跟着安装位置走），
// 找不到再退到默认安装路径。给 lark.restartclient 用。
auto lark_client_exe() -> ::std::string {
	auto const from_reg = [](HKEY root, wchar_t const* sub) -> ::std::string {
		wchar_t buf[1024];
		DWORD n = sizeof buf;
		if (RegGetValueW(root, sub, nullptr, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS)
			return {};
		::std::wstring s(buf);
		// 形如 "C:\...\Feishu.exe" -- --open-url="%1"：取第一个引号对里的路径
		auto const a = s.find(L'"');
		if (a == s.npos) return {};
		auto const b = s.find(L'"', a + 1);
		if (b == s.npos) return {};
		auto const w = s.substr(a + 1, b - a - 1);
		::std::string out(static_cast<::std::size_t>(WideCharToMultiByte(
		                      CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr)),
		                  '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), (int)out.size(),
		                    nullptr, nullptr);
		return out;
	};
	for (auto&& [root, sub] :
	     {::std::pair{HKEY_CURRENT_USER, L"Software\\Classes\\feishu\\shell\\open\\command"},
	      ::std::pair{HKEY_CLASSES_ROOT, L"feishu\\shell\\open\\command"},
	      ::std::pair{HKEY_CURRENT_USER, L"Software\\Classes\\lark\\shell\\open\\command"}})
		if (auto p = from_reg(root, sub); !p.empty() && file_exists(p)) return p;
	if (auto const* la = ::std::getenv("LOCALAPPDATA"); la && *la) {
		auto const p = ::std::string(la) + "\\Feishu\\app\\Feishu.exe";
		if (file_exists(p)) return p;
	}
	return {};
}

// ---------------------------------------------------------------- app state

struct server_state {
	tl::store store;
	::std::mutex mu;
	::std::string db_path, assets_dir;

	void save_store() {
		write_file_atomic(db_path, tj::to_value(store.to_snapshot()).dump());
	}
};

// ---------------------------------------------------------------- state json

auto state_json(server_state& st) -> tj::value {
	auto out = tj::value::obj();
	out.set("version", 2);

	// v6：active = 选中的**过滤器 id**（可空 = 「无」，看全部）；过滤器是一组
	// 挑进来的条目，范围怎么算在前端（见 app.js 的 scopeOf）。
	// 标签关系是全局唯一的一套，永远读 base，不跟着 active 变。
	auto const act = st.store.active();
	auto const base = st.store.base();
	out.set("active", act);
	out.set("base", base);

	auto lens = tj::value::arr();
	for (auto&& f : st.store.lenses()) {
		auto o = tj::value::obj();
		o.set("id", f.id).set("name", f.name).set("created", f.created);
		auto mem = tj::value::arr();
		for (auto&& m : f.members) mem.push(m);
		o.set("members", ::std::move(mem));
		lens.push(::std::move(o));
	}
	out.set("lenses", ::std::move(lens));

	// direct tag parents per item（全局那一套关系）
	::std::map<::std::string, ::std::vector<::std::string>> direct;
	auto const act_edges = st.store.edges_of(base);
	for (auto&& e : act_edges) direct[e.child].push_back(e.parent);

	auto eff = st.store.effective_all(base);
	auto items = tj::value::arr();
	for (auto&& n : st.store.items()) {
		auto v = tj::value::obj();
		v.set("id", n.id).set("label", n.label).set("ref", n.ref).set("kind", n.kind)
		    .set("note", n.note).set("ext", n.ext).set("created", n.created)
		    .set("meta", tj::to_value(n.meta));
		auto tg = tj::value::arr();
		if (auto const it = direct.find(n.id); it != direct.end())
			for (auto&& p : it->second) tg.push(p);
		v.set("tags", ::std::move(tg));
		auto ef = tj::value::arr();
		for (auto&& t : eff[n.id]) ef.push(t);
		v.set("effective", ::std::move(ef));
		items.push(::std::move(v));
	}
	out.set("items", ::std::move(items));

	auto edges = tj::value::arr();
	for (auto&& e : act_edges) {
		auto v = tj::value::obj();
		v.set("child", e.child).set("parent", e.parent)
		    .set("source", e.source).set("confidence", e.confidence);
		edges.push(::std::move(v));
	}
	out.set("edges", ::std::move(edges));

	return out;
}

// ---------------------------------------------------------------- log

auto log_line(::std::string_view const msg) -> void {
	auto const t = ::std::chrono::system_clock::now();
	::std::println(stderr, "[{:%H:%M:%S}] {}",
	               ::std::chrono::floor<::std::chrono::seconds>(t), msg);
	::std::fflush(stderr);
}

// ---------------------------------------------------------------- dispatch

struct op_effects {
	bool store_mutated = false;
};

auto dispatch(server_state& st, tj::value const& rq, op_effects& fx) -> tj::value {
	auto const op = rq.str("op");
	auto res = tj::value::obj();
	res.set("ok", true);
	auto& s = st.store;
	fx.store_mutated = true;  // most ops mutate the tag store; exceptions clear it

	auto const qopt = [&] {
		return tl::query_options{.asserted_only = rq.boolean("assertedOnly"),
		                         .min_confidence = rq.num("minConfidence", 0)};
	};

	auto const meta_of = [](tj::value const& v) {
		return tj::from_value<::std::map<::std::string, ::std::string>>(v.get("meta"));
	};

	if (op == "item.add") {
		res.set("id", s.add_item(rq.str("label"), rq.str("ref"), rq.str("kind"),
		                         rq.str("note"), "", meta_of(rq))
		                  .id);
	} else if (op == "item.addmany") {
		// upsert by ext: re-importing the same 飞书 thing refreshes it in place
		int added = 0, updated = 0;
		auto ids = tj::value::arr();
		for (auto&& e : rq.get("items").items()) {
			auto const ext = e.str("ext");
			if (auto const ex = s.find_by_ext(ext)) {
				s.rename_item(ex->id, e.str("label"));
				s.update_item(ex->id, e.str("ref"), e.str("kind", ex->kind), ex->note);
				s.set_meta(ex->id, meta_of(e));
				ids.push(ex->id);
				updated++;
			} else {
				ids.push(s.add_item(e.str("label"), e.str("ref"), e.str("kind"),
				                    e.str("note"), ext, meta_of(e))
				             .id);
				added++;
			}
		}
		res.set("added", added).set("updated", updated).set("ids", ::std::move(ids));
	} else if (op == "item.rename") {
		s.rename_item(rq.str("id"), rq.str("label"));
	} else if (op == "item.update") {
		s.update_item(rq.str("id"), rq.str("ref"), rq.str("kind"), rq.str("note"));
	} else if (op == "item.setmeta") {
		// **合并**语义，不是整块替换：只动请求里给到的 key，空值 = 删除该 key。
		// 整块替换会把飞书条目的 chatId/sender 之类连坐清掉（拖拽排序只写 ord）。
		auto const cur = s.find_item(rq.str("id"));
		if (!cur) throw app::app_error("条目不存在");
		auto merged = cur->meta;
		for (auto&& [k, v] : meta_of(rq)) {
			if (v.empty()) merged.erase(k);
			else merged[k] = v;
		}
		s.set_meta(rq.str("id"), ::std::move(merged));
	} else if (op == "item.delete") {
		int n = 0;
		for (auto&& v : rq.get("ids").items())
			if (v.is_str()) {
				s.delete_item(v.as_str());
				n++;
			}
		if (!n) throw app::app_error("没有要删除的条目");
		res.set("deleted", n);
	} else if (op == "item.open") {
		// localhost personal tool: open the ref with the OS default handler
		fx.store_mutated = false;
		auto const it = s.find_item(rq.str("id"));
		if (!it) throw app::app_error("条目不存在");
		if (it->ref.empty()) throw app::app_error("这个条目没有可打开的路径或链接");
		// 注：曾试过把 applink 换成 feishu:// 直拉客户端——本机私有化飞书对
		// 二次启动的 --open-url 一律静默吞掉（feishu://、lark://、租户域、
		// 直接命令行四种形态实测全部无效，2026-08-06），所以老老实实走浏览器；
		// 设备验证页里的客户端拉起由壳的外部协议转发兜底（shell.cpp）。
		auto const r = ShellExecuteW(nullptr, L"open", widen(it->ref).c_str(), nullptr,
		                             nullptr, SW_SHOWNORMAL);
		if (reinterpret_cast<::std::intptr_t>(r) <= 32)
			throw app::app_error("系统无法打开: " + it->ref);
	} else if (op == "tag.apply") {
		// batch: tag every selected item with one label. Only tag-kind items
		// resolve — a same-named file can never be picked up as a label.
		auto const label = tl::detail::trim(rq.str("label"));
		if (label.empty()) throw app::app_error("标签名不能为空");
		auto const source = rq.str("source", "human");
		auto const conf = rq.num("confidence", 1);
		auto const act = s.base();   // v4: 关系全局唯一，永远挂 base，不看选中的透镜
		auto const tid = s.ensure_tag(label).id;
		int applied = 0;
		auto errors = tj::value::arr();
		auto replaced = tj::value::arr();   // 被更具体标签取代掉的上级标签名
		for (auto&& v : rq.get("items").items()) {
			if (!v.is_str()) continue;
			auto const id = v.as_str();
			if (id == tid) continue;  // tagging the tag with itself is a no-op
			bool dup = false;
			for (auto&& e : s.edges_of(act))
				if (e.child == id && e.parent == tid) dup = true;
			if (dup) continue;
			try {
				// v6：打上更具体的标签会**顺手取代**已有的上级标签，返回换掉了谁
				for (auto&& gone : s.add_edge(act, id, tid, source, conf)) {
					auto const g = s.find_item(gone);
					replaced.push(g ? g->label : gone);
				}
				applied++;
			} catch (tl::tag_error const& e) {
				errors.push(e.what());
			}
		}
		res.set("id", tid).set("applied", applied).set("errors", ::std::move(errors))
		    .set("replaced", ::std::move(replaced));
	} else if (op == "edge.add") {
		s.add_edge(s.base(), rq.str("child"), rq.str("parent"),
		           rq.str("source", "human"), rq.num("confidence", 1));
	} else if (op == "edge.del") {
		s.remove_edge(s.base(), rq.str("child"), rq.str("parent"));
	} else if (op == "query") {
		fx.store_mutated = false;
		auto ids = tj::value::arr();
		for (auto&& id : s.query(s.base(), rq.str("expr"), qopt())) ids.push(id);
		res.set("ids", ::std::move(ids));
	// -- 过滤器（v6）。system.* 早已退役；透镜现在是"一组挑进来的项"。
	} else if (op == "lens.add") {
		// 新建过滤器，可以顺带带上初始成员
		auto const f = s.add_lens(rq.str("name"));
		int n = 0;
		for (auto&& v : rq.get("items").items())
			if (v.is_str()) {
				s.lens_add(f.id, v.as_str());
				n++;
			}
		res.set("id", f.id).set("added", n);
	} else if (op == "lens.rename") {
		s.rename_lens(rq.str("id"), rq.str("name"));
	} else if (op == "lens.del") {
		s.delete_lens(rq.str("id"));
	} else if (op == "lens.additem") {
		int n = 0;
		for (auto&& v : rq.get("items").items())
			if (v.is_str()) {
				s.lens_add(rq.str("id"), v.as_str());
				n++;
			}
		if (!n) throw app::app_error("没有要加进过滤器的项");
		res.set("added", n);
	} else if (op == "lens.delitem") {
		for (auto&& v : rq.get("items").items())
			if (v.is_str()) s.lens_del(rq.str("id"), v.as_str());
	} else if (op == "lens.move") {
		s.move_lens(rq.str("id"), rq.str("before"));
	} else if (op == "lens.activate") {
		s.set_active(rq.str("id"));           // 空 = 「无」，看全部
	} else {
		throw app::app_error("未知操作: " + op);
	}
	return res;
}

// ---------------------------------------------------------------- assets

auto fresh_asset_name(::std::string const& content_type) -> ::std::string {
	static ::std::mt19937_64 rng([] {
		::std::random_device rd;
		return (static_cast<::std::uint64_t>(rd()) << 32) ^ rd();
	}());
	char const* ext = "bin";
	if (content_type.starts_with("image/png")) ext = "png";
	else if (content_type.starts_with("image/jpeg")) ext = "jpg";
	else if (content_type.starts_with("image/gif")) ext = "gif";
	else if (content_type.starts_with("image/webp")) ext = "webp";
	auto const t = ::std::chrono::duration_cast<::std::chrono::seconds>(
	                   ::std::chrono::system_clock::now().time_since_epoch())
	                   .count();
	return ::std::format("paste-{}-{:04x}.{}", t, rng() & 0xffff, ext);
}

}  // namespace

int main(int argc, char** argv) {
	// UTF-8 strings (error messages carry Chinese) render garbled in a GBK console otherwise
	SetConsoleOutputCP(65001);

	int port = 8787;
	server_state st;
	st.db_path = "taglens_data.json";
	::std::string web;
	for (int i = 1; i < argc; i++) {
		::std::string const a = argv[i];
		auto const next = [&]() -> ::std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--port") port = ::std::atoi(next().c_str());
		else if (a == "--db") st.db_path = next();
		else if (a == "--tasks") next();  // v2.13 flag, accepted and ignored
		else if (a == "--config") next();  // v1 flag, accepted and ignored
		else if (a == "--web") web = next();
	}
	st.assets_dir = dir_of(st.db_path) + "/assets";

	auto const exe_dir = dir_of(argv[0]);
	::std::string web_root;
	for (auto&& c : {web, ::std::string("web"), exe_dir + "/web", exe_dir + "/../web"})
		if (!c.empty() && file_exists(c + "/index.html")) {
			web_root = c;
			break;
		}

	// load the tag store; a present-but-unparsable file is FATAL (never
	// overwrite it). A v1 file is backed up, then migrated in place.
	try {
		bool ok = false;
		auto const data = read_file(st.db_path, ok);
		if (!ok) {
			st.store = tl::store::restore({});
		} else {
			auto v = tj::value::parse(data);
			if (app::looks_like_v1_data(v)) {
				auto const bak = st.db_path + ".v1.bak";
				if (!file_exists(bak)) write_file_atomic(bak, data);
				auto const m = app::migrate_v1_data(v);
				st.store = tl::store::restore(m.snap);
				log_line(::std::format(
				    "v1 数据已迁移: {} 个条目 (合并 {}), {} 条边; 丢弃 collection {} 个; 原文件备份于 {}",
				    m.snap.items.size(), m.merged_items, m.snap.edges.size(),
				    m.dropped_collections, bak));
			} else {
				// v2 -> v2.1: drop alias edges; re-point edges whose parent is a
				// content item at an auto-created tag with the same label
				auto const stripped = app::strip_as_edges(v);
				// v5 -> v6：`lenses` 的元素类型从"标签 id 字符串"变成对象，
				// **必须在 from_value 之前**在 JSON 层转（反射撞上字符串会直接吃掉）
				auto const filters = app::migrate_lens_filters(v);
				auto snap = tj::from_value<tl::snapshot>(v);
				auto const fixed = app::enforce_tag_parents(snap);
				if (stripped || fixed)
					log_line(::std::format(
					    "v2.1 语义修复: 丢弃别名边 {} 条; {} 条边的父节点改挂到同名标签",
					    stripped, fixed));
				// v3 -> v4: 所有透镜的边合并成全局唯一一套
				// v4 -> v5: 透镜不再是独立实体，直接就是标签 —— 旧的透镜记录
				//           全部退役（用户明确要求「删掉现在所有的透镜」），
				//           只留一个 system 给边当挂靠点。
				auto const was = snap.version;
				auto const m = app::merge_edge_systems(snap);
				if (was < 5) {
					auto const bak = ::std::format("{}.v{}.bak", st.db_path, was);
					if (!file_exists(bak)) write_file_atomic(bak, data);
					auto const dropped = app::retire_lens_systems(snap);
					log_line(::std::format(
					    "v5 迁移: 关系合并到「{}」下（搬 {} 条, 去重 {} 条, 成环丢弃 {} 条）; "
					    "退役旧透镜 {} 块; 备份于 {}",
					    snap.base, m.merged, m.dropped, m.cyclic, dropped, bak));
				}
				// v6：透镜 = 过滤器；顺手把历史上「父子标签同时挂着」的冗余边清掉
				auto const pruned = app::prune_redundant_edges(snap);
				if (was < 6) {
					auto const bak = ::std::format("{}.v{}.bak", st.db_path, was);
					if (!file_exists(bak)) write_file_atomic(bak, data);
					log_line(::std::format(
					    "v6 迁移: {} 块旧透镜转成同名过滤器（成员=原来那个标签）; "
					    "清掉父子冗余的标签边 {} 条; 备份于 {}",
					    filters, pruned, bak));
				} else if (pruned) {
					log_line(::std::format("清掉父子冗余的标签边 {} 条", pruned));
				}
				snap.version = 6;
				st.store = tl::store::restore(snap);
			}
		}
	} catch (::std::exception const& e) {
		::std::println(stderr, "FATAL: 数据文件 '{}' 存在但无法解析 ({})", st.db_path, e.what());
		::std::println(stderr, "拒绝启动（首次变更会覆盖它）。");
		return 1;
	}

	try {
		st.save_store();  // verify writability up front, like refusing a bad db
	} catch (::std::exception const& e) {
		::std::println(stderr, "FATAL: 无法写入数据文件 ({})", e.what());
		return 1;
	}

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
				if (in.str("op") == "url.probe") {
					// slow path: network probe, mutates nothing — no lock
					auto const r = app::probe_url(in.str("url"));
					auto out = tj::value::obj();
					out.set("ok", true).set("reachable", r.ok).set("status", r.status)
					    .set("embeddable", r.embeddable).set("reason", r.reason);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.fetch") {
					// slow path: runs lark-cli, mutates nothing — no lock
					auto const r = app::fetch_lark(in.str("what"), in.str("query"),
					                               static_cast<int>(in.num("days", 7)));
					auto out = tj::value::obj();
					out.set("ok", r.ok);
					if (!r.error.empty()) out.set("error", r.error);
					auto cands = tj::value::arr();
					for (auto&& c : r.candidates) cands.push(tj::to_value(c));
					out.set("candidates", ::std::move(cands));
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.chatmsgs") {
					// slow path（小飞书面板）: runs lark-cli, mutates nothing — no lock
					auto const r = app::fetch_chat_msgs(in.str("chat"), in.str("page_token"));
					auto out = tj::value::obj();
					out.set("ok", r.ok);
					if (!r.error.empty()) out.set("error", r.error);
					auto arr = tj::value::arr();
					for (auto&& m : r.msgs) arr.push(tj::to_value(m));
					out.set("msgs", ::std::move(arr));
					out.set("page_token", r.page_token).set("has_more", r.has_more);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.chats") {
					// slow path（小飞书面板会话列表，翻页/搜索）— no lock
					auto const r = app::fetch_chats(in.str("query"), in.str("page_token"));
					auto out = tj::value::obj();
					out.set("ok", r.ok);
					if (!r.error.empty()) out.set("error", r.error);
					auto arr = tj::value::arr();
					for (auto&& c : r.chats) arr.push(tj::to_value(c));
					out.set("chats", ::std::move(arr));
					out.set("page_token", r.page_token).set("has_more", r.has_more);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.resource") {
					// slow path（消息里的图片/文件）: 下载到 assets/lark/。磁盘缓存命中
					// 就一次网络都不打；不碰 store — no lock
					auto const r = app::fetch_lark_resource(in.str("msg"), in.str("key"),
					                                        in.str("type", "image"),
					                                        st.assets_dir);
					auto out = tj::value::obj();
					out.set("ok", r.ok);
					if (!r.error.empty()) out.set("error", r.error);
					out.set("path", r.path).set("cached", r.cached);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.doc") {
					// slow path（飞书文档正文，几秒）: 只读 API，不碰 store — no lock
					auto const r = app::fetch_lark_doc(in.str("url"));
					auto out = tj::value::obj();
					out.set("ok", r.ok);
					if (!r.error.empty()) out.set("error", r.error);
					out.set("title", r.title).set("content", r.content)
					    .set("docId", r.doc_id);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.send") {
					// slow path（小飞书面板发消息）: mutates nothing local — no lock
					auto const err = app::send_chat_msg(in.str("chat"), in.str("text"));
					auto out = tj::value::obj();
					out.set("ok", err.empty());
					if (!err.empty()) out.set("error", err);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "lark.restartclient") {
					// 飞书客户端跑久了会**不再处理 `--open-url` 深链**（实测：连
					// chat/open 这种无害链接都石沉大海），于是网页版的设备可信
					// 授权永远等不到客户端响应。重启客户端就恢复——所以给界面一个
					// 按钮，别让人对着一个"点了没反应"的授权页干等。见坑 AF。
					auto out = tj::value::obj();
					auto const exe = lark_client_exe();
					if (exe.empty()) {
						out.set("ok", false).set("error",
						        "没找到飞书客户端（注册表里没有 feishu:// 处理程序，"
						        "%LOCALAPPDATA%\\Feishu\\app\\Feishu.exe 也不在）");
						rs.body = out.dump();
						return rs;
					}
					auto const kill = app::run_capture("taskkill /F /IM Feishu.exe", 15000);
					::std::this_thread::sleep_for(::std::chrono::milliseconds(2500));
					auto const r = ShellExecuteW(nullptr, L"open", widen(exe).c_str(), nullptr,
					                             nullptr, SW_SHOWNORMAL);
					auto const started = reinterpret_cast<::std::intptr_t>(r) > 32;
					out.set("ok", started).set("killed", kill.exit_code == 0)
					    .set("exe", exe);
					if (!started) out.set("error", "客户端拉不起来: " + exe);
					log_line(::std::format("飞书客户端重启: kill rc={} start={}",
					                       kill.exit_code, started));
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "fs.pick") {
					// 「打开文件夹」（VSCode 那种）。这台机器的 MinGW 没有
					// shlobj.h，所以借 PowerShell 的 FolderBrowserDialog；
					// **-STA 必须给**，WinForms 对话框在 MTA 里起不来。
					auto out = tj::value::obj();
					auto const start = in.str("start");
					::std::string ps =
					    "Add-Type -AssemblyName System.Windows.Forms; "
					    "$d = New-Object System.Windows.Forms.FolderBrowserDialog; "
					    "$d.Description = 'taglens - choose a workspace folder'; "
					    "$d.ShowNewFolderButton = $true; ";
					if (!start.empty()) {
						auto safe = start;
						for (auto&& c : safe)
							if (c == '\'' || c == '"') c = '_';
						ps += "$d.SelectedPath = '" + safe + "'; ";
					}
					ps += "if ($d.ShowDialog() -eq 'OK') { [Console]::Out.Write($d.SelectedPath) }";
					auto const r = app::run_capture(
					    "powershell -NoProfile -STA -ExecutionPolicy Bypass -Command \"" + ps +
					        "\"",
					    180000);
					auto path = r.out;
					while (!path.empty() && (path.back() == '\n' || path.back() == '\r' ||
					                         path.back() == ' '))
						path.pop_back();
					out.set("ok", !path.empty()).set("path", path);
					if (path.empty()) out.set("error", "没有选择文件夹");
					log_line("fs.pick -> " + (path.empty() ? ::std::string("(取消)") : path));
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "sh.run") {
					// 在工作区里起一个外部程序（终端 / claude / cc-switch）。
					// ShellExecuteW 认 PATH、认 .cmd/.bat，比自己拼 CreateProcess 省事。
					auto out = tj::value::obj();
					auto const exe = in.str("exe");
					auto const args = in.str("args");
					auto const cwd = in.str("cwd");
					if (exe.empty()) {
						out.set("ok", false).set("error", "没给要运行的程序");
						rs.body = out.dump();
						return rs;
					}
					// %LOCALAPPDATA% 这种要自己展开——ShellExecuteW 不展开环境变量
					auto const expand = [](::std::string const& v) {
						auto const w = widen(v);
						if (w.find(L'%') == w.npos) return w;
						wchar_t buf[2048] = L"";
						auto const n = ExpandEnvironmentStringsW(w.c_str(), buf, 2048);
						return n && n <= 2048 ? ::std::wstring(buf) : w;
					};
					auto const wexe = expand(exe);
					auto const wargs = expand(args);
					auto const wcwd = expand(cwd);
					auto const r = ShellExecuteW(nullptr, L"open", wexe.c_str(),
					                             wargs.empty() ? nullptr : wargs.c_str(),
					                             wcwd.empty() ? nullptr : wcwd.c_str(),
					                             SW_SHOWNORMAL);
					auto const ok = reinterpret_cast<::std::intptr_t>(r) > 32;
					out.set("ok", ok).set("exe", exe);
					if (!ok)
						out.set("error", "起不来: " + exe +
						                     "（不在 PATH 里？或者这台机器没装）");
					log_line(::std::format("sh.run {} {} (cwd={}) -> {}", exe, args, cwd, ok));
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "fs.list") {
					// 工作区目录列表（锁外：纯文件系统读，不碰 store）。
					// 一次只读一层——目录树是**按需展开**的，别在这儿递归，
					// 挂个大仓库会把界面卡死。
					auto out = tj::value::obj();
					auto const path = in.str("path");
					::std::error_code ec;
					auto const dir = ::std::filesystem::path(
					    ::std::u8string(path.begin(), path.end()));
					if (path.empty() || !::std::filesystem::is_directory(dir, ec)) {
						out.set("ok", false).set("error", "不是一个目录: " + path);
						rs.body = out.dump();
						return rs;
					}
					auto arr = tj::value::arr();
					int n = 0;
					for (auto it = ::std::filesystem::directory_iterator(
					         dir, ::std::filesystem::directory_options::skip_permission_denied, ec);
					     !ec && it != ::std::filesystem::directory_iterator(); it.increment(ec)) {
						auto e = tj::value::obj();
						auto const u8 = it->path().filename().u8string();
						auto const name = ::std::string(u8.begin(), u8.end());
						if (name.empty()) continue;
						::std::error_code e2;
						auto const isdir = it->is_directory(e2);
						e.set("name", name).set("dir", isdir);
						if (!isdir) {
							auto const sz = it->file_size(e2);
							e.set("size", e2 ? 0.0 : static_cast<double>(sz));
						}
						auto const wt = ::std::filesystem::last_write_time(it->path(), e2);
						e.set("mtime", e2 ? 0.0
						                  : static_cast<double>(wt.time_since_epoch().count()));
						arr.push(::std::move(e));
						if (++n > 4000) break;   // 目录里几万个文件时别把界面撑爆
					}
					out.set("ok", true).set("path", path).set("entries", ::std::move(arr))
					    .set("truncated", n > 4000);
					rs.body = out.dump();
					return rs;
				}
				if (in.str("op") == "sys.open") {
					// 消息里的链接点击：交给系统默认浏览器（仅 http/https）
					auto const url = in.str("url");
					auto out = tj::value::obj();
					if (!(url.starts_with("https://") || url.starts_with("http://"))) {
						out.set("ok", false).set("error", "只支持 http(s) 链接");
					} else {
						auto const r = ShellExecuteW(nullptr, L"open", widen(url).c_str(),
						                             nullptr, nullptr, SW_SHOWNORMAL);
						out.set("ok", reinterpret_cast<::std::intptr_t>(r) > 32);
					}
					rs.body = out.dump();
					return rs;
				}
				op_effects fx;
				::std::lock_guard lk(st.mu);
				auto const out = dispatch(st, in, fx);
				if (fx.store_mutated) st.save_store();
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
		if (rq.path == "/api/asset") {
			// clipboard image paste: raw bytes in, saved file path out
			if (rq.method != "POST") {
				rs.status = 405;
				rs.body = R"({"ok":false,"error":"POST only"})";
				return rs;
			}
			try {
				if (rq.body.empty()) throw app::app_error("空的图片内容");
				::std::string ct;
				if (auto const it = rq.headers.find("content-type"); it != rq.headers.end())
					ct = it->second;
				_mkdir(st.assets_dir.c_str());  // idempotent
				auto const name = fresh_asset_name(ct);
				write_file_atomic(st.assets_dir + "/" + name, rq.body);
				auto out = tj::value::obj();
				out.set("ok", true).set("path", "assets/" + name).set("name", name);
				rs.body = out.dump();
			} catch (::std::exception const& e) {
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
		if (rq.path.starts_with("/assets/")) {
			auto const rel = rq.path.substr(8);
			// 允许**一层**子目录（飞书图片落在 assets/lark/ 下），其余照旧拒绝：
			// 不许 ..、不许反斜杠、不许两层以上斜杠。
			auto const slashes = static_cast<::std::size_t>(
			    ::std::count(rel.begin(), rel.end(), '/'));
			if (rel.find("..") != ::std::string::npos || slashes > 1 ||
			    (slashes == 1 && !rel.starts_with("lark/")) ||
			    rel.find('\\') != ::std::string::npos) {
				rs.status = 404;
				rs.content_type = "text/plain";
				rs.body = "404";
				return rs;
			}
			bool ok = false;
			auto data = read_file(st.assets_dir + "/" + rel, ok);
			if (!ok) {
				rs.status = 404;
				rs.content_type = "text/plain";
				rs.body = "404";
				return rs;
			}
			rs.content_type = mime_of(rel);
			rs.body = ::std::move(data);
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
		::std::println("taglens v2 已启动。");
		::std::println("  浏览器打开:  http://127.0.0.1:{}", port);
		::std::println("  池子+标签 = {}", st.db_path);
		::std::println("  粘贴的图片 = {}", st.assets_dir);
		::std::println("  web        = {}", web_root.empty() ? "<none>" : web_root);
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
