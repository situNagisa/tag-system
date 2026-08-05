#pragma once
// JSON for the taglens app layer: a small DOM + parser, and P2996
// reflection-based mapping between JSON and plain aggregates.
//
// The mapping is deliberately tolerant on input (missing or mistyped fields
// fall back to the member's default) — the library's restore() applies the
// real structural validation afterwards.
//
// Build: -std=c++26 -freflection
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <flat_map>
#include <format>
#include <map>
#include <meta>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace tj {

struct json_error : ::std::runtime_error {
	using runtime_error::runtime_error;
};

struct value;
using array = ::std::vector<value>;
using object = ::std::map<::std::string, value>;  // ordered -> stable dumps

struct value {
	::std::variant<::std::nullptr_t, bool, double, ::std::string, array, object> v = nullptr;

	value() = default;
	value(::std::nullptr_t) : v(nullptr) {}
	value(bool const b) : v(b) {}
	value(double const d) : v(d) {}
	value(int const i) : v(static_cast<double>(i)) {}
	value(::std::int64_t const i) : v(static_cast<double>(i)) {}
	value(char const* s) : v(::std::string(s)) {}
	value(::std::string s) : v(::std::move(s)) {}
	value(::std::string_view const s) : v(::std::string(s)) {}
	value(array a) : v(::std::move(a)) {}
	value(object o) : v(::std::move(o)) {}

	static auto obj() -> value { return value(object{}); }
	static auto arr() -> value { return value(array{}); }

	[[nodiscard]] auto is_null() const noexcept -> bool {
		return ::std::holds_alternative<::std::nullptr_t>(v);
	}
	[[nodiscard]] auto is_bool() const noexcept -> bool {
		return ::std::holds_alternative<bool>(v);
	}
	[[nodiscard]] auto is_num() const noexcept -> bool {
		return ::std::holds_alternative<double>(v);
	}
	[[nodiscard]] auto is_str() const noexcept -> bool {
		return ::std::holds_alternative<::std::string>(v);
	}
	[[nodiscard]] auto is_arr() const noexcept -> bool {
		return ::std::holds_alternative<array>(v);
	}
	[[nodiscard]] auto is_obj() const noexcept -> bool {
		return ::std::holds_alternative<object>(v);
	}

	[[nodiscard]] auto as_str() const -> ::std::string const& {
		static ::std::string const empty;
		return is_str() ? ::std::get<::std::string>(v) : empty;
	}
	[[nodiscard]] auto as_num() const noexcept -> double {
		return is_num() ? ::std::get<double>(v) : 0;
	}
	[[nodiscard]] auto as_bool() const noexcept -> bool {
		return is_bool() ? ::std::get<bool>(v) : false;
	}

	// tolerant field access on objects (anything else yields the default)
	[[nodiscard]] auto get(::std::string_view const key) const -> value const& {
		static value const nil;
		if (!is_obj()) return nil;
		auto const& o = ::std::get<object>(v);
		auto const it = o.find(::std::string(key));
		return it == o.end() ? nil : it->second;
	}
	[[nodiscard]] auto str(::std::string_view const key, ::std::string_view const def = {}) const
	    -> ::std::string {
		auto const& f = get(key);
		return f.is_str() ? ::std::get<::std::string>(f.v) : ::std::string(def);
	}
	[[nodiscard]] auto num(::std::string_view const key, double const def = 0) const -> double {
		auto const& f = get(key);
		return f.is_num() ? ::std::get<double>(f.v) : def;
	}
	[[nodiscard]] auto boolean(::std::string_view const key, bool const def = false) const
	    -> bool {
		auto const& f = get(key);
		return f.is_bool() ? ::std::get<bool>(f.v) : def;
	}
	[[nodiscard]] auto items() const -> array const& {
		static array const empty;
		return is_arr() ? ::std::get<array>(v) : empty;
	}
	[[nodiscard]] auto fields() const -> object const& {
		static object const empty;
		return is_obj() ? ::std::get<object>(v) : empty;
	}

	// builders (object/array only; anything else becomes one first)
	auto set(::std::string_view const key, value val) -> value& {
		if (!is_obj()) v = object{};
		::std::get<object>(v)[::std::string(key)] = ::std::move(val);
		return *this;
	}
	auto push(value val) -> value& {
		if (!is_arr()) v = array{};
		::std::get<array>(v).push_back(::std::move(val));
		return *this;
	}

	[[nodiscard]] auto dump() const -> ::std::string {
		::std::string out;
		dump_to(out);
		return out;
	}

