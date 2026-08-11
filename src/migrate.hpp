#pragma once
// Data migrations (pure tj::value / snapshot transforms, unit-testable).
//
// v1 -> v2: nodes belonged to systems; tasks were an aggregated feed.
//   data file : v1 nodes with identical (label, ref) across systems merge
//               into ONE pool item; edges keep their system and follow the
//               remap. as-edges and collections are dropped (features removed;
//               the original file is backed up as *.v1.bak first).
//   tasks file: 退役（v2.14 删掉「程序任务」这个概念，见 §2）。旧的
//               taglens_tasks.json / *.v1.bak 留在盘上当存档，程序不再读它。
//
// v2 -> v2.1 (every load): the old model let ANY item be an edge parent.
//   Now only tag-kind items may be parents. enforce_tag_parents() keeps the
//   user's intent: for each edge whose parent is a content item, a tag with
//   the same label is created (once) and the edge re-pointed at it; the
//   content item stays in the pool, untagged. strip_as_edges() drops v2
//   alias edges before the snapshot is materialized (the field no longer
//   exists on taglens::edge, so parsing them blind would silently turn
//   aliases into implications).
#include <format>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <taglens/taglens.hpp>

#include "json.hpp"
#include "sync.hpp"

namespace app {

inline auto looks_like_v1_data(tj::value const& v) -> bool {
	return v.is_obj() && v.get("nodes").is_arr() && !v.get("items").is_arr();
}

// drop edges whose "kind" says alias, IN the raw JSON, before from_value —
// returns how many were removed
inline auto strip_as_edges(tj::value& v) -> int {
	if (!v.is_obj()) return 0;
	auto const it = ::std::get_if<tj::object>(&v.v);
	if (!it) return 0;
	auto const e = it->find("edges");
	if (e == it->end() || !e->second.is_arr()) return 0;
	auto& arr = ::std::get<tj::array>(e->second.v);
	auto const before = arr.size();
	::std::erase_if(arr, [](tj::value const& x) { return x.str("kind") == "as"; });
	return static_cast<int>(before - arr.size());
}

// only tags may be edge parents (v2.1 rule). Returns number of re-pointed
// edges; auto-created tags carry the old parent's label.
inline auto enforce_tag_parents(::taglens::snapshot& snap) -> int {
	::std::map<::std::string, ::taglens::item*> by_id;
	::std::set<::std::string> ids;
	for (auto&& i : snap.items) {
		by_id[i.id] = &i;
		ids.insert(i.id);
	}
	for (auto&& s : snap.systems) ids.insert(s.id);

	::std::map<::std::string, ::std::string> tag_of_label;  // label -> tag item id
	for (auto&& i : snap.items)
		if (i.is_tag() && !tag_of_label.contains(i.label)) tag_of_label[i.label] = i.id;

	int fixed = 0;
	int seq = 0;
	::std::vector<::taglens::item> created;
	for (auto&& e : snap.edges) {
		auto const p = by_id.find(e.parent);
		if (p == by_id.end() || p->second->is_tag()) continue;
		auto const& label = p->second->label;
		auto tag_it = tag_of_label.find(label);
		if (tag_it == tag_of_label.end()) {
			::taglens::item t;
			do t.id = ::std::format("tagfix{:04}", seq++);
			while (ids.contains(t.id));
			ids.insert(t.id);
			t.label = label;
			t.kind = ::taglens::item::tag_kind;
			t.created = p->second->created;
			created.push_back(t);
			tag_it = tag_of_label.emplace(label, t.id).first;
		}
		e.parent = tag_it->second;
		fixed++;
	}
	for (auto&& t : created) snap.items.push_back(::std::move(t));
	return fixed;
}

// v3 -> v4：透镜从「各自一套标签关系」变成「取景范围」，所以要把所有透镜的边
// **合并成全局唯一的一套**，统一挂到 base 底下。
//   base 选谁：边最多的那个透镜（并列时取 active，再不行取第一个）——这样绝大
//   多数情况下 id 不变，用户那套关系原地就位。
//   去重：同一对 (child,parent) 只留一条。
//   成环：两块透镜各有 X→Y 和 Y→X 时合并会成环，库层 restore 不查环，所以
//   **这里必须查**，成环的那条丢掉并计数（宁可少一条边，也不能让整张图非法）。
struct edge_merge {
	int merged = 0;    // 搬过来的边（原本不在 base 下的）
	int dropped = 0;   // 重复
	int cyclic = 0;    // 因为会成环而丢掉的
};

inline auto merge_edge_systems(::taglens::snapshot& snap) -> edge_merge {
	edge_merge r;
	if (snap.systems.empty()) return r;

	::std::map<::std::string, int> cnt;
	for (auto&& e : snap.edges) cnt[e.system_id]++;
	::std::string base = snap.base;
	if (base.empty() || !cnt.contains(base)) {
		int best = -1;
		for (auto&& s : snap.systems) {
			auto const n = cnt.contains(s.id) ? cnt[s.id] : 0;
			if (n > best) { best = n; base = s.id; }
		}
		if (best == 0 && !snap.active.empty()) base = snap.active;
	}
	snap.base = base;

	// 逐条搬过去，边搬边查环（父子方向：child -> parent）
	::std::map<::std::string, ::std::vector<::std::string>> up;
	auto reaches = [&](::std::string const& from, ::std::string const& to) {
		::std::vector<::std::string> st{from};
		::std::set<::std::string> seen{from};
		while (!st.empty()) {
			auto const n = st.back();
			st.pop_back();
			if (n == to) return true;
			for (auto&& p : up[n])
				if (seen.insert(p).second) st.push_back(p);
		}
		return false;
	};

	::std::set<::std::pair<::std::string, ::std::string>> seen;
	::std::vector<::taglens::edge> out;
	for (auto&& e : snap.edges) {
		auto const key = ::std::pair(e.child, e.parent);
		if (!seen.insert(key).second) { r.dropped++; continue; }
		if (e.child == e.parent || reaches(e.parent, e.child)) { r.cyclic++; continue; }
		if (e.system_id != base) r.merged++;
		up[e.child].push_back(e.parent);
		auto ne = e;
		ne.system_id = base;
		out.push_back(::std::move(ne));
	}
	snap.edges = ::std::move(out);
	return r;
}

// v4 -> v5：透镜不再是独立实体（用户嫌多一层），直接就是标签。旧的透镜记录
// 全部退役——只留 base 那一个 system 给边当挂靠点，透镜栏清空、active 清空。
// 返回退役掉几块。**必须在 merge_edge_systems 之后调**（那时边都在 base 下了）。
inline auto retire_lens_systems(::taglens::snapshot& snap) -> int {
	auto const before = static_cast<int>(snap.systems.size());
	::std::erase_if(snap.systems, [&](auto&& s) { return s.id != snap.base; });
	snap.lenses.clear();
	snap.active.clear();
	return before - static_cast<int>(snap.systems.size());
}

struct v1_data_migration {
	::taglens::snapshot snap;
	int merged_items = 0;
	int dropped_collections = 0;
};

inline auto guess_kind(::std::string const& ref) -> ::std::string {
	if (ref.empty()) return "";
	if (ref.starts_with("http://") || ref.starts_with("https://")) return "url";
	return "file";
}

inline auto migrate_v1_data(tj::value const& v) -> v1_data_migration {
	v1_data_migration out;
	out.snap.version = 3;
	out.snap.active = v.str("active");
	for (auto&& s : v.get("systems").items()) {
		if (s.str("id").empty()) continue;
		out.snap.systems.push_back({.id = s.str("id"),
		                            .name = s.str("name", "未命名系统"),
		                            .created = static_cast<::std::int64_t>(s.num("created")),
		                            .archived = s.boolean("archived")});
	}
	// merge v1 nodes by (label, ref): same thing seen through two lenses is
	// one pool item now
	::std::map<::std::string, ::std::string> canonical_id;  // label\x1f ref -> item id
	::std::map<::std::string, ::std::string> remap;         // v1 node id -> item id
	for (auto&& n : v.get("nodes").items()) {
		auto const id = n.str("id");
		if (id.empty()) continue;
		auto const label = n.str("label");
		auto const ref = n.str("ref");
		auto const key = label + '\x1f' + ref;
		if (auto const it = canonical_id.find(key); it != canonical_id.end()) {
			remap[id] = it->second;
			out.merged_items++;
			continue;
		}
		canonical_id[key] = id;
		remap[id] = id;
		out.snap.items.push_back({.id = id,
		                          .label = label,
		                          .ref = ref,
		                          .kind = guess_kind(ref),
		                          .note = "",
		                          .ext = "",
		                          .meta = {},
		                          .created = static_cast<::std::int64_t>(n.num("created"))});
	}
	for (auto&& e : v.get("edges").items()) {
		if (e.str("kind", "is") != "is") continue;  // as-aliases died with v2.1
		auto const c = remap.find(e.str("child"));
		auto const p = remap.find(e.str("parent"));
		if (c == remap.end() || p == remap.end()) continue;
		if (c->second == p->second) continue;  // merge collapsed it into a self-loop
		out.snap.edges.push_back({.system_id = e.str("system_id"),
		                          .child = c->second,
		                          .parent = p->second,
		                          .source = e.str("source", "human"),
		                          .confidence = e.num("confidence", 1),
		                          .created = static_cast<::std::int64_t>(e.num("created"))});
	}
	out.dropped_collections = static_cast<int>(v.get("collections").items().size());
	enforce_tag_parents(out.snap);
	return out;
}

// v5 -> v6：透镜从「一个标签」变成「一组挑进来的项」（过滤器）。
//   旧形态：`lenses` 是一串**标签 id**，`active` 是其中一个标签 id。
//   新形态：`lenses` 是 `[{id,name,members[]}]`，`active` 是过滤器 id。
// 每块旧透镜原地变成一个**同名过滤器、成员就是那个标签本身**——语义等价
// （新规则里"成员是标签"就等于"包含它标记的一切"），用户的透镜栏一条不少。
//
// **必须在 from_value<snapshot> 之前跑**：`lenses` 的元素类型变了，反射解析
// 撞上一串字符串会直接抛/吃掉（这就是不能等到 snapshot 层再改的原因）。
inline auto migrate_lens_filters(tj::value& v) -> int {
	if (!v.is_obj()) return 0;
	auto const arr = v.get("lenses");
	if (!arr.is_arr()) return 0;
	auto const& old = arr.items();
	if (old.empty() || !old.front().is_str()) return 0;   // 已经是新形态

	// 标签 id -> 标签名（做过滤器的名字，用户看到的还是那个词）
	::std::map<::std::string, ::std::string> label;
	for (auto&& it : v.get("items").items())
		if (!it.str("id").empty()) label[it.str("id")] = it.str("label");

	auto const act = v.str("active");
	::std::string new_act;
	auto out = tj::value::arr();
	int n = 0;
	for (auto&& t : old) {
		if (!t.is_str() || t.as_str().empty()) continue;
		auto const tag = t.as_str();
		auto f = tj::value::obj();
		auto const fid = "lens:" + tag;
		auto mem = tj::value::arr();
		mem.push(tag);
		f.set("id", fid);
		f.set("name", label.count(tag) ? label[tag] : tag);
		f.set("members", ::std::move(mem));
		f.set("created", 0);
		out.push(::std::move(f));
		if (tag == act) new_act = fid;
		n++;
	}
	v.set("lenses", ::std::move(out));
	v.set("active", new_act);   // 旧 active 是标签 id，在新模型里不是合法值
	return n;
}

// v6 之前不拦「同时挂着父标签和子标签」，历史数据里可能有。规则是**留最具体的**：
// 一个条目的某个直接父标签，只要是它另一个直接父标签的祖先，就是冗余的，删掉。
inline auto prune_redundant_edges(::taglens::snapshot& snap) -> int {
	// child -> 直接父标签
	::std::map<::std::string, ::std::vector<::std::string>> direct;
	// tag -> 直接上级（算祖先用）
	::std::map<::std::string, ::std::set<::std::string>> up;
	for (auto&& e : snap.edges) {
		direct[e.child].push_back(e.parent);
		up[e.child].insert(e.parent);
	}
	auto const anc = [&](::std::string const& id) {
		::std::set<::std::string> out;
		::std::vector<::std::string> st{id};
		::std::set<::std::string> seen{id};
		while (!st.empty()) {
			auto const cur = st.back();
			st.pop_back();
			auto const it = up.find(cur);
			if (it == up.end()) continue;
			for (auto&& p : it->second)
				if (seen.insert(p).second) {
					out.insert(p);
					st.push_back(p);
				}
		}
		return out;
	};
	::std::set<::std::pair<::std::string, ::std::string>> drop;
	for (auto&& [child, ps] : direct) {
		if (ps.size() < 2) continue;
		::std::set<::std::string> covered;
		for (auto&& p : ps)
			for (auto&& a : anc(p))
				if (::std::ranges::find(ps, a) != ps.end()) covered.insert(a);
		for (auto&& c : covered) drop.emplace(child, c);
	}
	if (drop.empty()) return 0;
	auto const before = snap.edges.size();
	::std::erase_if(snap.edges, [&](auto&& e) { return drop.contains({e.child, e.parent}); });
	return static_cast<int>(before - snap.edges.size());
}

}  // namespace app
