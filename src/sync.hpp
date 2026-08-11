#pragma once
// 飞书 import (app layer): shell out to the locally authenticated lark-cli,
// parse its JSON, and hand back POOL ITEM CANDIDATES for the user to pick.
//
// Import is a deliberate, user-driven act — nothing is pulled on a timer and
// nothing lands in the pool without being ticked in the import dialog.
//
// Each candidate carries structured META for its kind so the UI can render a
// real card (due date, event time, sender, ...) instead of a flat text line:
//   lark-task     meta: due ("2026-08-30")
//   lark-approval meta: group, kv
//   lark-event    meta: start/end ("08-06 18:30"), date ("08-06"), organizer
//   lark-chat     meta: desc
//   lark-msg      meta: sender, chat, time ("2026-08-05 15:28"), excerpt
//
// Split by phase so the slow half never holds the store lock:
//   fetch_lark(...)   — subprocess calls, seconds; NO locks, NO mutation
//   item.addmany op   — cheap upsert-by-ext under the server mutex
//
// The parse_* functions are pure (string in, candidates out) and unit-tested
// on canned fixtures; fetch_lark is the only place that spawns processes.
#include <map>
#include <string>
#include <vector>

#include "app_error.hpp"

namespace app {

// A pool item proposal; fields map 1:1 onto taglens::item.
struct lark_candidate {
	::std::string label, ref, kind, note, ext;
	::std::map<::std::string, ::std::string> meta;
};

struct fetch_result {
	bool ok = true;
	::std::string error;
	::std::vector<lark_candidate> candidates;
};

// -- pure parsers (one per lark-cli command output shape) --
auto parse_lark_tasks(::std::string_view json_text) -> ::std::vector<lark_candidate>;
auto parse_lark_approvals(::std::string_view json_text) -> ::std::vector<lark_candidate>;
auto parse_lark_events(::std::string_view json_text) -> ::std::vector<lark_candidate>;
auto parse_lark_chats(::std::string_view json_text) -> ::std::vector<lark_candidate>;
auto parse_lark_messages(::std::string_view json_text) -> ::std::vector<lark_candidate>;

// local date at 00:00 plus `day_offset` days, as ISO 8601 with utc offset,
// e.g. "2026-08-05T00:00:00+08:00" (end_of_day appends 23:59:59 instead)
auto local_iso_day(int day_offset, bool end_of_day) -> ::std::string;

// strip <tag ...> markup, collapse whitespace runs, cap at max_chars
// (UTF-8 aware: never cuts inside a multi-byte sequence)
auto plain_excerpt(::std::string_view s, ::std::size_t max_chars) -> ::std::string;

// -- orchestration (subprocess; call WITHOUT holding the store lock) --
// what: "todo" (我的任务+审批) | "events" (日程, query ignored, days 1..31)
//     | "chats" (会话, query optional) | "msgs" (消息, query required)
auto fetch_lark(::std::string_view what, ::std::string_view query, int days)
    -> fetch_result;

// -- 小飞书面板（v2.7）：按会话实时读消息 + 发消息（全部锁外，不碰 store） --
// 与「导入」的区别：这里是**展示态**数据（发送者名、格式化时间、卡片转文本
// 都由 lark-cli 渲染好），不进池子；用户点「收进池子」时前端再拼 candidate
// 走 item.addmany 的老路（ext 幂等）。
struct chat_msg {
	::std::string id;       // om_...
	::std::string sender;   // 显示名（bot/用户都解析好）
	::std::string stype;    // "user" | "app"
	::std::string mtype;    // text / post / interactive / image / ...
	::std::string time;     // "2026-08-06 16:23"（CLI 已格式化）
	::std::string text;     // 展示文本（卡片已拆壳；保留换行）
	::std::string applink;  // 这条消息的 app link（收进池子当 ref）
};

struct chat_msgs_result {
	bool ok = true;
	::std::string error;   // 防泄密模式等会整体失败，人话给前端
	::std::vector<chat_msg> msgs;   // 新的在前（CLI desc 序）
	::std::string page_token;       // 翻更旧一页用；空=没有更多
	bool has_more = false;
};

// 会话列表（小飞书面板；按活跃降序、含单聊、支持关键词与翻页）
struct chat_entry {
	::std::string id, name, desc, ref;   // ref = chat applink（入池当 ref）
};
struct chats_result {
	bool ok = true;
	::std::string error;
	::std::vector<chat_entry> chats;
	::std::string page_token;
	bool has_more = false;
};

auto parse_chat_messages(::std::string_view json_text) -> chat_msgs_result;
auto fetch_chat_msgs(::std::string_view chat_id, ::std::string_view page_token)
    -> chat_msgs_result;
auto parse_chat_entries(::std::string_view json_text) -> chats_result;
auto fetch_chats(::std::string_view query, ::std::string_view page_token) -> chats_result;

// 消息附件（图片/文件）落盘到 assets/lark/，前端拿相对路径当 <img src>。
// 磁盘缓存：文件已在就直接返回（cached=true），一次网络都不打。
struct resource_result {
	bool ok = true;
	::std::string error;
	::std::string path;    // "assets/lark/<key>[.png]"
	bool cached = false;
};
// assets_dir = 服务的图片目录（跟着 --db 走）；返回的 path 是 URL 形态
// "assets/lark/<name>"，交给 /assets 路由回读。
auto fetch_lark_resource(::std::string_view msg_id, ::std::string_view key,
                         ::std::string_view type, ::std::string_view assets_dir)
    -> resource_result;
// 发纯文本；返回空串=成功，否则人话错误
auto send_chat_msg(::std::string_view chat_id, ::std::string_view text) -> ::std::string;

// -- 飞书文档正文（v2.14）--
// 为什么不靠预览里那个网页：wiki/docx 走浏览器要过**设备可信**那道墙，而
// 预览的 WebView2 profile 是独立 profile，永远是一台"新设备"，于是每次都撞
// 「立即授权」——那道墙是机器级安全策略，不是我们能在页面里绕过去的东西。
// 但同一份正文用**用户身份的 API**（lark-cli docs +fetch）拿是完全合法的：
// 用户本来就有这篇文档的权限。所以正文我们自己取、自己渲染，不再跟墙较劲。
//
// url 里的 #fragment 会被 CLI 当成 block range（只回那一小段），拿全文前必须去掉。
struct doc_result {
	bool ok = true;
	::std::string error;
	::std::string title;      // 从 <title>…</title> 拆出来（正文里就去掉）
	::std::string content;    // markdown
	::std::string doc_id;
};
auto parse_lark_doc(::std::string_view json_text) -> doc_result;
auto fetch_lark_doc(::std::string_view url) -> doc_result;

// -- URL embed probe (for the inspector's iframe preview) --
// Sites that send X-Frame-Options / CSP frame-ancestors cannot be shown in
// an iframe; probing headers first lets the UI show an honest card instead
// of a silent blank frame.
struct probe_result {
	bool ok = true;          // probe itself succeeded (network reachable)
	int status = 0;          // final HTTP status after redirects
	bool embeddable = true;  // no anti-framing headers seen
	::std::string reason;    // 人话 why not embeddable / probe error
};

// pure: parse `curl -D -` output (possibly several redirect header blocks)
auto parse_probe_headers(::std::string_view raw) -> probe_result;
// subprocess: HEAD-ish probe with curl (call WITHOUT the store lock)
auto probe_url(::std::string_view url) -> probe_result;

}  // namespace app