	static auto parse(::std::string_view text) -> value;

	void dump_to(::std::string& out) const {
		struct visitor {
			::std::string& out;
			void operator()(::std::nullptr_t) const { out += "null"; }
			void operator()(bool const b) const { out += b ? "true" : "false"; }
			void operator()(double const d) const {
				// integral values (epoch seconds, counts) stay integral in text
				if (d == ::std::floor(d) && ::std::abs(d) < 9.007199254740992e15)
					out += ::std::format("{}", static_cast<::std::int64_t>(d));
				else
					out += ::std::format("{}", d);
			}
			void operator()(::std::string const& s) const {
				out += '"';
				for (auto&& c : s) {
					switch (c) {
						case '"': out += "\\\""; break;
						case '\\': out += "\\\\"; break;
						case '\n': out += "\\n"; break;
						case '\r': out += "\\r"; break;
						case '\t': out += "\\t"; break;
						default:
							if (static_cast<unsigned char>(c) < 0x20)
								out += ::std::format("\\u{:04x}",
								                     static_cast<unsigned char>(c));
							else
								out += c;  // UTF-8 passthrough
					}
				}
				out += '"';
			}
			void operator()(array const& a) const {
				out += '[';
				for (::std::size_t i = 0; i < a.size(); i++) {
					if (i) out += ',';
					a[i].dump_to(out);
				}
				out += ']';
			}
			void operator()(object const& o) const {
				out += '{';
				bool first = true;
				for (auto&& [k, val] : o) {
					if (!first) out += ',';
					first = false;
					visitor{out}(k);
					out += ':';
					val.dump_to(out);
				}
				out += '}';
			}
		};
		::std::visit(visitor{out}, v);
	}
};

// ---------------------------------------------------------------- parser

namespace detail {

struct parser {
	::std::string_view _s;
	::std::size_t _i = 0;

	[[noreturn]] void fail(::std::string_view const why) const {
		throw json_error(::std::format("JSON 解析失败 (偏移 {}): {}", _i, why));
	}

	auto peek() const noexcept -> char { return _i < _s.size() ? _s[_i] : '\0'; }

	void skip_ws() noexcept {
		while (_i < _s.size() &&
		       (_s[_i] == ' ' || _s[_i] == '\t' || _s[_i] == '\n' || _s[_i] == '\r'))
			_i++;
	}

	void expect(char const c) {
		if (peek() != c) fail(::std::format("期待 '{}'", c));
		_i++;
	}

	auto parse_value() -> value {
		skip_ws();
		switch (peek()) {
			case '{': return parse_object();
			case '[': return parse_array();
			case '"': return value(parse_string());
			case 't':
				if (_s.substr(_i, 4) == "true") { _i += 4; return value(true); }
				fail("非法字面量");
			case 'f':
				if (_s.substr(_i, 5) == "false") { _i += 5; return value(false); }
				fail("非法字面量");
			case 'n':
				if (_s.substr(_i, 4) == "null") { _i += 4; return value(nullptr); }
				fail("非法字面量");
			default: return parse_number();
		}
	}

	auto parse_object() -> value {
		expect('{');
		object o;
		skip_ws();
		if (peek() == '}') { _i++; return value(::std::move(o)); }
		for (;;) {
			skip_ws();
			auto key = parse_string();
			skip_ws();
			expect(':');
			o[::std::move(key)] = parse_value();
			skip_ws();
			if (peek() == ',') { _i++; continue; }
			expect('}');
			return value(::std::move(o));
		}
	}

	auto parse_array() -> value {
		expect('[');
		array a;
		skip_ws();
		if (peek() == ']') { _i++; return value(::std::move(a)); }
		for (;;) {
			a.push_back(parse_value());
			skip_ws();
			if (peek() == ',') { _i++; continue; }
			expect(']');
			return value(::std::move(a));
		}
	}

