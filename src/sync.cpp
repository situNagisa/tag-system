#include "sync.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <system_error>

#include <taglens/taglens.hpp>   // detail::trim（原来是从退役的 tasks.hpp 蹭进来的）

#include "json.hpp"
#include "proc.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace app {

namespace {

// double-quote an argument for `cmd /c`: quotes make &, spaces and | literal.
// Embedded quotes are stripped (they would end the quoted span).
auto qarg(::std::string_view const s) -> ::std::string {
	::std::string out = "\"";
	for (auto&& c : s)
		if (c != '"') out += c;
	out += '"';
	return out;
}

// first ~n bytes of a diagnostic string, single line
auto brief(::std::string_view s, ::std::size_t const n = 200) -> ::std::string {
	::std::string out(s.substr(0, n));
	for (auto&& c : out)
		if (c == '\n' || c == '\r') c = ' ';
	return out;
}

auto check_ok(tj::value const& v) -> void {
	if (!v.boolean("ok", true) && v.get("data").is_null())
		throw app_error("lark-cli 返回失败: " + brief(v.str("error", "未知错误")));
}

auto run_checked(::std::string const& cmd, int const timeout_ms) -> ::std::string {
	auto const r = run_capture(cmd, timeout_ms);
	if (r.timed_out) throw app_error("命令超时");
	if (r.spawn_failed) throw app_error("无法启动命令: " + brief(r.err));
	if (r.exit_code != 0)
		throw app_error(::std::format("命令退出码 {}: {}", r.exit_code,
		                              brief(r.err.empty() ? r.out : r.err)));
	return r.out;
}

// lark-cli 怎么找：先看 PATH，再退到 npm 的全局 bin。
//
// 为什么要这一层：lark-cli 是 `npm i -g` 装的，住在 %APPDATA%\npm，而这个目录
// 只在**用户 PATH**里。用户 PATH 一旦被谁改坏（实测发生过：整条被截成三项，
// %APPDATA%\npm 和 %LOCALAPPDATA%\Microsoft\WindowsApps 一起没了），或者服务
// 是从一个 PATH 不全的环境里起来的（§7 那条"在正常用户环境起壳"就是说这个），
// 所有飞书功能就一起哑掉——而且 cmd 的"不是内部或外部命令"是 GBK 的，
// 传到界面上是一坨乱码，完全看不出发生了什么。
// 解析一次就缓存住；找不到时给一句能照着做的人话。
auto lark_bin() -> ::std::string const& {
	static ::std::string const bin = [] () -> ::std::string {
		// PATH 里有就直接用（走 where，比自己遍历 PATHEXT 靠谱）
		if (auto const w = run_capture("where lark-cli", 8000);
		    !w.spawn_failed && w.exit_code == 0 && !w.out.empty())
			return "lark-cli";
		// 退而求其次：npm 的全局 bin
		::std::error_code ec;
		if (auto const* ad = ::std::getenv("APPDATA"); ad && *ad) {
			auto const p = ::std::string(ad) + "\\npm\\lark-cli.cmd";
			if (::std::filesystem::exists(p, ec)) return "\"" + p + "\"";
		}
		return {};
	}();
	return bin;
}

// 拼一条 lark-cli 命令；找不到 lark-cli 就在这里抛人话，不让 cmd 的乱码冒到界面
auto lark_cmd(::std::string_view const args) -> ::std::string {
	auto const& bin = lark_bin();
	if (bin.empty())
		throw app_error("找不到 lark-cli。它一般装在 %APPDATA%\\npm 下——"
		                "确认已经 npm i -g 装过，且该目录在 PATH 里；"
		                "改完 PATH 要重开 taglens 才生效。");
	return bin + " " + ::std::string(args);
}

// "2026-08-06T18:30:00+08:00" -> "08-06 18:30"; anything shorter passes through
auto short_dt(::std::string_view const iso) -> ::std::string {
	if (iso.size() < 16) return ::std::string(iso);
	return ::std::string(iso.substr(5, 5)) + " " + ::std::string(iso.substr(11, 5));
}

}  // namespace

