#pragma once
// taglens v2.1 — a global item pool + per-system tagging edges. Header-only, C++26.
//
// Model:
//   item   — ONE global pool. Files, links, text snippets, images, 飞书会话/
//            消息/日程/任务 — and TAGS — are all items. Items carry:
//              label — display name          ref  — locator (path / url)
//              kind  — content kind, app convention ("file", "url", "text",
//                      "image", "lark-msg", ... and the special "tag")
//              note  — the user's own free text
//              meta  — structured per-kind fields filled by importers
//                      (due date, event time, sender, ...)
//              ext   — external identity for idempotent imports
//                      ("lark-task:<guid>"), "" for none
//   TAGS ARE A KIND: only an item with kind == item::tag_kind may be the
//            parent of an edge. Tagging a thing never turns that thing into
//            a tag — a file cannot be used as a label (v2.1 rule; the v2
//            "tagness is a computed role" model让任何条目都能当标签，用户
//            实际不需要，还会把文件误当标签挂出去).
//   edge   — child --> parent: "child carries tag parent". Implication:
//            tags can tag tags, forming a multi-parent DAG per system;
//            cycles are rejected on insert with the offending path.
//            EDGES BELONG TO ONE SYSTEM. Switching systems keeps every item
//            and swaps every relationship — that is the whole point.
//   system — an independent edge-space ("lens") over the shared pool. Exactly
//            one system is active. Forking a system copies its EDGES only.
//            Deleting a system deletes its edges; the pool is untouched.
//   provenance — every edge records source: "human" | "rule:*" | "model:*".
//            Only human/rule count as asserted; queries can filter on that.
//
//   (v2.1 removed the as-alias mechanism entirely — unused in practice and
//    it doubled the invariant surface. Git history `18c79e1`+1 has it.)
//
// The library is pure: no I/O, no JSON, no networking. State crosses the
// boundary through to_snapshot() / restore() as plain aggregates.
//
// Error discipline: invalid input (unknown ids, non-tag parents, cycle
// requests) is a runtime condition -> tag_error; internal invariants are
// logic bugs -> contracts / contract_assert.
//
// Build: -std=c++26 -fcontracts
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <flat_map>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace taglens {

struct tag_error : ::std::runtime_error {
	using runtime_error::runtime_error;
};

// "human" and "rule:*" are asserted facts; "model:*" is inference.
constexpr auto is_asserted(::std::string_view const source) noexcept -> bool {
	return source == "human" || source.starts_with("rule:");
}

// system 是**纯内部**的：只剩一个，用来给所有边当挂靠点（snapshot::base）。
// 界面上看不到它。
struct system {
	::std::string id, name;
	::std::int64_t created = 0;
	bool archived = false;
};

// v6 起透镜是**过滤器**：一组用户挑进来的条目（`members`，标签和非标签都行）。
// 语义（三个视图一视同仁）：
//   · members 里的**标签** → 把它标记的一切都包含进来（整棵子树）；
//   · members 里的**非标签条目** → 只包含它自己；
//   · 上面这些东西的**祖先标签只是"画出来"**（让人看得到层级），并不因此把
//     那些祖先标签的其他孩子也带进来 —— 这是"显示"和"包含"的区别，别混。
// （v5 那版透镜=一个标签、只看它底下的子树；用户要的是能自己挑一组东西。）
struct lens {
	::std::string id, name;
	::std::vector<::std::string> members;   // 条目 id，按用户加进来的顺序
	::std::int64_t created = 0;
};

struct item {
	static constexpr char const* tag_kind = "tag";

	::std::string id, label, ref, kind, note, ext;
	::std::map<::std::string, ::std::string> meta;  // per-kind structured fields
	::std::int64_t created = 0;

	[[nodiscard]] auto is_tag() const noexcept -> bool { return kind == tag_kind; }
};

struct edge {
	::std::string system_id, child, parent;  // parent is always a tag item
	::std::string source = "human";  // "human" | "rule:<name>" | "model:<name>@<ver>"
	double confidence = 1.0;
	::std::int64_t created = 0;
};

// Full store state as plain aggregates — the persistence exchange format.
struct snapshot {
	int version = 6;
	::std::string active;   // 选中的过滤器 id；空 = 「无」，看全部
	::std::string base;     // 全局那套标签关系挂在哪个 system 下（所有边同一个）
	::std::vector<lens> lenses;   // 过滤器，按用户排的顺序
	::std::vector<system> systems;
	::std::vector<item> items;
	::std::vector<edge> edges;
};

struct query_options {
	bool asserted_only = false;
	double min_confidence = 0.0;
};

namespace detail {

inline auto now_sec() noexcept -> ::std::int64_t {
	return ::std::chrono::duration_cast<::std::chrono::seconds>(
	           ::std::chrono::system_clock::now().time_since_epoch())
	    .count();
}

inline auto trim(::std::string_view const s) -> ::std::string {
	::std::size_t a = 0, b = s.size();
	while (a < b && static_cast<unsigned char>(s[a]) <= ' ') a++;
	while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') b--;
	return ::std::string(s.substr(a, b - a));
}

// case-insensitive (ASCII) glob with '*' wildcards
constexpr auto lower_ascii(::std::string v) -> ::std::string {
	for (auto&& c : v)
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
	return v;
}

constexpr auto glob_match(::std::string_view const pat0, ::std::string_view const txt0) -> bool {
	auto const pat = lower_ascii(::std::string(pat0));
	auto const txt = lower_ascii(::std::string(txt0));
	::std::size_t p = 0, t = 0, star = ::std::string::npos, mark = 0;
	while (t < txt.size()) {
		if (p < pat.size() && pat[p] == txt[t]) {
			p++;
			t++;
		} else if (p < pat.size() && pat[p] == '*') {
			star = p++;
			mark = t;
		} else if (star != ::std::string::npos) {
			p = star + 1;
			t = ++mark;
		} else {
			return false;
		}
	}
	while (p < pat.size() && pat[p] == '*') p++;
	return p == pat.size();
}

// ---------------------------------------------------------------- query AST
// Syntax: whitespace = AND, OR/|, -term = NOT, (..) groups, "quoted term",
// * wildcard. Special terms: name:<glob> (own label), has:ref,
// is:tag / is:item / is:tagged / is:untagged. Everything else matches the
// labels of the item's effective tags in the queried system.

struct token {
	enum class kind { lparen, rparen, negate, alt, term } k;
	::std::string text;
};

inline auto lex(::std::string_view const s) -> ::std::vector<token> {
	using enum token::kind;
	::std::vector<token> out;
	::std::size_t i = 0;
	auto const n = s.size();
	while (i < n) {
		char const c = s[i];
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			i++;
			continue;
		}
		if (c == '(') { out.emplace_back(lparen, "("); i++; continue; }
		if (c == ')') { out.emplace_back(rparen, ")"); i++; continue; }
		if (c == '|') { out.emplace_back(alt, "|"); i++; continue; }
		if (c == '-' || c == '!') { out.emplace_back(negate, "-"); i++; continue; }
		if (c == '"') {
			i++;
			::std::string w;
			while (i < n && s[i] != '"') {
				if (s[i] == '\\' && i + 1 < n) { w += s[i + 1]; i += 2; }
				else w += s[i++];
			}
			if (i >= n) throw tag_error("查询语法错误：引号未闭合");
			i++;
			out.emplace_back(term, ::std::move(w));
			continue;
		}
		auto j = i;
		while (j < n) {
			char const d = s[j];
			if (d == ' ' || d == '\t' || d == '\n' || d == '\r' || d == '(' || d == ')' ||
			    d == '"' || d == '|')
				break;
			j++;
		}
		::std::string w(s.substr(i, j - i));
		i = j;
		if (w == "OR" || w == "or" || w == "Or") out.emplace_back(alt, ::std::move(w));
		else out.emplace_back(term, ::std::move(w));
	}
	return out;
}

struct query_node {
	enum class kind { conj, disj, negate, term, all } k = kind::all;
	::std::vector<query_node> kids;
	::std::string term;
};

struct query_parser {
	::std::vector<token> const& _toks;
	::std::size_t _i = 0;

	auto at(token::kind const k) const noexcept -> bool {
		return _i < _toks.size() && _toks[_i].k == k;
	}

	auto expr() -> query_node {
		using enum token::kind;
		query_node n{.k = query_node::kind::disj};
		n.kids.push_back(and_group());
		while (at(alt)) {
			_i++;
			n.kids.push_back(and_group());
		}
		return n.kids.size() == 1 ? ::std::move(n.kids[0]) : ::std::move(n);
	}

	auto and_group() -> query_node {
		using enum token::kind;
		query_node n{.k = query_node::kind::conj};
		while (_i < _toks.size() && !at(rparen) && !at(alt)) n.kids.push_back(unary());
		if (n.kids.empty()) throw tag_error("查询语法错误：空的子表达式");
		return n.kids.size() == 1 ? ::std::move(n.kids[0]) : ::std::move(n);
	}

	auto unary() -> query_node {
		using enum token::kind;
		if (at(negate)) {
			_i++;
			query_node n{.k = query_node::kind::negate};
			n.kids.push_back(unary());
			return n;
		}
		if (at(lparen)) {
			_i++;
			auto n = expr();
			if (!at(rparen)) throw tag_error("查询语法错误：缺少 ')'");
			_i++;
			return n;
		}
		if (at(term)) {
			query_node n{.k = query_node::kind::term};
			n.term = _toks[_i++].text;
			return n;
		}
		throw tag_error("查询语法错误：意外的符号");
	}
};

struct eval_context {
	item const* it;
	::std::set<::std::string> const* eff_labels;
	bool tagged;
};

inline auto eval_term(::std::string_view const term, eval_context const& c) -> bool {
	if (term.starts_with("name:")) return glob_match(term.substr(5), c.it->label);
	if (term == "has:ref") return !c.it->ref.empty();
	if (term == "is:tag") return c.it->is_tag();
	if (term == "is:item") return !c.it->is_tag();
	if (term == "is:tagged") return c.tagged;
	if (term == "is:untagged") return !c.tagged;
	return ::std::ranges::any_of(*c.eff_labels,
	                             [&](auto&& l) { return glob_match(term, l); });
}

inline auto eval_query(query_node const& q, eval_context const& c) -> bool {
	using enum query_node::kind;
	switch (q.k) {
		case all: return true;
		case term: return eval_term(q.term, c);
		case negate: return !eval_query(q.kids[0], c);
		case conj:
			return ::std::ranges::all_of(q.kids, [&](auto&& k) { return eval_query(k, c); });
		case disj:
			return ::std::ranges::any_of(q.kids, [&](auto&& k) { return eval_query(k, c); });
	}
	return false;
}

}  // namespace detail

