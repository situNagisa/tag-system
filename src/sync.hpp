#pragma once
// Connectors: pull actionable items from 飞书 (lark-cli), Gerrit and Jenkins
// (curl) into task rows.
//
// Split by phase so the slow half never holds the store lock:
//   fetch_all(cfg)          — subprocess calls, seconds; NO locks
//   task_store.upsert_synced — cheap merge under the server mutex
//
// The parse_* functions are pure (string in, tasks out) and unit-tested on
// canned fixtures; fetch_all is the only place that spawns processes.
#include <map>
#include <string>
#include <vector>

#include "tasks.hpp"

namespace app {

struct lark_config {
	bool enabled = true;
};

struct gerrit_config {
	::std::string base, user, http_password;
	::std::vector<::std::string> queries = {"is:open owner:self",
	                                        "is:open reviewer:self -owner:self"};
};

struct jenkins_config {
	::std::string base, user, token;
	::std::vector<::std::string> jobs;
};

struct app_config {
	int sync_minutes = 5;
	lark_config lark;
	gerrit_config gerrit;
	jenkins_config jenkins;
};

// enabled = the config is complete enough to try
auto gerrit_enabled(gerrit_config const& c) -> bool;
auto jenkins_enabled(jenkins_config const& c) -> bool;

struct source_status {
	::std::string source;
	::std::int64_t last_sync = 0;
	bool ok = true;
	::std::string error;
};

struct fetch_output {
	// source -> fresh tasks; only sources whose fetch succeeded appear here
	::std::map<::std::string, ::std::vector<task>> by_source;
	::std::vector<source_status> statuses;
};

// -- command / url builders (testable) --
auto gerrit_query_url(gerrit_config const& c, ::std::string_view query) -> ::std::string;
auto jenkins_api_url(jenkins_config const& c, ::std::string_view job) -> ::std::string;
auto jenkins_job_url(jenkins_config const& c, ::std::string_view job) -> ::std::string;

// -- pure parsers --
auto parse_lark_tasks(::std::string_view json_text) -> ::std::vector<task>;
auto parse_lark_approvals(::std::string_view json_text) -> ::std::vector<task>;
// raw = gerrit response body, XSSI guard line )]}'` included
auto parse_gerrit_changes(::std::string_view raw, gerrit_config const& c)
    -> ::std::vector<task>;
auto parse_jenkins_job(::std::string_view json_text, ::std::string_view job,
                       jenkins_config const& c) -> ::std::vector<task>;

// -- orchestration (subprocesses; call WITHOUT holding the store lock) --
auto fetch_all(app_config const& cfg) -> fetch_output;

}  // namespace app
