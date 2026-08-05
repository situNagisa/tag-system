#include "sync.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <ranges>
#include <set>

#include "json.hpp"
#include "proc.hpp"

namespace app {

namespace {

auto now_sec() noexcept -> ::std::int64_t {
	return ::std::chrono::duration_cast<::std::chrono::seconds>(
	           ::std::chrono::system_clock::now().time_since_epoch())
	    .count();
}

// double-quote an argument for `cmd /c`: quotes make &, spaces and | literal.
// Embedded quotes are stripped (they would end the quoted span) — none of the
// config fields legitimately contain them.
auto quoted(::std::string_view const s) -> ::std::string {
	::std::string out = "\"";
	for (auto&& c : s)
		if (c != '"') out += c;
	out += '"';
	return out;
}

auto strip_trailing_slash(::std::string s) -> ::std::string {
	while (!s.empty() && s.back() == '/') s.pop_back();
	return s;
}

// first ~n bytes of a diagnostic string, single line
auto brief(::std::string_view s, ::std::size_t const n = 200) -> ::std::string {
	::std::string out(s.substr(0, n));
	for (auto&& c : out)
		if (c == '\n' || c == '\r') c = ' ';
	return out;
}

}  // namespace

auto gerrit_enabled(gerrit_config const& c) -> bool {
	return !c.base.empty() && !c.user.empty() && !c.http_password.empty();
}

auto jenkins_enabled(jenkins_config const& c) -> bool {
	return !c.base.empty() && !c.jobs.empty();
}

// ---------------------------------------------------------------- builders

auto gerrit_query_url(gerrit_config const& c, ::std::string_view const query)
    -> ::std::string {
	// '+' is Gerrit's own space form — avoids %XX, which cmd could mangle
	::std::string q;
	for (auto&& ch : query) q += ch == ' ' ? '+' : ch;
	return strip_trailing_slash(c.base) + "/a/changes/?q=" + q + "&o=LABELS";
}

auto jenkins_api_url(jenkins_config const& c, ::std::string_view const job) -> ::std::string {
	return jenkins_job_url(c, job) + "/api/json?tree=lastBuild[number,result,building,url,timestamp]";
}

auto jenkins_job_url(jenkins_config const& c, ::std::string_view const job) -> ::std::string {
	// "folder/name" -> "/job/folder/job/name"
	auto out = strip_trailing_slash(c.base);
	for (auto&& part : job | ::std::views::split('/')) {
		out += "/job/";
		out.append(part.begin(), part.end());
	}
	return out;
}

// ---------------------------------------------------------------- parsers

auto parse_lark_tasks(::std::string_view const json_text) -> ::std::vector<task> {
	auto const v = tj::value::parse(json_text);
	if (!v.boolean("ok", true) && !v.get("data").is_obj())
		throw app_error("lark-cli 返回失败: " + brief(v.str("error", "未知错误")));
	::std::vector<task> out;
	for (auto&& item : v.get("data").get("items").items()) {
		task t;
		t.id = "lark-task:" + item.str("guid");
		t.source = "lark-task";
		t.title = item.str("summary", "(无标题)");
		t.url = item.str("url");
		t.state = item.boolean("completed") ? "done" : "open";
		if (auto const due = item.str("due_at"); due.size() >= 10)
			t.detail = "截止 " + due.substr(0, 10);
		if (item.str("guid").empty()) continue;
		out.push_back(::std::move(t));
	}
	return out;
}

auto parse_lark_approvals(::std::string_view const json_text) -> ::std::vector<task> {
	auto const v = tj::value::parse(json_text);
	if (!v.boolean("ok", true) && !v.get("data").is_obj())
		throw app_error("lark-cli 返回失败: " + brief(v.str("error", "未知错误")));
	::std::vector<task> out;
	for (auto&& item : v.get("data").get("tasks").items()) {
		task t;
		auto const tid = item.str("task_id");
		if (tid.empty()) continue;
		t.id = "lark-approval:" + tid;
		t.source = "lark-approval";
		t.title = item.str("title");
		if (t.title.empty()) t.title = item.str("definition_name", "(审批)");
		t.url = item.str("link");
		t.state = "pending";
		::std::string kv;
		for (auto&& s : item.get("summaries").items()) {
			if (!kv.empty()) kv += "  ";
			kv += s.str("key") + ":" + s.str("value");
			if (kv.size() > 60) break;
		}
		auto const group = item.str("definition_group_name");
		t.detail = group.empty() ? kv : (kv.empty() ? group : group + " · " + kv);
		out.push_back(::std::move(t));
	}
	return out;
}

auto parse_gerrit_changes(::std::string_view raw, gerrit_config const& c)
    -> ::std::vector<task> {
	// strip the XSSI guard line: )]}'
	if (auto const pos = raw.find('\n');
	    pos != ::std::string_view::npos && raw.substr(0, 4) == ")]}'")
		raw = raw.substr(pos + 1);
	auto const v = tj::value::parse(raw);
	if (!v.is_arr()) throw app_error("Gerrit 响应不是数组: " + brief(raw));

	auto const label_mark = [](tj::value const& labels, ::std::string_view const name,
	                           ::std::string_view const abbrev) -> ::std::string {
		auto const& l = labels.get(name);
		if (!l.is_obj()) return {};
		if (l.get("rejected").is_obj()) return ::std::string(abbrev) + "-2";
		if (l.get("approved").is_obj()) return ::std::string(abbrev) + "+2";
		if (l.get("disliked").is_obj()) return ::std::string(abbrev) + "-1";
		if (l.get("recommended").is_obj()) return ::std::string(abbrev) + "+1";
		return {};
	};

	::std::vector<task> out;
	for (auto&& ch : v.items()) {
		auto const num = ch.num("_number", 0);
		if (!num) continue;
		auto const num_text = ::std::format("{}", static_cast<::std::int64_t>(num));
		task t;
		t.id = "gerrit:" + num_text;
		t.source = "gerrit";
		t.title = ch.str("subject", "(no subject)");
		t.url = strip_trailing_slash(c.base) + "/c/" + ch.str("project") + "/+/" + num_text;
		auto status = ch.str("status", "NEW");
		for (auto&& s : status)
			if (s >= 'A' && s <= 'Z') s = static_cast<char>(s + 32);
		t.state = status == "new" ? "open" : status;  // open / merged / abandoned
		::std::string d = ch.str("project") + " " + ch.str("branch");
		if (auto const cr = label_mark(ch.get("labels"), "Code-Review", "CR"); !cr.empty())
			d += " " + cr;
		if (auto const ve = label_mark(ch.get("labels"), "Verified", "V"); !ve.empty())
			d += " " + ve;
		t.detail = d;
		out.push_back(::std::move(t));
	}
	return out;
}

auto parse_jenkins_job(::std::string_view const json_text, ::std::string_view const job,
                       jenkins_config const& c) -> ::std::vector<task> {
	auto const v = tj::value::parse(json_text);
	auto const& lb = v.get("lastBuild");
	task t;
	t.id = "jenkins:" + ::std::string(job);
	t.source = "jenkins";
	t.title = ::std::string(job);
	t.url = jenkins_job_url(c, job);
	if (!lb.is_obj()) {
		t.state = "pending";
		t.detail = "尚无构建";
	} else {
		if (lb.boolean("building")) {
			t.state = "building";
		} else {
			auto r = lb.str("result", "pending");
			for (auto&& s : r)
				if (s >= 'A' && s <= 'Z') s = static_cast<char>(s + 32);
			t.state = r;  // success / failure / unstable / aborted / pending
		}
		t.detail = ::std::format("#{}", static_cast<::std::int64_t>(lb.num("number", 0)));
		t.updated = static_cast<::std::int64_t>(lb.num("timestamp", 0) / 1000);
	}
	return {t};
}

// ---------------------------------------------------------------- fetch

auto fetch_all(app_config const& cfg) -> fetch_output {
	fetch_output out;

	auto const record = [&](::std::string const& source, auto&& fetch_fn) {
		source_status st{.source = source, .last_sync = now_sec()};
		try {
			out.by_source[source] = fetch_fn();
		} catch (::std::exception const& e) {
			st.ok = false;
			st.error = e.what();
		}
		out.statuses.push_back(::std::move(st));
	};

	auto const run_checked = [](::std::string const& cmd, int const timeout_ms)
	    -> ::std::string {
		auto const r = run_capture(cmd, timeout_ms);
		if (r.timed_out) throw app_error("命令超时");
		if (r.spawn_failed) throw app_error("无法启动命令: " + brief(r.err));
		if (r.exit_code != 0)
			throw app_error(::std::format("命令退出码 {}: {}", r.exit_code,
			                              brief(r.err.empty() ? r.out : r.err)));
		return r.out;
	};

	if (cfg.lark.enabled) {
		// --as user pinned: auto-detect silently falls back to bot identity
		// when the user token is mid-refresh, and these APIs reject bot
		record("lark-task", [&] {
			return parse_lark_tasks(run_checked(
			    "lark-cli task +get-my-tasks --complete=false --page-all --as user "
			    "--format json",
			    90000));
		});
		record("lark-approval", [&] {
			return parse_lark_approvals(run_checked(
			    "lark-cli approval tasks query --topic 1 --as user --format json", 90000));
		});
	}

	if (gerrit_enabled(cfg.gerrit)) {
		record("gerrit", [&] {
			::std::vector<task> merged;
			::std::set<::std::string> seen;
			for (auto&& q : cfg.gerrit.queries) {
				auto const cmd = "curl -s -m 30 --user " +
				                 quoted(cfg.gerrit.user + ":" + cfg.gerrit.http_password) +
				                 " " + quoted(gerrit_query_url(cfg.gerrit, q));
				// the same change may match several queries (owner + reviewer)
				for (auto&& t : parse_gerrit_changes(run_checked(cmd, 40000), cfg.gerrit))
					if (seen.insert(t.id).second) merged.push_back(::std::move(t));
			}
			return merged;
		});
	}

	if (jenkins_enabled(cfg.jenkins)) {
		record("jenkins", [&] {
			::std::vector<task> merged;
			for (auto&& job : cfg.jenkins.jobs) {
				::std::string cmd = "curl -s -m 30 ";
				if (!cfg.jenkins.user.empty())
					cmd += "--user " + quoted(cfg.jenkins.user + ":" + cfg.jenkins.token) + " ";
				cmd += quoted(jenkins_api_url(cfg.jenkins, job));
				for (auto&& t : parse_jenkins_job(run_checked(cmd, 40000), job, cfg.jenkins))
					merged.push_back(::std::move(t));
			}
			return merged;
		});
	}

	return out;
}

}  // namespace app