struct store {
	// -- systems (lenses over the shared pool) --------------------------------

	auto create_system(::std::string_view const name, bool const activate = true) -> system {
		system s;
		s.id = fresh_id();
		auto const trimmed = detail::trim(name);
		s.name = trimmed.empty() ? "未命名系统" : trimmed;
		s.created = detail::now_sec();
		_systems[s.id] = s;
		if (activate || _active.empty()) _active = s.id;
		return s;
	}

	void rename_system(::std::string_view const id, ::std::string_view const name) {
		auto const it = _systems.find(::std::string(id));
		if (it == _systems.end()) throw tag_error("系统不存在");
		auto const trimmed = detail::trim(name);
		if (trimmed.empty()) throw tag_error("名称不能为空");
		it->second.name = trimmed;
	}

	// Fork = copy the EDGES into a fresh system. Items are global and shared.
	auto fork_system(::std::string_view const src_id, ::std::string_view const name) -> system {
		auto const src = find_system(src_id);
		if (!src) throw tag_error("系统不存在");
		auto const trimmed = detail::trim(name);
		auto const ns = create_system(trimmed.empty() ? src->name + " (fork)" : trimmed, false);
		auto const src_edges = edges_of(src_id);
		for (auto&& e0 : src_edges) {
			auto e = e0;
			e.system_id = ns.id;
			_edges.push_back(::std::move(e));
		}
		return ns;
	}