	auto parse_string() -> ::std::string {
		expect('"');
		::std::string out;
		while (_i < _s.size() && _s[_i] != '"') {
			char const c = _s[_i];
			if (c == '\\') {
				if (_i + 1 >= _s.size()) fail("转义序列被截断");
				char const e = _s[_i + 1];
				_i += 2;
				switch (e) {
					case '"': out += '"'; break;
					case '\\': out += '\\'; break;
					case '/': out += '/'; break;
					case 'b': out += '\b'; break;
					case 'f': out += '\f'; break;
					case 'n': out += '\n'; break;
					case 'r': out += '\r'; break;
					case 't': out += '\t'; break;
					case 'u': {
						auto cp = parse_hex4();
						// surrogate pair -> single code point
						if (cp >= 0xd800 && cp <= 0xdbff && _i + 1 < _s.size() &&
						    _s[_i] == '\\' && _s[_i + 1] == 'u') {
							_i += 2;
							auto const lo = parse_hex4();
							if (lo >= 0xdc00 && lo <= 0xdfff)
								cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
							else
								fail("非法的代理对");
						}
						append_utf8(out, cp);
						break;
					}
					default: fail("未知的转义字符");
				}
			} else {
				out += c;
				_i++;
			}
		}
		expect('"');
		return out;
	}

	auto parse_hex4() -> ::std::uint32_t {
		if (_i + 4 > _s.size()) fail("\\u 序列被截断");
		::std::uint32_t v = 0;
		for (int k = 0; k < 4; k++) {
			char const c = _s[_i + static_cast<::std::size_t>(k)];
			v <<= 4;
			if (c >= '0' && c <= '9') v |= static_cast<::std::uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') v |= static_cast<::std::uint32_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') v |= static_cast<::std::uint32_t>(c - 'A' + 10);
			else fail("非法的十六进制");
		}
		_i += 4;
		return v;
	}

	static void append_utf8(::std::string& out, ::std::uint32_t const cp) {
		if (cp < 0x80) {
			out += static_cast<char>(cp);
		} else if (cp < 0x800) {
			out += static_cast<char>(0xc0 | (cp >> 6));
			out += static_cast<char>(0x80 | (cp & 0x3f));
		} else if (cp < 0x10000) {
			out += static_cast<char>(0xe0 | (cp >> 12));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (cp & 0x3f));
		} else {
			out += static_cast<char>(0xf0 | (cp >> 18));
			out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (cp & 0x3f));
		}
	}

	auto parse_number() -> value {
		auto const start = _i;
		if (peek() == '-') _i++;
		while (_i < _s.size() &&
		       ((_s[_i] >= '0' && _s[_i] <= '9') || _s[_i] == '.' || _s[_i] == 'e' ||
		        _s[_i] == 'E' || _s[_i] == '+' || _s[_i] == '-'))
			_i++;
		if (_i == start) fail("期待一个值");
		auto const text = ::std::string(_s.substr(start, _i - start));
		char* end = nullptr;
		auto const d = ::std::strtod(text.c_str(), &end);
		if (end != text.c_str() + text.size()) fail("非法的数字");
		return value(d);
	}
};

}  // namespace detail

inline auto value::parse(::std::string_view const text) -> value {
	detail::parser p{._s = text};
	auto v = p.parse_value();
	p.skip_ws();
	if (p._i != text.size()) throw json_error("JSON 解析失败: 尾部有多余内容");
	return v;
}

// ------------------------------------------------- reflection-based mapping
// to_value / from_value walk aggregate members via P2996; field names come
// from the member identifiers, so struct definitions ARE the schema.

