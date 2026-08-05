#pragma once
// taglens — flat entities + self-referential tagging edges. Header-only, C++26.
//
// Model:
//   node — item and tag are the same kind of row. "Being a tag" is a computed
//          role (some node points an is-edge at you), never a schema type.
//   edge — child --is--> parent : implication. Multi-parent DAG; no cycles in
//          the alias-collapsed graph (checked on every insert).
//          child --as--> parent : alias ("displays as"). Out-degree <= 1 per
//          node, no alias cycles, and the merge it causes must not create an
//          implication cycle.
//   system — an independent tag namespace ("lens"). Nodes/edges/collections
//          are hard-scoped to one system; exactly one system is active.
//   collection — saved query + manual include/exclude patch (patch wins).
//   provenance — every edge records source: "human" | "rule:*" | "model:*".
//          Only human/rule count as asserted; queries can filter on that.
//   promote — the single explicit door for copying facts between systems.
//          Inferred (model:*) edges do not cross it unless explicitly allowed.
//
// The library is pure: no I/O, no JSON, no networking. State crosses the
// boundary through snapshot() / restore() as plain aggregates; serialization
// is the caller's business.
//
// Error discipline (per coding standard): invalid input (unknown ids, cycle
// requests, duplicate aliases) is a runtime condition -> tag_error; internal
// invariants (canonical convergence, post-insert acyclicity) are logic bugs
// -> contracts / contract_assert.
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

enum class edge_kind { is, as };

constexpr auto kind_name(edge_kind const k) noexcept -> char const* {
	return k == edge_kind::is ? "is" : "as";
}

constexpr auto kind_from_name(::std::string_view const s) -> edge_kind {
	if (s == "is") return edge_kind::is;
	if (s == "as") return edge_kind::as;
	throw tag_error("未知的边类型: " + ::std::string(s));
}

// "human" and "rule:*" are asserted facts; "model:*" is inference.
constexpr auto is_asserted(::std::string_view const source) noexcept -> bool {
	return source == "human" || source.starts_with("rule:");
}

struct system {
	::std::string id, name;
	::std::int64_t created = 0;
	bool archived = false;
};

struct node {
	::std::string id, system_id, label, ref;
	::std::int64_t created = 0;
};

struct edge {
	::std::string system_id, child, parent;
	edge_kind kind = edge_kind::is;
	::std::string source = "human";  // "human" | "rule:<name>" | "model:<name>@<ver>"
	double confidence = 1.0;
	::std::int64_t created = 0;
};

struct collection {
	::std::string id, system_id, name, query;
	::std::flat_map<::std::string, int> patch;  // node id -> +1 include / -1 exclude
};

// Full store state as plain aggregates — the persistence exchange format.
struct snapshot {
	::std::string active;
	::std::vector<system> systems;
	::std::vector<node> nodes;
	::std::vector<edge> edges;
	::std::vector<collection> collections;
};

struct query_options {
	bool asserted_only = false;
	double min_confidence = 0.0;
};

struct promote_options {
	bool include_closure = true;
	bool include_inferred = false;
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
// labels (including alias spellings) of the node's effective tags.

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
	node const* nd;
	::std::set<::std::string> const* eff_labels;
	bool tag_role;
	bool tagged;
};