	void set_archived(::std::string_view const id, bool const archived) {
		auto const it = _systems.find(::std::string(id));
		if (it == _systems.end()) throw tag_error("系统不存在");
		it->second.archived = archived;
		ensure_active_valid();
	}

	// v4 起删透镜**不再删关系**：关系是全局唯一的一套，只是恰好挂在 base 底下。
	// 删掉的如果正好是 base，ensure_base_valid 会把边搬到另一个 system。
	void delete_system(::std::string_view const id) {
		if (!find_system(id)) throw tag_error("系统不存在");
		_systems.erase(::std::string(id));
		ensure_active_valid();
		ensure_base_valid();
	}

	// 选中一块过滤器；空 = 「无」，看全部
	void set_active(::std::string_view const id) {
		if (id.empty()) {
			_active.clear();
			return;
		}
		if (!find_lens(id)) throw tag_error("这个过滤器不存在");
		_active = ::std::string(id);
	}

	[[nodiscard]] auto base() const noexcept -> ::std::string const& { return _base; }

	// -- 过滤器（v6：一组挑进来的条目，见 struct lens 的注释） ------------------

	[[nodiscard]] auto lenses() const -> ::std::vector<lens> const& { return _lenses; }

	[[nodiscard]] auto find_lens(::std::string_view const id) const -> ::std::optional<lens> {
		auto const it = ::std::ranges::find(_lenses, id, &lens::id);
		return it == _lenses.end() ? ::std::nullopt : ::std::optional(*it);
	}