// ---------------------------------------------------------------- helpers

auto local_iso_day(int const day_offset, bool const end_of_day) -> ::std::string {
	auto const t = ::std::time(nullptr) +
	               static_cast<::std::time_t>(day_offset) * 86400;
	::std::tm lt{};
	localtime_s(&lt, &t);

	TIME_ZONE_INFORMATION tzi{};
	auto const r = GetTimeZoneInformation(&tzi);
	auto bias = tzi.Bias;  // UTC = local + bias (minutes)
	if (r == TIME_ZONE_ID_DAYLIGHT) bias += tzi.DaylightBias;
	else if (r == TIME_ZONE_ID_STANDARD) bias += tzi.StandardBias;
	auto const off = -bias;
	auto const oh = ::std::abs(off) / 60, om = ::std::abs(off) % 60;

	return ::std::format("{:04}-{:02}-{:02}T{}{}{:02}:{:02}", lt.tm_year + 1900,
	                     lt.tm_mon + 1, lt.tm_mday,
	                     end_of_day ? "23:59:59" : "00:00:00", off < 0 ? "-" : "+", oh,
	                     om);
}

auto plain_excerpt(::std::string_view const s, ::std::size_t const max_chars)
    -> ::std::string {
	::std::string out;
	bool in_tag = false, last_space = false;
	for (auto&& c : s) {
		if (c == '<') { in_tag = true; continue; }
		if (c == '>') { in_tag = false; continue; }
		if (in_tag) continue;
		auto const ws = c == ' ' || c == '\t' || c == '\n' || c == '\r';
		if (ws) {
			if (!last_space && !out.empty()) out += ' ';
			last_space = true;
		} else {
			out += c;
			last_space = false;
		}
	}
	while (!out.empty() && out.back() == ' ') out.pop_back();
	if (out.size() > max_chars) {
		auto cut = max_chars;
		// never cut inside a UTF-8 continuation run
		while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) cut--;
		out.resize(cut);
		out += "…";
	}
	return out;
}

// ---------------------------------------------------------------- parsers

auto parse_lark_tasks(::std::string_view const json_text)
    -> ::std::vector<lark_candidate> {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	::std::vector<lark_candidate> out;
	for (auto&& it : v.get("data").get("items").items()) {
		auto const guid = it.str("guid");
		if (guid.empty()) continue;
		lark_candidate c;
		c.label = it.str("summary", "(无标题)");
		c.ref = it.str("url");
		c.kind = "lark-task";
		c.ext = "lark-task:" + guid;
		if (auto const due = it.str("due_at"); due.size() >= 10)
			c.meta["due"] = due.substr(0, 10);
		out.push_back(::std::move(c));
	}
	return out;
}

auto parse_lark_approvals(::std::string_view const json_text)
    -> ::std::vector<lark_candidate> {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	::std::vector<lark_candidate> out;
	for (auto&& it : v.get("data").get("tasks").items()) {
		auto const tid = it.str("task_id");
		if (tid.empty()) continue;
		lark_candidate c;
		c.label = it.str("title");
		if (c.label.empty()) c.label = it.str("definition_name", "(审批)");
		c.ref = it.str("link");
		c.kind = "lark-approval";
		c.ext = "lark-approval:" + tid;
		::std::string kv;
		for (auto&& s : it.get("summaries").items()) {
			if (!kv.empty()) kv += "  ";
			kv += s.str("key") + ":" + s.str("value");
			if (kv.size() > 80) break;
		}
		if (auto const g = it.str("definition_group_name"); !g.empty()) c.meta["group"] = g;
		if (!kv.empty()) c.meta["kv"] = kv;
		out.push_back(::std::move(c));
	}
	return out;
}