namespace detail {

template <typename T>
consteval auto member_count() -> ::std::size_t {
	return ::std::meta::nonstatic_data_members_of(^^T,
	                                              ::std::meta::access_context::current())
	    .size();
}

template <typename T, ::std::size_t I>
consteval auto member_at() -> ::std::meta::info {
	return ::std::meta::nonstatic_data_members_of(^^T,
	                                              ::std::meta::access_context::current())[I];
}

template <typename E>
consteval auto enumerator_count() -> ::std::size_t {
	return ::std::meta::enumerators_of(^^E).size();
}

template <typename E, ::std::size_t I>
consteval auto enumerator_at() -> ::std::meta::info {
	return ::std::meta::enumerators_of(^^E)[I];
}

template <typename T>
concept boolean_type = ::std::same_as<::std::remove_cvref_t<T>, bool>;

template <typename T>
concept number_type = (::std::integral<::std::remove_cvref_t<T>> ||
                       ::std::floating_point<::std::remove_cvref_t<T>>) &&
                      !boolean_type<T>;

template <typename T>
concept string_type = ::std::same_as<::std::remove_cvref_t<T>, ::std::string>;

template <typename T>
concept enum_type = ::std::is_enum_v<::std::remove_cvref_t<T>>;

template <typename T>
struct is_vector : ::std::false_type {};
template <typename U>
struct is_vector<::std::vector<U>> : ::std::true_type {};
template <typename T>
concept vector_type = is_vector<::std::remove_cvref_t<T>>::value;

template <typename T>
struct is_str_map : ::std::false_type {};
template <typename U>
struct is_str_map<::std::map<::std::string, U>> : ::std::true_type {};
template <typename U>
struct is_str_map<::std::flat_map<::std::string, U>> : ::std::true_type {};
template <typename T>
concept map_type = is_str_map<::std::remove_cvref_t<T>>::value;

template <typename T>
concept aggregate_type = ::std::is_aggregate_v<::std::remove_cvref_t<T>> &&
                         !vector_type<T> && !map_type<T> && !string_type<T>;

// enum <-> string through the enumerator identifiers
template <enum_type E>
auto enum_name(E const e) -> ::std::string {
	::std::string out;
	[&]<::std::size_t... Is>(::std::index_sequence<Is...>) {
		((e == [:enumerator_at<E, Is>():]
		      ? (out = ::std::meta::identifier_of(enumerator_at<E, Is>()), void())
		      : void()),
		 ...);
	}(::std::make_index_sequence<enumerator_count<E>()>{});
	return out;
}

template <enum_type E>
auto enum_from_name(::std::string_view const s) -> E {
	E out{};  // unknown names fall back to the zero enumerator
	[&]<::std::size_t... Is>(::std::index_sequence<Is...>) {
		((s == ::std::meta::identifier_of(enumerator_at<E, Is>())
		      ? (out = [:enumerator_at<E, Is>():], void())
		      : void()),
		 ...);
	}(::std::make_index_sequence<enumerator_count<E>()>{});
	return out;
}

}  // namespace detail

template <typename T>
auto to_value(T const& x) -> value {
	using U = ::std::remove_cvref_t<T>;
	if constexpr (detail::boolean_type<U>) {
		return value(x);
	} else if constexpr (detail::number_type<U>) {
		return value(static_cast<double>(x));
	} else if constexpr (detail::string_type<U>) {
		return value(x);
	} else if constexpr (detail::enum_type<U>) {
		return value(detail::enum_name(x));
	} else if constexpr (detail::vector_type<U>) {
		array a;
		a.reserve(x.size());
		for (auto&& e : x) a.push_back(to_value(e));
		return value(::std::move(a));
	} else if constexpr (detail::map_type<U>) {
		object o;
		for (auto&& [k, e] : x) o[k] = to_value(e);
		return value(::std::move(o));
	} else if constexpr (detail::aggregate_type<U>) {
		auto out = value::obj();
		[&]<::std::size_t... Is>(::std::index_sequence<Is...>) {
			((out.set(::std::meta::identifier_of(detail::member_at<U, Is>()),
			          to_value(x.[:detail::member_at<U, Is>():])),
			  void()),
			 ...);
		}(::std::make_index_sequence<detail::member_count<U>()>{});
		return out;
	} else {
		static_assert(false, "to_value: 不支持的类型");
	}
}

template <typename T>
auto from_value(value const& v) -> T {
	using U = ::std::remove_cvref_t<T>;
	if constexpr (detail::boolean_type<U>) {
		return v.as_bool();
	} else if constexpr (detail::number_type<U>) {
		return static_cast<U>(v.as_num());
	} else if constexpr (detail::string_type<U>) {
		return v.as_str();
	} else if constexpr (detail::enum_type<U>) {
		return detail::enum_from_name<U>(v.as_str());
	} else if constexpr (detail::vector_type<U>) {
		U out;
		for (auto&& e : v.items()) out.push_back(from_value<typename U::value_type>(e));
		return out;
	} else if constexpr (detail::map_type<U>) {
		U out;
		for (auto&& [k, e] : v.fields()) out[k] = from_value<typename U::mapped_type>(e);
		return out;
	} else if constexpr (detail::aggregate_type<U>) {
		U out{};
		[&]<::std::size_t... Is>(::std::index_sequence<Is...>) {
			(([&] {
				 constexpr auto mem = detail::member_at<U, Is>();
				 auto const& f = v.get(::std::meta::identifier_of(mem));
				 if (f.is_null()) return;  // tolerant: keep the member default
				 using M = ::std::remove_cvref_t<decltype(out.[:mem:])>;
				 out.[:mem:] = from_value<M>(f);
			 }()),
			 ...);
		}(::std::make_index_sequence<detail::member_count<U>()>{});
		return out;
	} else {
		static_assert(false, "from_value: 不支持的类型");
	}
}

}  // namespace tj