	// 新建一个空过滤器；名字重了不拦（同名不同集合是合理需求）
	auto add_lens(::std::string_view const name) -> lens {
		auto const nm = detail::trim(name);
		if (nm.empty()) throw tag_error("过滤器名不能为空");
		lens f;
		do f.id = "lens:" + fresh_id();
		while (find_lens(f.id));
		f.name = nm;
		f.created = detail::now_sec();
		_lenses.push_back(f);
		return f;
	}

	void rename_lens(::std::string_view const id, ::std::string_view const name) {
		auto* const f = lens_mut(id);
		auto const nm = detail::trim(name);
		if (nm.empty()) throw tag_error("过滤器名不能为空");
		f->name = nm;
	}

	void delete_lens(::std::string_view const id) {
		if (!find_lens(id)) throw tag_error("这个过滤器不存在");
		::std::erase_if(_lenses, [&](auto&& f) { return f.id == id; });
		if (_active == id) _active.clear();
	}

	// 往过滤器里加一项（幂等）。标签和非标签都收——语义差别在**读**的时候。
	void lens_add(::std::string_view const id, ::std::string_view const item_id) {
		auto* const f = lens_mut(id);
		if (!_items.contains(::std::string(item_id))) throw tag_error("条目不存在");
		if (::std::ranges::find(f->members, item_id) == f->members.end())
			f->members.emplace_back(item_id);
	}

	void lens_del(::std::string_view const id, ::std::string_view const item_id) {
		auto* const f = lens_mut(id);
		::std::erase(f->members, ::std::string(item_id));
	}

	// 拖动排序：把 id 挪到 before 之前；before 为空 = 挪到末尾
	void move_lens(::std::string_view const id, ::std::string_view const before) {
		auto const it = ::std::ranges::find(_lenses, id, &lens::id);
		if (it == _lenses.end()) throw tag_error("这个过滤器不存在");
		auto const moved = *it;
		_lenses.erase(it);
		auto const at = before.empty() ? _lenses.end()
		                               : ::std::ranges::find(_lenses, before, &lens::id);
		_lenses.insert(at, moved);
	}

	[[nodiscard]] auto active() const noexcept -> ::std::string const& { return _active; }

	[[nodiscard]] auto find_system(::std::string_view const id) const
	    -> ::std::optional<system> {
		auto const it = _systems.find(::std::string(id));
		return it == _systems.end() ? ::std::nullopt : ::std::optional(it->second);
	}

	[[nodiscard]] auto systems() const -> ::std::vector<system> {
		auto out = _systems | ::std::views::values | ::std::ranges::to<::std::vector>();
		::std::ranges::sort(out, {}, &system::created);
		return out;
	}

	// -- items (the global pool) ----------------------------------------------

	auto add_item(::std::string_view const label, ::std::string_view const ref = {},
	              ::std::string_view const kind = {}, ::std::string_view const note = {},
	              ::std::string_view const ext = {},
	              ::std::map<::std::string, ::std::string> meta = {}) -> item {
		auto const l = detail::trim(label);
		if (l.empty()) throw tag_error("名称不能为空");
		item n;
		n.id = fresh_id();
		n.label = l;
		n.ref = detail::trim(ref);
		n.kind = detail::trim(kind);
		n.note = ::std::string(note);
		n.ext = detail::trim(ext);
		n.meta = ::std::move(meta);
		n.created = detail::now_sec();
		_items[n.id] = n;
		return n;
	}