auto parse_lark_events(::std::string_view const json_text)
    -> ::std::vector<lark_candidate> {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	::std::vector<lark_candidate> out;
	for (auto&& it : v.get("data").items()) {
		auto const eid = it.str("event_id");
		if (eid.empty()) continue;
		lark_candidate c;
		c.label = it.str("summary", "(无标题日程)");
		c.ref = it.str("app_link");
		c.kind = "lark-event";
		c.ext = "lark-event:" + eid;
		auto const st = it.get("start_time").str("datetime");
		auto const en = it.get("end_time").str("datetime");
		c.meta["start"] = short_dt(st);
		c.meta["end"] = short_dt(en);
		if (st.size() >= 10) c.meta["date"] = st.substr(5, 5);
		if (auto const who = it.get("event_organizer").str("display_name"); !who.empty())
			c.meta["organizer"] = who;
		out.push_back(::std::move(c));
	}
	return out;
}

auto parse_lark_chats(::std::string_view const json_text)
    -> ::std::vector<lark_candidate> {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	::std::vector<lark_candidate> out;
	for (auto&& it : v.get("data").get("chats").items()) {
		auto const cid = it.str("chat_id");
		if (cid.empty()) continue;
		lark_candidate c;
		c.label = it.str("name", "(未命名会话)");
		c.ref = "https://applink.feishu.cn/client/chat/open?openChatId=" + cid;
		c.kind = "lark-chat";
		c.ext = "lark-chat:" + cid;
		if (auto const d = plain_excerpt(it.str("description"), 120); !d.empty())
			c.meta["desc"] = d;
		out.push_back(::std::move(c));
	}
	return out;
}

auto parse_lark_messages(::std::string_view const json_text)
    -> ::std::vector<lark_candidate> {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	::std::vector<lark_candidate> out;
	for (auto&& it : v.get("data").get("messages").items()) {
		auto const mid = it.str("message_id");
		if (mid.empty()) continue;
		lark_candidate c;
		auto const who = it.get("sender").str("name");
		auto const head = plain_excerpt(it.str("content"), 40);
		c.label = who.empty() ? head : who + "：" + head;
		if (c.label.empty()) c.label = "(消息)";
		c.ref = it.str("message_app_link");
		c.kind = "lark-msg";
		c.ext = "lark-msg:" + mid;
		if (!who.empty()) c.meta["sender"] = who;
		if (auto const ch = it.str("chat_name"); !ch.empty()) c.meta["chat"] = ch;
		if (auto const t = it.str("create_time"); !t.empty()) c.meta["time"] = t;
		c.meta["excerpt"] = plain_excerpt(it.str("content"), 240);
		out.push_back(::std::move(c));
	}
	return out;
}

// ---------------------------------------------------------------- url probe

namespace {

auto lower(::std::string s) -> ::std::string {
	for (auto&& c : s)
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
	return s;
}

}  // namespace

