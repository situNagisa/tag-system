#pragma once
// Task aggregation layer (app code, NOT part of the taglens library).
//
// A task is one actionable item pulled from an external source (gerrit change,
// jenkins job, lark todo, manual note). Its id carries the source prefix
// ("gerrit:12345"), which makes sync upserts naturally idempotent.
//
// Sync discipline: upsert_synced only ever touches what the source owns
// (title/url/state/detail/updated/stale). The local judgement fields —
// done / hidden / systems — belong to the human and survive every sync.
#include <cstdint>
#include <string>
#include <vector>

#include <taglens/taglens.hpp>

#include "json.hpp"

namespace app {

struct app_error : ::std::runtime_error {
	using runtime_error::runtime_error;
};

struct task {
	::std::string id;      // "<source>:<external id>" | "manual:<hex>"
	::std::string source;  // "gerrit" | "jenkins" | "lark-task" | "lark-approval" | "manual"
	::std::string title, url;
	::std::string state;   // source-native: open/merged | pending | success/failure/building
	::std::string detail;  // one line of context: "CR+2 V+1 branch=main", initiator, build #
	::std::int64_t updated = 0;
	bool done = false;    // local completion mark, independent of source state
	bool hidden = false;  // user dismissed it
	bool stale = false;   // last sync of its source did not return it anymore
	::std::vector<::std::string> systems;  // associated taglens system ids
};

struct task_store {
	::std::vector<task> _tasks;

	// Merge one source's sync result. Matched ids get the source-owned fields
	// refreshed; unmatched fresh tasks are inserted; existing tasks of this
	// source missing from `fresh` are marked stale (never auto-deleted).
	void upsert_synced(::std::string_view source, ::std::vector<task> const& fresh);

	auto add_manual(::std::string_view title, ::std::string_view url) -> task;

	auto find(::std::string_view id) const -> task const*;
	void set_done(::std::string_view id, bool done);
	void set_hidden(::std::string_view id, bool hidden);
	void remove(::std::string_view id);

	void link_system(::std::string_view id, ::std::string_view system_id);
	void unlink_system(::std::string_view id, ::std::string_view system_id);
	// drop associations whose system no longer exists in the tag store
	void prune_systems(::taglens::store const& s);

	[[nodiscard]] auto to_json() const -> tj::value;
	static auto from_json(tj::value const& v) -> task_store;
	void save(::std::string const& path) const;  // atomic: tmp + rename
	static auto load(::std::string const& path) -> task_store;  // missing file -> empty

	auto find_mut(::std::string_view id) -> task*;
};

}  // namespace app