inline auto eval_term(::std::string_view const term, eval_context const& c) -> bool {
	if (term.starts_with("name:")) return glob_match(term.substr(5), c.nd->label);
	if (term == "has:ref") return !c.nd->ref.empty();
	if (term == "is:tag") return c.tag_role;
	if (term == "is:item") return !c.tag_role;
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
	// -- systems (lenses) ---------------------------------------------------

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

	// Deep copy of one system: nodes/edges/collections duplicated under fresh
	// ids, mutations on the fork never touch the source.
	auto fork_system(::std::string_view const src_id, ::std::string_view const name) -> system {
		auto const src = find_system(src_id);
		if (!src) throw tag_error("系统不存在");
		auto const trimmed = detail::trim(name);
		auto const new_name = trimmed.empty() ? src->name + " (fork)" : trimmed;

		auto const src_nodes = nodes_of(src_id);
		auto const src_edges = edges_of(src_id);
		auto const src_cols = collections_of(src_id);

		auto const ns = create_system(new_name, false);
		::std::map<::std::string, ::std::string> remap;
		for (auto&& n0 : src_nodes) {
			auto n = n0;
			n.id = fresh_id();
			n.system_id = ns.id;
			remap[n0.id] = n.id;
			_nodes[n.id] = ::std::move(n);
		}
		for (auto&& e0 : src_edges) {
			auto e = e0;
			e.system_id = ns.id;
			e.child = remap[e0.child];
			e.parent = remap[e0.parent];
			_edges.push_back(::std::move(e));
		}
		for (auto&& c0 : src_cols) {
			collection c;
			c.id = fresh_id();
			c.system_id = ns.id;
			c.name = c0.name;
			c.query = c0.query;
			for (auto&& [nid, action] : c0.patch)
				if (auto const it = remap.find(nid); it != remap.end()) c.patch[it->second] = action;
			_collections[c.id] = ::std::move(c);
		}
		return *find_system(ns.id);
	}

	void set_archived(::std::string_view const id, bool const archived) {
		auto const it = _systems.find(::std::string(id));
		if (it == _systems.end()) throw tag_error("系统不存在");
		it->second.archived = archived;
		ensure_active_valid();
	}

	void delete_system(::std::string_view const id) {
		if (!find_system(id)) throw tag_error("系统不存在");
		erase_if_map(_nodes, [&](auto&& n) { return n.system_id == id; });
		::std::erase_if(_edges, [&](auto&& e) { return e.system_id == id; });
		erase_if_map(_collections, [&](auto&& c) { return c.system_id == id; });
		_systems.erase(::std::string(id));
		ensure_active_valid();
	}

	void set_active(::std::string_view const id) {
		auto const s = find_system(id);
		if (!s) throw tag_error("系统不存在");
		if (s->archived) throw tag_error("系统已归档，请先恢复");
		_active = ::std::string(id);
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

	// -- nodes --------------------------------------------------------------

	auto add_node(::std::string_view const sys, ::std::string_view const label,
	              ::std::string_view const ref = {}) -> node {
		if (!find_system(sys)) throw tag_error("系统不存在");
		auto const l = detail::trim(label);
		if (l.empty()) throw tag_error("名称不能为空");
		node n;
		n.id = fresh_id();
		n.system_id = ::std::string(sys);
		n.label = l;
		n.ref = detail::trim(ref);
		n.created = detail::now_sec();
		_nodes[n.id] = n;
		return n;
	}

	void rename_node(::std::string_view const id, ::std::string_view const label) {
		auto const it = _nodes.find(::std::string(id));
		if (it == _nodes.end()) throw tag_error("节点不存在");
		auto const l = detail::trim(label);
		if (l.empty()) throw tag_error("名称不能为空");
		it->second.label = l;
	}

	void delete_node(::std::string_view const id) {
		if (!_nodes.contains(::std::string(id))) throw tag_error("节点不存在");
		_nodes.erase(::std::string(id));
		::std::erase_if(_edges, [&](auto&& e) { return e.child == id || e.parent == id; });
		for (auto&& [_, c] : _collections) c.patch.erase(::std::string(id));
	}

	[[nodiscard]] auto find_node(::std::string_view const id) const -> ::std::optional<node> {
		auto const it = _nodes.find(::std::string(id));
		return it == _nodes.end() ? ::std::nullopt : ::std::optional(it->second);
	}

	[[nodiscard]] auto nodes_of(::std::string_view const sys) const -> ::std::vector<node> {
		auto out = _nodes | ::std::views::values |
		           ::std::views::filter([&](auto&& n) { return n.system_id == sys; }) |
		           ::std::ranges::to<::std::vector>();
		::std::ranges::sort(out, {}, &node::label);
		return out;
	}

	// Label lookup; with prefer_tag_role, a node already used as a tag wins
	// over a mere same-label item (so tag.apply reuses the tag, not the item).
	[[nodiscard]] auto find_by_label(::std::string_view const sys, ::std::string_view const label,
	                                 bool const prefer_tag_role = true) const
	    -> ::std::optional<node> {
		auto const l = detail::trim(label);
		::std::optional<node> first;
		for (auto&& [id, n] : _nodes) {
			if (n.system_id != sys || n.label != l) continue;
			if (!first) first = n;
			if (!prefer_tag_role) return n;
			for (auto&& e : _edges)
				if (e.kind == edge_kind::is && e.parent == id) return n;
		}
		return first;
	}

	// -- edges ----------------------------------------------------------------
	// Throws tag_error on: unknown/cross-system/self endpoints, duplicates,
	// alias out-degree > 1, and any insert whose alias-collapsed projection
	// would contain an implication cycle (message carries the cycle path).

	void add_edge(::std::string_view const child, ::std::string_view const parent,
	              edge_kind const kind, ::std::string_view const source = "human",
	              double confidence = 1.0) {
		auto const c = find_node(child);
		auto const p = find_node(parent);
		if (!c || !p) throw tag_error("节点不存在");
		if (c->system_id != p->system_id) throw tag_error("不能跨系统连边");
		if (child == parent) throw tag_error("不能连到自己");
		for (auto&& e : _edges)
			if (e.child == child && e.parent == parent && e.kind == kind)
				throw tag_error("这条边已存在");
		confidence = ::std::clamp(confidence, 0.0, 1.0);

		if (kind == edge_kind::is && canonical(child) == canonical(parent))
			throw tag_error("'" + c->label + "' 与 '" + p->label +
			                "' 是同一标签的别名，蕴含无意义");

		if (kind == edge_kind::as) {
			for (auto&& e : _edges)
				if (e.kind == edge_kind::as && e.child == child)
					throw tag_error("'" + c->label + "' 已有别名指向；as 出度不能超过 1");
			// walking the alias chain from the new parent must never reach child
			auto cur = ::std::string(parent);
			::std::set<::std::string> guard{::std::string(child)};
			for (;;) {
				if (!guard.insert(cur).second) throw tag_error("别名关系会成环，已拒绝");
				auto const nxt = alias_parent_of(cur);
				if (!nxt) break;
				cur = *nxt;
			}
		}

		edge e;
		e.system_id = c->system_id;
		e.child = ::std::string(child);
		e.parent = ::std::string(parent);
		e.kind = kind;
		auto const src = detail::trim(source);
		e.source = src.empty() ? "human" : src;
		e.confidence = confidence;
		e.created = detail::now_sec();
		_edges.push_back(::std::move(e));

		// full recheck on the alias-collapsed graph: an as-edge can merge two
		// nodes and thereby close an implication loop that neither relation
		// shows alone — insert first, verify, roll back on failure
		if (auto const cyc = find_is_cycle(c->system_id); !cyc.empty()) {
			_edges.pop_back();
			::std::string path;
			for (::std::size_t i = 0; i < cyc.size(); i++) {
				auto const n2 = find_node(cyc[i]);
				path += n2 ? n2->label : cyc[i];
				if (i + 1 < cyc.size()) path += " → ";
			}
			throw tag_error(::std::string(kind == edge_kind::is ? "蕴含" : "别名") +
			                "会导致循环，已拒绝: " + path);
		}
		if (kind == edge_kind::as) {
			// an alias merge must not degenerate any existing implication into
			// a self-loop (would be silently dropped by projection otherwise)
			for (auto&& e2 : _edges) {
				if (e2.system_id != c->system_id || e2.kind != edge_kind::is) continue;
				if (canonical(e2.child) == canonical(e2.parent)) {
					_edges.pop_back();
					auto const a2 = find_node(e2.child);
					auto const b2 = find_node(e2.parent);
					throw tag_error("该别名会让蕴含边 '" + (a2 ? a2->label : e2.child) + " → " +
					                (b2 ? b2->label : e2.parent) + "' 退化为自环，已拒绝");
				}
			}
		}
	}

	void remove_edge(::std::string_view const child, ::std::string_view const parent,
	                 edge_kind const kind) {
		auto const it = ::std::ranges::find_if(_edges, [&](auto&& e) {
			return e.child == child && e.parent == parent && e.kind == kind;
		});
		if (it == _edges.end()) throw tag_error("边不存在");
		_edges.erase(it);
	}

	[[nodiscard]] auto edges_of(::std::string_view const sys) const -> ::std::vector<edge> {
		return _edges | ::std::views::filter([&](auto&& e) { return e.system_id == sys; }) |
		       ::std::ranges::to<::std::vector>();
	}

	// -- resolution pipeline --------------------------------------------------

	// follow the as-chain to its end: the node's identity after alias merge
	[[nodiscard]] auto canonical(::std::string_view const id) const -> ::std::string {
		auto cur = ::std::string(id);
		::std::set<::std::string> seen;
		for (;;) {
			// a revisit means an alias cycle survived insertion checks — logic bug
			auto const first_visit = seen.insert(cur).second;
			contract_assert(first_visit);
			auto const nxt = alias_parent_of(cur);
			if (!nxt) return cur;
			cur = *nxt;
		}
	}

	// everything reachable from canonical(id) over the alias-collapsed
	// is-graph — the implication closure, as canonical ids
	[[nodiscard]] auto effective_tags(::std::string_view const id,
	                                  query_options const opt = {}) const
	    -> ::std::set<::std::string> {
		auto const nd = find_node(id);
		if (!nd) throw tag_error("节点不存在");
		auto const adj = projected_is(nd->system_id, opt);
		return reach_from(canonical(id), adj);
	}

	[[nodiscard]] auto effective_all(::std::string_view const sys,
	                                 query_options const opt = {}) const
	    -> ::std::map<::std::string, ::std::set<::std::string>> {
		auto const adj = projected_is(sys, opt);
		::std::map<::std::string, ::std::set<::std::string>> out;
		for (auto&& [id, n] : _nodes)
			if (n.system_id == sys) out[id] = reach_from(canonical(id), adj);
		return out;
	}

	// -- query ------------------------------------------------------------------
	// Empty expr matches all nodes of the system. Results sorted by label.

	[[nodiscard]] auto query(::std::string_view const sys, ::std::string_view const expr,
	                         query_options const opt = {}) const -> ::std::vector<::std::string> {
		if (!find_system(sys)) throw tag_error("系统不存在");
		detail::query_node ast;
		if (auto const toks = detail::lex(expr); !toks.empty()) {
			detail::query_parser qp{._toks = toks};
			ast = qp.expr();
			if (qp._i != toks.size()) throw tag_error("查询语法错误：多余的 ')'");
		}
		auto const adj = projected_is(sys, opt);
		// canonical id -> every label that collapses onto it (so both alias
		// spellings are searchable, Hydrus-sibling style)
		::std::map<::std::string, ::std::set<::std::string>> labels_of;
		for (auto&& [id, n] : _nodes)
			if (n.system_id == sys) labels_of[canonical(id)].insert(n.label);
		::std::set<::std::string> tag_role;
		for (auto&& e : _edges)
			if (e.system_id == sys && e.kind == edge_kind::is) tag_role.insert(e.parent);

		::std::vector<::std::string> out;
		for (auto&& [id, nd] : _nodes) {
			if (nd.system_id != sys) continue;
			auto const eff = reach_from(canonical(id), adj);
			::std::set<::std::string> eff_labels;
			for (auto&& t : eff)
				if (auto const it = labels_of.find(t); it != labels_of.end())
					eff_labels.insert(it->second.begin(), it->second.end());
			detail::eval_context const c{.nd = &nd,
			                             .eff_labels = &eff_labels,
			                             .tag_role = tag_role.contains(id),
			                             .tagged = !eff.empty()};
			if (detail::eval_query(ast, c)) out.push_back(id);
		}
		sort_by_label(out);
		return out;
	}

	// -- collections -------------------------------------------------------------

	auto create_collection(::std::string_view const sys, ::std::string_view const name,
	                       ::std::string_view const query) -> collection {
		if (!find_system(sys)) throw tag_error("系统不存在");
		collection c;
		c.id = fresh_id();
		c.system_id = ::std::string(sys);
		auto const n = detail::trim(name);
		auto const q = detail::trim(query);
		c.name = n.empty() ? (q.empty() ? "collection" : q) : n;
		c.query = ::std::string(query);
		_collections[c.id] = c;
		return c;
	}

	void set_collection_query(::std::string_view const id, ::std::string_view const query) {
		auto const it = _collections.find(::std::string(id));
		if (it == _collections.end()) throw tag_error("collection 不存在");
		it->second.query = ::std::string(query);
	}

	// action: +1 force-include, -1 force-exclude, 0 clear the patch entry
	void patch_collection(::std::string_view const id, ::std::string_view const node_id,
	                      int const action) {
		auto const it = _collections.find(::std::string(id));
		if (it == _collections.end()) throw tag_error("collection 不存在");
		if (action == 0) {
			it->second.patch.erase(::std::string(node_id));
			return;
		}
		auto const n = find_node(node_id);
		if (!n || n->system_id != it->second.system_id)
			throw tag_error("节点不在该 collection 的系统中");
		it->second.patch[::std::string(node_id)] = action > 0 ? 1 : -1;
	}

	void delete_collection(::std::string_view const id) {
		if (!_collections.erase(::std::string(id))) throw tag_error("collection 不存在");
	}

	[[nodiscard]] auto find_collection(::std::string_view const id) const
	    -> ::std::optional<collection> {
		auto const it = _collections.find(::std::string(id));
		return it == _collections.end() ? ::std::nullopt : ::std::optional(it->second);
	}

	[[nodiscard]] auto collections_of(::std::string_view const sys) const
	    -> ::std::vector<collection> {
		auto out = _collections | ::std::views::values |
		           ::std::views::filter([&](auto&& c) { return c.system_id == sys; }) |
		           ::std::ranges::to<::std::vector>();
		::std::ranges::sort(out, {}, &collection::name);
		return out;
	}

	// query base + manual patch; the patch always wins (USD includes/excludes)
	[[nodiscard]] auto materialize(::std::string_view const id,
	                               query_options const opt = {}) const
	    -> ::std::vector<::std::string> {
		auto const c = find_collection(id);
		if (!c) throw tag_error("collection 不存在");
		::std::set<::std::string> result;
		if (!detail::trim(c->query).empty())
			for (auto&& nid : query(c->system_id, c->query, opt)) result.insert(nid);
		for (auto&& [nid, action] : c->patch) {
			if (!_nodes.contains(nid)) continue;  // stale patch entries are inert
			if (action > 0) result.insert(nid);
			else result.erase(nid);
		}
		auto out = result | ::std::ranges::to<::std::vector>();
		sort_by_label(out);
		return out;
	}

	// -- promote ---------------------------------------------------------------
	// Copies the given nodes from src into dst (label-matched dedupe),
	// optionally expanding each with its alias chain + implication closure,
	// then copies the edges among the copied set. Returns copied node count.
	// Inferred (model:*) edges cross only with include_inferred — inference
	// may be plentiful in a throwaway lens, but entering a long-lived system
	// requires a human.

	auto promote(::std::string_view const src_sys, ::std::vector<::std::string> const& node_ids,
	             ::std::string_view const dst_sys, promote_options const opt = {}) -> int {
		if (!find_system(src_sys)) throw tag_error("来源系统不存在");
		auto const dst = find_system(dst_sys);
		if (!dst) throw tag_error("目标系统不存在");
		if (src_sys == dst_sys) throw tag_error("来源与目标是同一个系统");
		if (dst->archived) throw tag_error("目标系统已归档");

		::std::set<::std::string> sel;
		for (auto&& id : node_ids) {
			auto const n = find_node(id);
			if (!n || n->system_id != src_sys) throw tag_error("节点不在来源系统中: " + id);
			sel.insert(id);
		}
		if (sel.empty()) throw tag_error("没有选中任何节点");

		if (opt.include_closure) {
			auto const adj = projected_is(
			    src_sys, {.asserted_only = !opt.include_inferred, .min_confidence = 0});
			auto const seed = sel | ::std::ranges::to<::std::vector>();
			for (auto&& id : seed) {
				auto cur = id;
				::std::set<::std::string> guard;
				while (guard.insert(cur).second) {
					sel.insert(cur);
					auto const nxt = alias_parent_of(cur);
					if (!nxt) break;
					cur = *nxt;
				}
				for (auto&& t : reach_from(canonical(id), adj)) sel.insert(t);
			}
		}

		::std::map<::std::string, ::std::string> remap;
		for (auto&& id : sel) {
			auto const n = find_node(id);
			auto const ex = find_by_label(dst_sys, n->label, true);
			remap[id] = ex ? ex->id : add_node(dst_sys, n->label, n->ref).id;
		}

		auto const to_copy =
		    _edges | ::std::views::filter([&](auto&& e) {
			    return e.system_id == src_sys && sel.contains(e.child) && sel.contains(e.parent) &&
			           (opt.include_inferred || is_asserted(e.source));
		    }) |
		    ::std::ranges::to<::std::vector>();
		for (auto&& e : to_copy) {
			try {
				add_edge(remap[e.child], remap[e.parent], e.kind, e.source, e.confidence);
			} catch (tag_error const&) {
				// duplicate in destination, or an invariant would break there — skip
			}
		}
		return static_cast<int>(remap.size());
	}

	// -- persistence exchange ----------------------------------------------------
	// The library does no I/O; serialize the snapshot however you like.

	[[nodiscard]] auto to_snapshot() const -> snapshot {
		return {.active = _active,
		        .systems = _systems | ::std::views::values | ::std::ranges::to<::std::vector>(),
		        .nodes = _nodes | ::std::views::values | ::std::ranges::to<::std::vector>(),
		        .edges = _edges,
		        .collections =
		            _collections | ::std::views::values | ::std::ranges::to<::std::vector>()};
	}

	// Tolerant reconstruction: entities referencing unknown owners are
	// dropped, a usable active system is guaranteed afterwards.
	static auto restore(snapshot const& snap) -> store {
		store s;
		for (auto&& sys : snap.systems)
			if (!sys.id.empty()) s._systems[sys.id] = sys;
		for (auto&& n : snap.nodes)
			if (!n.id.empty() && s._systems.contains(n.system_id)) s._nodes[n.id] = n;
		for (auto&& e : snap.edges)
			if (s._nodes.contains(e.child) && s._nodes.contains(e.parent)) s._edges.push_back(e);
		for (auto&& c : snap.collections)
			if (!c.id.empty() && s._systems.contains(c.system_id)) s._collections[c.id] = c;
		s._active = snap.active;
		if (s._systems.empty()) {
			s.create_system("默认系统", true);
		} else if (!s._systems.contains(s._active)) {
			s._active.clear();
			for (auto&& [id, sys] : s._systems)
				if (!sys.archived) {
					s._active = id;
					break;
				}
			if (s._active.empty()) s._active = s._systems.begin()->first;
		}
		return s;
	}

	// -- internals ("_" prefix = private by convention) ---------------------------

	::std::flat_map<::std::string, system> _systems;
	::std::flat_map<::std::string, node> _nodes;
	::std::vector<edge> _edges;
	::std::flat_map<::std::string, collection> _collections;
	::std::string _active;

	auto fresh_id() const -> ::std::string
	    post(r : !_nodes.contains(r) && !_systems.contains(r) && !_collections.contains(r)) {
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
			if (!_nodes.contains(id) && !_systems.contains(id) && !_collections.contains(id))
				return id;
		}
	}

	auto alias_parent_of(::std::string_view const id) const -> ::std::optional<::std::string> {
		for (auto&& e : _edges)
			if (e.kind == edge_kind::as && e.child == id) return e.parent;
		return ::std::nullopt;
	}

	// alias-collapsed is-graph: canon(child) -> {canon(parent), ...}
	auto projected_is(::std::string_view const sys, query_options const opt) const
	    -> ::std::map<::std::string, ::std::set<::std::string>> {
		::std::map<::std::string, ::std::set<::std::string>> adj;
		for (auto&& e : _edges) {
			if (e.system_id != sys || e.kind != edge_kind::is) continue;
			if (opt.asserted_only && !is_asserted(e.source)) continue;
			if (e.confidence < opt.min_confidence) continue;
			auto c = canonical(e.child);
			auto p = canonical(e.parent);
			if (c != p) adj[::std::move(c)].insert(::std::move(p));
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

	// DFS three-color cycle finder on the projected graph; returns one cycle
	// path (first node repeated at the end) or empty if acyclic
	auto find_is_cycle(::std::string_view const sys) const -> ::std::vector<::std::string> {
		auto const adj = projected_is(sys, {});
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

	void ensure_active_valid() {
		if (auto const act = find_system(_active); act && !act->archived) return;
		_active.clear();
		for (auto&& [id, sys] : _systems)
			if (!sys.archived) {
				_active = id;
				return;
			}
		create_system("默认系统", true);
	}

	void sort_by_label(::std::vector<::std::string>& ids) const {
		::std::ranges::sort(ids, [&](auto&& a, auto&& b) {
			auto const na = find_node(a);
			auto const nb = find_node(b);
			auto const& la = na ? na->label : a;
			auto const& lb = nb ? nb->label : b;
			if (la != lb) return la < lb;
			return a < b;
		});
	}

	template <typename Map, typename Pred>
	void erase_if_map(Map& m, Pred&& pred) {
		// flat_map lacks std::erase_if support in this libstdc++; rebuild instead
		Map kept;
		for (auto&& [k, v] : m)
			if (!pred(v)) kept[k] = v;
		m = ::std::move(kept);
	}
};

}  // namespace taglens