auto parse_probe_headers(::std::string_view const raw) -> probe_result {
	probe_result r;
	// -L -D - dumps one header block per hop; judge the FINAL response
	::std::vector<::std::string> lines;
	::std::size_t block_start = 0;
	{
		::std::vector<::std::string> cur;
		::std::size_t i = 0;
		while (i <= raw.size()) {
			auto nl = raw.find('\n', i);
			if (nl == ::std::string_view::npos) nl = raw.size();
			auto line = raw.substr(i, nl - i);
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.remove_suffix(1);
			if (line.empty()) {
				if (!cur.empty()) {
					lines = cur;  // keep the last non-empty block
					cur.clear();
				}
			} else {
				cur.emplace_back(line);
			}
			i = nl + 1;
			if (nl == raw.size()) break;
		}
		if (!cur.empty()) lines = cur;
	}
	(void)block_start;
	if (lines.empty()) {
		r.ok = false;
		r.reason = "没有拿到响应头";
		return r;
	}
	if (auto const& s = lines[0]; s.starts_with("HTTP/")) {
		auto const sp = s.find(' ');
		if (sp != ::std::string::npos) r.status = ::std::atoi(s.c_str() + sp + 1);
	}
	for (auto&& l0 : lines) {
		auto const l = lower(l0);
		if (l.starts_with("x-frame-options:")) {
			auto v = ::taglens::detail::trim(l.substr(16));
			if (v.find("deny") != ::std::string::npos) {
				r.embeddable = false;
				r.reason = "站点声明禁止被内嵌 (X-Frame-Options: DENY)";
			} else if (v.find("sameorigin") != ::std::string::npos) {
				r.embeddable = false;
				r.reason = "站点只允许自己内嵌 (X-Frame-Options: SAMEORIGIN)";
			}
		} else if (l.starts_with("content-security-policy:")) {
			auto const fa = l.find("frame-ancestors");
			if (fa != ::std::string::npos) {
				auto dir = l.substr(fa);
				if (auto const semi = dir.find(';'); semi != ::std::string::npos)
					dir = dir.substr(0, semi);
				if (dir.find('*') == ::std::string::npos &&
				    dir.find("127.0.0.1") == ::std::string::npos) {
					r.embeddable = false;
					r.reason = "站点用 CSP frame-ancestors 限制了内嵌";
				}
			}
		}
	}
	if (r.status >= 400 && r.embeddable) {
		r.embeddable = false;
		r.reason = ::std::format("站点返回 {}（可能需要登录态或已失效）", r.status);
	}
	return r;
}

auto probe_url(::std::string_view const url) -> probe_result {
	probe_result r;
	auto const u = ::taglens::detail::trim(url);
	if (!(u.starts_with("http://") || u.starts_with("https://"))) {
		r.ok = false;
		r.embeddable = false;
		r.reason = "不是 http(s) 链接";
		return r;
	}
	// 飞书 applink 会重定向去拉起客户端，内嵌里只会看到中转页
	if (u.find("applink.feishu.cn") != ::std::string::npos) {
		r.embeddable = false;
		r.reason = "飞书链接会跳转到客户端，用「打开」";
		return r;
	}
	auto const cmd = "curl -s -o nul -D - -L --max-time 6 --user-agent "
	                 "\"Mozilla/5.0 (Windows NT 10.0; Win64; x64)\" " +
	                 qarg(u);
	auto const out = run_capture(cmd, 9000);
	if (out.timed_out || out.spawn_failed || out.out.empty()) {
		r.ok = false;
		r.embeddable = false;
		r.reason = out.timed_out ? "站点响应超时" : "探测失败（网络不可达？）";
		return r;
	}
	return parse_probe_headers(out.out);
}

// ------------------------------------------------- 小飞书面板（读写会话）

