#line 2 "c:/Users/JDHC/projects/taglens/src/tasks.cpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <ranges>
#include <set>

namespace app {

namespace {

auto now_sec() noexcept -> ::std::int64_t {
	return ::std::chrono::duration_cast<::std::chrono::seconds>(
	           ::std::chrono::system_clock::now().time_since_epoch())
	    .count();
}

auto trim(::std::string_view const s) -> ::std::string {
	::std::size_t a = 0, b = s.size();
	while (a < b && static_cast<unsigned char>(s[a]) <= ' ') a++;
	while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') b--;
	return ::std::string(s.substr(a, b - a));
}

auto fresh_hex() -> ::std::string {
	static ::std::mt19937_64 rng([] {
		::std::random_device rd;
		return (static_cast<::std::uint64_t>(rd()) << 32) ^ rd();
	}());
	constexpr char hex[] = "0123456789abcdef";
	auto v = rng();
	::std::string id(12, '0');
	for (auto&& ch : id) {
		ch = hex[v & 15];
		v >>= 4;
	}
	return id;
}

}  // namespace

void task_store::upsert_synced(::std::string_view const source,
                               ::std::vector<task> const& fresh) {
	::std::set<::std::string> fresh_ids;
	for (auto&& f : fresh) fresh_ids.insert(f.id);

	for (auto&& f : fresh) {
		if (auto* const ex = find_mut(f.id)) {
			// source-owned fields only; done/hidden/systems are the human's
			ex->title = f.title;
			ex->url = f.url;
			ex->state = f.state;
			ex->detail = f.detail;
			ex->updated = f.updated ? f.updated : now_sec();
			ex->stale = false;
		} else {
			auto t = f;
			t.source = ::std::string(source);
			if (!t.updated) t.updated = now_sec();
			_tasks.push_back(::std::move(t));
		}
	}
	for (auto&& t : _tasks)
		if (t.source == source && !fresh_ids.contains(t.id)) t.stale = true;
}

auto task_store::add_manual(::std::string_view const title, ::std::string_view const url)
    -> task {
	auto const t_title = trim(title);
	if (t_title.empty()) throw app_error("任务标题不能为空");
	task t;
	do t.id = "manual:" + fresh_hex();
	while (find(t.id));
	t.source = "manual";
	t.title = t_title;
	t.url = trim(url);
	t.state = "open";
	t.updated = now_sec();
	_tasks.push_back(t);
	return t;
}

auto task_store::find(::std::string_view const id) const -> task const* {
	auto const it = ::std::ranges::find(_tasks, id, &task::id);
	return it == _tasks.end() ? nullptr : &*it;
}

auto task_store::find_mut(::std::string_view const id) -> task* {
	auto const it = ::std::ranges::find(_tasks, id, &task::id);
	return it == _tasks.end() ? nullptr : &*it;
}

void task_store::set_done(::std::string_view const id, bool const done) {
	auto* const t = find_mut(id);
	if (!t) throw app_error("任务不存在");
	t->done = done;
}

void task_store::set_hidden(::std::string_view const id, bool const hidden) {
	auto* const t = find_mut(id);
	if (!t) throw app_error("任务不存在");
	t->hidden = hidden;
}

void task_store::remove(::std::string_view const id) {
	auto const n = ::std::erase_if(_tasks, [&](auto&& t) { return t.id == id; });
	if (!n) throw app_error("任务不存在");
}

void task_store::link_system(::std::string_view const id, ::std::string_view const system_id) {
	auto* const t = find_mut(id);
	if (!t) throw app_error("任务不存在");
	if (::std::ranges::find(t->systems, system_id) == t->systems.end())
		t->systems.emplace_back(system_id);
}

void task_store::unlink_system(::std::string_view const id,
                               ::std::string_view const system_id) {
	auto* const t = find_mut(id);
	if (!t) throw app_error("任务不存在");
	::std::erase(t->systems, ::std::string(system_id));
}

void task_store::prune_systems(::taglens::store const& s) {
	for (auto&& t : _tasks)
		::std::erase_if(t.systems, [&](auto&& sid) { return !s.find_system(sid); });
}

auto task_store::to_json() const -> tj::value {
	auto v = tj::value::obj();
	v.set("version", 1);
	v.set("tasks", tj::to_value(_tasks));
	return v;
}

auto task_store::from_json(tj::value const& v) -> task_store {
	task_store s;
	s._tasks = tj::from_value<::std::vector<task>>(v.get("tasks"));
	// ids are identity — drop malformed rows instead of resurrecting them
	::std::erase_if(s._tasks, [](auto&& t) { return t.id.empty(); });
	return s;
}

void task_store::save(::std::string const& path) const {
	auto const data = to_json().dump();
	auto const tmp = path + ".tmp";
	{
		::std::ofstream f(tmp, ::std::ios::binary | ::std::ios::trunc);
		if (!f) throw app_error("无法写入: " + tmp);
		f.write(data.data(), static_cast<::std::streamsize>(data.size()));
		if (!f.good()) throw app_error("写入失败: " + tmp);
	}
	::std::remove(path.c_str());
	if (::std::rename(tmp.c_str(), path.c_str()) != 0)
		throw app_error("无法替换数据文件: " + path);
}

auto task_store::load(::std::string const& path) -> task_store {
	::std::ifstream f(path, ::std::ios::binary);
	if (!f) return {};
	::std::string data((::std::istreambuf_iterator<char>(f)),
	                   ::std::istreambuf_iterator<char>());
	return from_json(tj::value::parse(data));
}

}  // namespace app