	void rename_item(::std::string_view const id, ::std::string_view const label) {
		auto const it = _items.find(::std::string(id));
		if (it == _items.end()) throw tag_error("条目不存在");
		auto const l = detail::trim(label);
		if (l.empty()) throw tag_error("名称不能为空");
		it->second.label = l;
	}

	void update_item(::std::string_view const id, ::std::string_view const ref,
	                 ::std::string_view const kind, ::std::string_view const note) {
		auto const it = _items.find(::std::string(id));
		if (it == _items.end()) throw tag_error("条目不存在");
		auto const new_kind = detail::trim(kind);
		// demoting a tag to a content kind would orphan its edges invisibly
		if (it->second.is_tag() && new_kind != item::tag_kind) {
			for (auto&& e : _edges)
				if (e.parent == id)
					throw tag_error("「" + it->second.label +
					                "」还是标签（有条目挂着它），不能改成其他类型");
		}
		it->second.ref = detail::trim(ref);
		it->second.kind = new_kind;
		it->second.note = ::std::string(note);
	}

	void set_meta(::std::string_view const id, ::std::map<::std::string, ::std::string> meta) {
		auto const it = _items.find(::std::string(id));
		if (it == _items.end()) throw tag_error("条目不存在");
		it->second.meta = ::std::move(meta);
	}

	// Removes the item from the pool AND its edges in every system.
	void delete_item(::std::string_view const id) {
		if (!_items.contains(::std::string(id))) throw tag_error("条目不存在");
		_items.erase(::std::string(id));
		for (auto&& f : _lenses) ::std::erase(f.members, ::std::string(id));   // 过滤器里也剪掉
		::std::erase_if(_edges, [&](auto&& e) { return e.child == id || e.parent == id; });
	}

	[[nodiscard]] auto find_item(::std::string_view const id) const -> ::std::optional<item> {
		auto const it = _items.find(::std::string(id));
		return it == _items.end() ? ::std::nullopt : ::std::optional(it->second);
	}

	[[nodiscard]] auto items() const -> ::std::vector<item> {
		auto out = _items | ::std::views::values | ::std::ranges::to<::std::vector>();
		::std::ranges::sort(out, [](auto&& a, auto&& b) {
			if (a.label != b.label) return a.label < b.label;
			return a.id < b.id;
		});
		return out;
	}

	// The tag with this label (oldest wins). Content items with the same
	// label are invisible here — a file can never be picked up as a tag.
	[[nodiscard]] auto find_tag(::std::string_view const label) const
	    -> ::std::optional<item> {
		auto const l = detail::trim(label);
		::std::optional<item> best;
		for (auto&& [id, n] : _items) {
			if (!n.is_tag() || n.label != l) continue;
			if (!best || n.created < best->created) best = n;
		}
		return best;
	}

	// find the tag or create it (the only door tag.apply needs)
	auto ensure_tag(::std::string_view const label) -> item {
		if (auto const t = find_tag(label)) return *t;
		return add_item(label, "", item::tag_kind);
	}

	[[nodiscard]] auto find_by_ext(::std::string_view const ext) const
	    -> ::std::optional<item> {
		if (detail::trim(ext).empty()) return ::std::nullopt;
		for (auto&& [id, n] : _items)
			if (n.ext == ext) return n;
		return ::std::nullopt;
	}

	// -- edges (scoped to one system; parent must be a tag) ---------------------