namespace {

// 标签名（`<` 之后到第一个空格/斜杠/`>` 之前）小写化，用来判块级
auto tag_name(::std::string_view const tag) -> ::std::string {
	::std::size_t b = 0;
	if (b < tag.size() && tag[b] == '/') ++b;
	::std::string name;
	for (auto i = b; i < tag.size(); ++i) {
		auto const c = tag[i];
		if (c == ' ' || c == '\t' || c == '/' || c == '\n') break;
		name += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
	}
	return name;
}

// 块级标签：剥掉标签本身，但要**留下换行**。飞书的富文本消息正文就是
// `<p>…</p><p>…</p>`（实测「任务指南」那条），一律吃掉不补换行的话整条消息
// 会挤成一行——用户报的「markdown 渲染出错」的真身。
auto is_block_tag(::std::string_view const name) -> bool {
	return name == "p" || name == "br" || name == "div" || name == "li" ||
	       name == "ul" || name == "ol" || name == "tr" || name == "h1" ||
	       name == "h2" || name == "h3" || name == "h4" || name == "blockquote" ||
	       name == "pre" || name == "hr";
}

// HTML 实体解码（只认常见那几个；数字实体只认 ASCII 范围，其余原样留着）
auto decode_entities(::std::string_view const s) -> ::std::string {
	::std::string out;
	out.reserve(s.size());
	for (::std::size_t i = 0; i < s.size();) {
		if (s[i] != '&') {
			out += s[i++];
			continue;
		}
		auto const semi = s.find(';', i + 1);
		if (semi == ::std::string_view::npos || semi - i > 10) {
			out += s[i++];
			continue;
		}
		auto const body = s.substr(i + 1, semi - i - 1);
		if (body == "amp") out += '&';
		else if (body == "lt") out += '<';
		else if (body == "gt") out += '>';
		else if (body == "quot") out += '"';
		else if (body == "apos" || body == "#39") out += '\'';
		else if (body == "nbsp") out += ' ';
		else if (body.size() > 1 && body[0] == '#') {
			auto const digits = body.substr(1);
			int code = 0;
			bool ok = !digits.empty();
			for (auto&& c : digits) {
				if (c < '0' || c > '9') { ok = false; break; }
				code = code * 10 + (c - '0');
				if (code > 0x10FFFF) { ok = false; break; }
			}
			if (ok && code > 0 && code < 128) out += static_cast<char>(code);
			else { out += s[i++]; continue; }
		} else {
			out += s[i++];
			continue;
		}
		i = semi + 1;
	}
	return out;
}

// 卡片消息 CLI 渲染成 <card title="T">正文</card>：拆壳成 【T】\n正文，
// 其余标签剥掉（块级的换成换行），**保留换行**（消息流要逐行看）
auto strip_card_markup(::std::string_view const s) -> ::std::string {
	::std::string out;
	out.reserve(s.size());
	::std::size_t i = 0;
	while (i < s.size()) {
		if (s[i] == '<') {
			auto const end = s.find('>', i);
			if (end == ::std::string_view::npos) break;
			auto const tag = s.substr(i + 1, end - i - 1);
			if (tag.starts_with("card")) {
				if (auto const t0 = tag.find("title=\""); t0 != tag.npos) {
					auto const t1 = tag.find('"', t0 + 7);
					if (t1 != tag.npos) {
						out += "【";
						out += tag.substr(t0 + 7, t1 - t0 - 7);
						out += "】\n";
					}
				}
			} else if (is_block_tag(tag_name(tag))) {
				// 开标签只在「当前行已经有内容」时断行，闭标签一律结束这一行。
				// 这样 <p>A</p><p>B</p> = "A\nB"，而 <p></p> 是有意的空行。
				auto const closing = !tag.empty() && tag.front() == '/';
				auto const selfish = tag_name(tag) == "br" || tag_name(tag) == "hr";
				if (closing || selfish || (!out.empty() && out.back() != '\n')) out += '\n';
			}
			i = end + 1;
			continue;
		}
		out += s[i++];
	}
	out = decode_entities(out);
	// 压掉 3 连以上空行 + 行尾空白
	::std::string clean;
	int nl = 0;
	for (auto&& c : out) {
		if (c == '\r') continue;
		if (c == '\n') {
			if (++nl > 2) continue;
			while (!clean.empty() && clean.back() == ' ') clean.pop_back();
		} else nl = 0;
		clean += c;
	}
	while (!clean.empty() && (clean.back() == '\n' || clean.back() == ' ')) clean.pop_back();
	::std::size_t b = 0;
	while (b < clean.size() && (clean[b] == '\n' || clean[b] == ' ')) ++b;
	return clean.substr(b);
}

// 从 CLI 渲染的图片/文件占位里抠出资源 key：
//   "[Image: img_v3_xxx]" / "![Image](img_v3_xxx)" / "[File: file_v3_xxx]"
// 抠不出来就返回空（调用方退回纯文字占位）。
auto resource_key_of(::std::string_view const s, ::std::string_view const prefix)
    -> ::std::string {
	auto const p = s.find(prefix);
	if (p == ::std::string_view::npos) return {};
	::std::string key;
	for (auto i = p; i < s.size(); ++i) {
		auto const c = s[i];
		auto const okc = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		                 (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
		if (!okc) break;
		key += c;
	}
	return key;
}

}  // namespace

auto parse_chat_messages(::std::string_view const json_text) -> chat_msgs_result {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	chat_msgs_result res;
	auto const data = v.get("data");
	res.has_more = data.boolean("has_more", false);
	if (res.has_more) res.page_token = data.str("page_token");
	for (auto&& it : data.get("messages").items()) {
		if (it.boolean("deleted", false)) continue;
		chat_msg m;
		m.id = it.str("message_id");
		if (m.id.empty()) continue;
		m.mtype = it.str("msg_type");
		m.time = it.str("create_time");
		m.applink = it.str("message_app_link");
		auto const snd = it.get("sender");
		m.sender = snd.str("name");
		if (m.sender.empty()) m.sender = snd.str("id", "?");
		m.stype = snd.str("sender_type");
		auto const raw = it.str("content");
		// 图片/文件要**把 key 留给前端**（前端拿 key 走 lark.resource 拉真图）。
		// v2.10 之前一律压成「[图片]」，key 丢了就永远只能显示占位。
		if (m.mtype == "image") {
			auto const k = resource_key_of(raw, "img_");
			m.text = k.empty() ? "[图片]" : "![图片](" + k + ")";
		} else if (m.mtype == "file") {
			auto const k = resource_key_of(raw, "file_");
			m.text = k.empty() ? "[文件]" : "[文件](" + k + ")";
		} else if (m.mtype == "audio") m.text = "[语音]";
		else if (m.mtype == "media") m.text = "[视频]";
		else if (m.mtype == "sticker") m.text = "[表情]";
		else m.text = strip_card_markup(raw);
		if (m.text.empty()) m.text = "[" + m.mtype + "]";
		res.msgs.push_back(::std::move(m));
	}
	return res;
}

auto fetch_chat_msgs(::std::string_view const chat_id, ::std::string_view const page_token)
    -> chat_msgs_result {
	chat_msgs_result res;
	try {
		auto const cid = ::taglens::detail::trim(chat_id);
		if (cid.empty()) throw app_error("缺少会话 id");
		auto cmd = lark_cmd("im +chat-messages-list --chat-id ") + qarg(cid) +
		           " --page-size 30 --no-reactions --as user --format json";
		auto const tok = ::taglens::detail::trim(page_token);
		if (!tok.empty()) cmd += " --page-token " + qarg(tok);
		res = parse_chat_messages(run_checked(cmd, 60000));
	} catch (::std::exception const& e) {
		res.ok = false;
		res.error = e.what();
	}
	return res;
}

// 消息里的图片/文件 → 落到 assets/lark/<key>[.ext]，返回相对路径。
// 命中即返回（磁盘缓存，不重复打网络）。key 只允许 [A-Za-z0-9_.-]：这是要
// 拼进路径的，必须防穿越。
auto fetch_lark_resource(::std::string_view const msg_id, ::std::string_view const key,
                         ::std::string_view const type,
                         ::std::string_view const assets_dir) -> resource_result {
	resource_result res;
	try {
		auto const mid = ::taglens::detail::trim(msg_id);
		auto const k = ::taglens::detail::trim(key);
		if (mid.empty() || k.empty()) throw app_error("缺少 message id 或 file key");
		for (auto&& c : k) {
			auto const okc = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			                 (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
			if (!okc) throw app_error("file key 含非法字符");
		}
		if (k.find("..") != ::std::string::npos) throw app_error("file key 含非法字符");
		auto const kind = type == "file" ? ::std::string("file") : ::std::string("image");
		auto const ext = kind == "file" ? "" : ".png";   // 图片统一按 png 落盘
		auto const name = k + ext;
		// 落盘目录跟着服务的 assets_dir 走（--db 换目录时 assets 也跟着换），
		// 但回给前端的永远是 URL 路径 assets/lark/<name>（/assets 路由认这个）。
		auto const dir = ::std::string(assets_dir.empty() ? "assets" : assets_dir) + "/lark";
		auto const disk = dir + "/" + name;
		auto const url = "assets/lark/" + name;

		::std::error_code ec;
		if (::std::filesystem::exists(disk, ec)) {   // 缓存命中：一次网络都不打
			res.path = url;
			res.cached = true;
			return res;
		}
		::std::filesystem::create_directories(dir, ec);

		auto const cmd = lark_cmd("im +messages-resources-download --message-id ") +
		                 qarg(mid) + " --file-key " + qarg(k) + " --type " + kind +
		                 " --output " + qarg(disk) + " --as user --format json";
		auto const out = run_checked(cmd, 60000);
		auto const v = tj::value::parse(out);
		check_ok(v);
		if (!::std::filesystem::exists(disk, ec)) throw app_error("下载后没找到文件");
		res.path = url;
	} catch (::std::exception const& e) {
		res.ok = false;
		res.error = e.what();
	}
	return res;
}

auto parse_chat_entries(::std::string_view const json_text) -> chats_result {
	auto const v = tj::value::parse(json_text);
	check_ok(v);
	chats_result res;
	auto const data = v.get("data");
	res.has_more = data.boolean("has_more", false);
	if (res.has_more) res.page_token = data.str("page_token");
	for (auto&& it : data.get("chats").items()) {
		chat_entry c;
		c.id = it.str("chat_id");
		if (c.id.empty()) continue;
		c.name = it.str("name");
		if (c.name.empty()) c.name = "(未命名会话)";
		c.desc = plain_excerpt(it.str("description"), 120);
		c.ref = "https://applink.feishu.cn/client/chat/open?openChatId=" + c.id;
		res.chats.push_back(::std::move(c));
	}
	return res;
}

auto fetch_chats(::std::string_view const query, ::std::string_view const page_token)
    -> chats_result {
	chats_result res;
	try {
		auto const q = ::taglens::detail::trim(query);
		auto const tok = ::taglens::detail::trim(page_token);
		// 无关键词 = 按活跃降序的完整会话列表（含单聊，最像真飞书）；
		// 有关键词 = 服务端搜索（仅群聊，接口限制）
		auto cmd = q.empty()
		    ? lark_cmd("im +chat-list --sort active_time --types group,p2p "
		               "--page-size 40 --as user --format json")
		    : lark_cmd("im +chat-search --query ") + qarg(q) +
		          " --page-size 40 --as user --format json";
		if (!tok.empty()) cmd += " --page-token " + qarg(tok);
		res = parse_chat_entries(run_checked(cmd, 60000));
	} catch (::std::exception const& e) {
		res.ok = false;
		res.error = e.what();
	}
	return res;
}

auto send_chat_msg(::std::string_view const chat_id, ::std::string_view const text)
    -> ::std::string {
	try {
		auto const cid = ::taglens::detail::trim(chat_id);
		auto const t = ::taglens::detail::trim(text);
		if (cid.empty()) throw app_error("缺少会话 id");
		if (t.empty()) throw app_error("消息不能为空");
		// qarg() 会丢掉内嵌双引号（cmd /c 链路的老约束）；% 走 cmd 有被
		// 环境变量展开的理论风险——个人工具先认这个坑，见 HANDOVER
		auto const cmd = lark_cmd("im +messages-send --chat-id ") + qarg(cid) +
		                 " --text " + qarg(t) + " --as user --format json";
		auto const v = tj::value::parse(run_checked(cmd, 30000));
		check_ok(v);
		return "";
	} catch (::std::exception const& e) {
		return e.what();
	}
}

// ---------------------------------------------------------------- 文档正文

auto parse_lark_doc(::std::string_view const json_text) -> doc_result {
	doc_result res;
	auto const v = tj::value::parse(::std::string(json_text));
	check_ok(v);
	auto const& doc = v.get("data").get("document");
	res.doc_id = doc.str("document_id");
	auto body = doc.str("content");
	// CLI 把标题渲染成正文第一行的 <title>…</title>；拆出来单独给前端当标题
	if (body.starts_with("<title>")) {
		if (auto const e = body.find("</title>"); e != body.npos) {
			res.title = body.substr(7, e - 7);
			body = body.substr(e + 8);
		}
	}
	while (!body.empty() && (body.front() == '\n' || body.front() == '\r'))
		body.erase(body.begin());
	res.content = ::std::move(body);
	if (res.content.empty()) {
		res.ok = false;
		res.error = "这篇文档取回来是空的（可能是纯表格/白板，或者没有阅读权限）";
	}
	return res;
}

auto fetch_lark_doc(::std::string_view const url) -> doc_result {
	doc_result res;
	try {
		auto u = ::taglens::detail::trim(url);
		if (u.empty()) throw app_error("缺少文档链接");
		// #fragment 会被 CLI 当 block range（只回那一小段）——要全文就得先剪掉
		if (auto const h = u.find('#'); h != u.npos) u.erase(h);
		auto const cmd = lark_cmd("docs +fetch --doc ") + qarg(u) +
		                 " --as user --doc-format markdown --detail simple --format json";
		res = parse_lark_doc(run_checked(cmd, 120000));
	} catch (::std::exception const& e) {
		res.ok = false;
		res.error = e.what();
	}
	return res;
}

// ---------------------------------------------------------------- fetch

auto fetch_lark(::std::string_view const what, ::std::string_view const query,
                int days) -> fetch_result {
	fetch_result res;
	try {
		// --as user pinned everywhere: auto-detect silently falls back to bot
		// identity when the user token is mid-refresh, and these APIs reject bot
		if (what == "todo") {
			::std::string errors;
			try {
				for (auto&& c : parse_lark_tasks(run_checked(
				         lark_cmd("task +get-my-tasks --complete=false --page-all "
				                  "--as user --format json"),
				         90000)))
					res.candidates.push_back(::std::move(c));
			} catch (::std::exception const& e) {
				errors += ::std::string("任务: ") + e.what();
			}
			try {
				for (auto&& c : parse_lark_approvals(run_checked(
				         lark_cmd("approval tasks query --topic 1 --as user --format json"),
				         90000)))
					res.candidates.push_back(::std::move(c));
			} catch (::std::exception const& e) {
				if (!errors.empty()) errors += "；";
				errors += ::std::string("审批: ") + e.what();
			}
			// partial success is fine; both failing is an error
			if (res.candidates.empty() && !errors.empty()) throw app_error(errors);
			res.error = errors;
		} else if (what == "events") {
			days = days < 1 ? 1 : days > 31 ? 31 : days;
			// format 的格式串必须是编译期常量，所以先拼参数再套 lark_cmd
			auto const cmd = lark_cmd(::std::format(
			    "calendar +agenda --as user --start {} --end {} --format json",
			    qarg(local_iso_day(0, false)), qarg(local_iso_day(days - 1, true))));
			res.candidates = parse_lark_events(run_checked(cmd, 90000));
		} else if (what == "chats") {
			auto const q = ::taglens::detail::trim(query);
			auto const cmd =
			    q.empty()
			        ? lark_cmd("im +chat-list --page-size 50 --as user "
			                   "--format json")
			        : lark_cmd("im +chat-search --query ") + qarg(q) +
			              " --page-size 50 --as user --format json";
			res.candidates = parse_lark_chats(run_checked(cmd, 90000));
		} else if (what == "msgs") {
			auto const q = ::taglens::detail::trim(query);
			if (q.empty()) throw app_error("请输入要搜索的关键词");
			auto const cmd = lark_cmd("im +messages-search --query ") + qarg(q) +
			                 " --page-size 30 --as user --format json";
			res.candidates = parse_lark_messages(run_checked(cmd, 90000));
		} else {
			throw app_error("未知的导入类别: " + ::std::string(what));
		}
	} catch (::std::exception const& e) {
		res.ok = false;
		res.error = e.what();
		res.candidates.clear();
	}
	return res;
}

}  // namespace app