	// 返回这一次打标签**顺手换掉了哪些更笼统的父标签**（见下面 v6 规则），
	// 调用方拿它给用户一句人话；不关心就忽略返回值。
	auto add_edge(::std::string_view const sys, ::std::string_view const child,
	              ::std::string_view const parent, ::std::string_view const source = "human",
	              double confidence = 1.0) -> ::std::vector<::std::string> {
		if (!find_system(sys)) throw tag_error("系统不存在");
		auto const c = find_item(child);
		auto const p = find_item(parent);
		if (!c || !p) throw tag_error("条目不存在");
		if (child == parent) throw tag_error("不能给自己打自己");
		if (!p->is_tag())
			throw tag_error("「" + p->label + "」不是标签，不能当标签用（只有标签能被打上）");
		for (auto&& e : _edges)
			if (e.system_id == sys && e.child == child && e.parent == parent)
				throw tag_error("已经打过这个标签了");

		// v6 规则：**一个条目身上的标签之间不许有蕴含关系**（父子同时挂着 = 冗余，
		// 而且会让"这一项属于哪一层"变得说不清）。两个方向不对称，这是用户定的：
		//   · 已经挂了**更具体的**（parent 的后代）→ 拒绝，让人知道更细的已经在了；
		//   · 已经挂了**更笼统的**（parent 的祖先）→ 静默换成新的这个，返回换掉了谁。
		auto const adj = adjacency(sys, {});
		auto const pstr = ::std::string(parent);
		if (auto const cur = reach_from(::std::string(child), adj); cur.contains(pstr)) {
			// 找出是哪个更具体的标签蕴含了它，好把话说清楚
			::std::string via;
			for (auto&& e : _edges) {
				if (e.system_id != sys || e.child != child) continue;
				if (reach_from(e.parent, adj).contains(pstr)) {
					auto const q = find_item(e.parent);
					via = q ? q->label : e.parent;
					break;
				}
			}
			throw tag_error("「" + p->label + "」是「" + via + "」的上级标签，已经隐含在里面了" +
			                "——要改成上级标签，先把「" + via + "」去掉");
		}
		// reach_from 给的是**严格祖先**（不含自己），正好：凡是新标签的祖先，
		// 挂在这个条目身上就是更笼统的那一层，直接换掉。
		auto const pset = reach_from(pstr, adj);
		::std::vector<edge> removed;
		::std::vector<::std::string> superseded;
		for (auto&& e : _edges)
			if (e.system_id == sys && e.child == child && pset.contains(e.parent)) {
				removed.push_back(e);
				superseded.push_back(e.parent);
			}
		::std::erase_if(_edges, [&](auto&& e) {
			return e.system_id == sys && e.child == child && pset.contains(e.parent);
		});

		confidence = ::std::clamp(confidence, 0.0, 1.0);

		edge e;
		e.system_id = ::std::string(sys);
		e.child = ::std::string(child);
		e.parent = ::std::string(parent);
		auto const src = detail::trim(source);
		e.source = src.empty() ? "human" : src;
		e.confidence = confidence;
		e.created = detail::now_sec();
		_edges.push_back(::std::move(e));

		// insert first, verify, roll back on failure — the cycle message
		// carries the offending path
		if (auto const cyc = find_cycle(sys); !cyc.empty()) {
			_edges.pop_back();
			// 被"取代"删掉的那几条也要还回去，否则一次失败的插入会顺手吃掉边
			for (auto&& e : removed) _edges.push_back(e);
			::std::string path;
			for (::std::size_t i = 0; i < cyc.size(); i++) {
				auto const n2 = find_item(cyc[i]);
				path += n2 ? n2->label : cyc[i];
				if (i + 1 < cyc.size()) path += " → ";
			}
			throw tag_error("会导致循环，已拒绝: " + path);
		}
		return superseded;
	}

	void remove_edge(::std::string_view const sys, ::std::string_view const child,
	                 ::std::string_view const parent) {
		auto const it = ::std::ranges::find_if(_edges, [&](auto&& e) {
			return e.system_id == sys && e.child == child && e.parent == parent;
		});
		if (it == _edges.end()) throw tag_error("边不存在");
		_edges.erase(it);
	}

	[[nodiscard]] auto edges_of(::std::string_view const sys) const -> ::std::vector<edge> {
		return _edges | ::std::views::filter([&](auto&& e) { return e.system_id == sys; }) |
		       ::std::ranges::to<::std::vector>();
	}

	// -- resolution (per system) --------------------------------------------------

	// everything reachable from `id` over the is-graph of `sys` — the
	// implication closure (direct tags + their ancestors)
	[[nodiscard]] auto effective_tags(::std::string_view const sys, ::std::string_view const id,
	                                  query_options const opt = {}) const
	    -> ::std::set<::std::string> {
		if (!find_item(id)) throw tag_error("条目不存在");
		if (!find_system(sys)) throw tag_error("系统不存在");
		auto const adj = adjacency(sys, opt);
		return reach_from(::std::string(id), adj);
	}

	[[nodiscard]] auto effective_all(::std::string_view const sys,
	                                 query_options const opt = {}) const
	    -> ::std::map<::std::string, ::std::set<::std::string>> {
		auto const adj = adjacency(sys, opt);
		::std::map<::std::string, ::std::set<::std::string>> out;
		for (auto&& [id, n] : _items) out[id] = reach_from(id, adj);
		return out;
	}

	// -- query -----------------------------------------------------------------
	// Evaluated over the WHOLE pool with the edges of `sys`. Empty expr matches
	// every item. Results sorted by label.

	[[nodiscard]] auto query(::std::string_view const sys, ::std::string_view const expr,
	                         query_options const opt = {}) const -> ::std::vector<::std::string> {
		if (!find_system(sys)) throw tag_error("系统不存在");
		detail::query_node ast;
		if (auto const toks = detail::lex(expr); !toks.empty()) {
			detail::query_parser qp{._toks = toks};
			ast = qp.expr();
			if (qp._i != toks.size()) throw tag_error("查询语法错误：多余的 ')'");
		}
		auto const adj = adjacency(sys, opt);
		::std::vector<::std::string> out;
		for (auto&& [id, nd] : _items) {
			auto const eff = reach_from(id, adj);
			::std::set<::std::string> eff_labels;
			for (auto&& t : eff)
				if (auto const n = find_item(t)) eff_labels.insert(n->label);
			detail::eval_context const c{.it = &nd,
			                             .eff_labels = &eff_labels,
			                             .tagged = !eff.empty()};
			if (detail::eval_query(ast, c)) out.push_back(id);
		}
		sort_by_label(out);
		return out;
	}

	// -- persistence exchange ----------------------------------------------------
	// The library does no I/O; serialize the snapshot however you like.

	[[nodiscard]] auto to_snapshot() const -> snapshot {
		return {.version = 6,
		        .active = _active,
		        .base = _base,
		        .lenses = _lenses,
		        .systems = _systems | ::std::views::values | ::std::ranges::to<::std::vector>(),
		        .items = _items | ::std::views::values | ::std::ranges::to<::std::vector>(),
		        .edges = _edges};
	}

	// Tolerant reconstruction: entities referencing unknown owners — and
	// edges whose parent is not a tag — are dropped; a usable active system
	// is guaranteed afterwards.
	static auto restore(snapshot const& snap) -> store {
		store s;
		for (auto&& sys : snap.systems)
			if (!sys.id.empty()) s._systems[sys.id] = sys;
		for (auto&& n : snap.items)
			if (!n.id.empty()) s._items[n.id] = n;
		for (auto&& e : snap.edges) {
			if (!s._systems.contains(e.system_id) || !s._items.contains(e.child)) continue;
			auto const p = s._items.find(e.parent);
			if (p == s._items.end() || !p->second.is_tag()) continue;
			s._edges.push_back(e);
		}
		s._active = snap.active;
		s._base = snap.base;
		if (s._systems.empty()) s.create_system("默认系统", true);
		// 过滤器：丢掉没 id / 重名 id 的；成员里指向已删条目的剪掉（顺序保持）
		for (auto&& f0 : snap.lenses) {
			if (f0.id.empty() || s.find_lens(f0.id)) continue;
			auto f = f0;
			::std::erase_if(f.members, [&](auto&& m) { return !s._items.contains(m); });
			f.members.erase(::std::ranges::unique(f.members).begin(), f.members.end());
			if (f.name.empty()) f.name = "过滤器";
			s._lenses.push_back(::std::move(f));
		}
		s.ensure_active_valid();
		s.ensure_base_valid();
		return s;
	}

	// -- internals ("_" prefix = private by convention) ---------------------------

	::std::flat_map<::std::string, system> _systems;
	::std::flat_map<::std::string, item> _items;
	::std::vector<edge> _edges;
	::std::string _active;   // 选中的过滤器 id（可空 = 无）
	::std::string _base;     // 全局关系挂在哪个 system 下
	::std::vector<lens> _lenses;   // 过滤器，按顺序

	auto lens_mut(::std::string_view const id) -> lens* {
		auto const it = ::std::ranges::find(_lenses, id, &lens::id);
		if (it == _lenses.end()) throw tag_error("这个过滤器不存在");
		return &*it;
	}

	auto fresh_id() const -> ::std::string
	    post(r : !_items.contains(r) && !_systems.contains(r)) {
		static ::std::mt19937_64 rng([] {
			::std::random_device rd;
			auto seed = (static_cast<::std::uint64_t>(rd()) << 32) ^ rd();
			seed ^= static_cast<::std::uint64_t>(
			    ::std::chrono::high_resolution_clock::now().time_since_epoch().count());
			return seed;
		}());
		constexpr char hex[] = "0123456789abcdef";
		for (;;) {
			auto v = rng();
			::std::string id(12, '0');
			for (auto&& ch : id) {
				ch = hex[v & 15];
				v >>= 4;
			}
			if (!_items.contains(id) && !_systems.contains(id)) return id;
		}
	}

	// is-graph of one system: child -> {parents}
	auto adjacency(::std::string_view const sys, query_options const opt) const
	    -> ::std::map<::std::string, ::std::set<::std::string>> {
		::std::map<::std::string, ::std::set<::std::string>> adj;
		for (auto&& e : _edges) {
			if (e.system_id != sys) continue;
			if (opt.asserted_only && !is_asserted(e.source)) continue;
			if (e.confidence < opt.min_confidence) continue;
			adj[e.child].insert(e.parent);
		}
		return adj;
	}

	auto reach_from(::std::string const& start,
	                ::std::map<::std::string, ::std::set<::std::string>> const& adj) const
	    -> ::std::set<::std::string> {
		::std::set<::std::string> out;
		::std::vector<::std::string> stack{start};
		::std::set<::std::string> vis{start};
		while (!stack.empty()) {
			auto const cur = ::std::move(stack.back());
			stack.pop_back();
			auto const it = adj.find(cur);
			if (it == adj.end()) continue;
			for (auto&& p : it->second)
				if (vis.insert(p).second) {
					out.insert(p);
					stack.push_back(p);
				}
		}
		return out;
	}

	// DFS three-color cycle finder; returns one cycle path (first node
	// repeated at the end) or empty if acyclic
	auto find_cycle(::std::string_view const sys) const -> ::std::vector<::std::string> {
		auto const adj = adjacency(sys, {});
		::std::map<::std::string, int> state;  // 0 new, 1 on stack, 2 done
		::std::vector<::std::string> path, cyc;
		::std::function<bool(::std::string const&)> dfs = [&](auto&& u) -> bool {
			state[u] = 1;
			path.push_back(u);
			if (auto const it = adj.find(u); it != adj.end()) {
				for (auto&& v : it->second) {
					auto const st = state.find(v);
					auto const sv = st == state.end() ? 0 : st->second;
					if (sv == 1) {
						auto const pos = ::std::ranges::find(path, v);
						cyc.assign(pos, path.end());
						cyc.push_back(v);
						return true;
					}
					if (sv == 0 && dfs(v)) return true;
				}
			}
			path.pop_back();
			state[u] = 2;
			return false;
		};
		for (auto&& [u, _] : adj) {
			auto const st = state.find(u);
			if ((st == state.end() || st->second == 0) && dfs(u)) return cyc;
		}
		return {};
	}

	// active 是「选中的过滤器 id」，允许为空（=「无」看全部）。过滤器没了就清空。
	void ensure_active_valid() {
		if (_active.empty()) return;
		if (!find_lens(_active)) _active.clear();
	}

	// 全局那套关系总得挂在某个存在的 system 下。base 没了（透镜被删）就换一个，
	// 并把边一起搬过去——**关系是全局的，不该跟着某块透镜陪葬**。
	void ensure_base_valid() {
		if (_systems.empty()) create_system("默认系统", false);
		if (_systems.contains(_base)) return;
		auto const old = _base;
		_base = _systems.begin()->first;
		for (auto&& e : _edges) e.system_id = _base;
		(void)old;
	}

	void sort_by_label(::std::vector<::std::string>& ids) const {
		::std::ranges::sort(ids, [&](auto&& a, auto&& b) {
			auto const na = find_item(a);
			auto const nb = find_item(b);
			auto const& la = na ? na->label : a;
			auto const& lb = nb ? nb->label : b;
			if (la != lb) return la < lb;
			return a < b;
		});
	}
};

}  // namespace taglens
