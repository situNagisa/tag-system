#pragma once
// tj: minimal JSON for taglens. UTF-8 passes through untouched; \uXXXX escapes
// (including surrogate pairs) are decoded to UTF-8 on parse.
// Note: copying a Value shares Arr/Obj structure (shared_ptr semantics).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace tj {

class Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

class Value {
public:
    enum class T { Null, Bool, Num, Str, Arr, Obj };
    T t = T::Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::shared_ptr<Array> a;
    std::shared_ptr<Object> o;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool v) : t(T::Bool), b(v) {}
    Value(int v) : t(T::Num), n(v) {}
    Value(long long v) : t(T::Num), n(double(v)) {}
    Value(double v) : t(T::Num), n(v) {}
    Value(const char* v) : t(T::Str), s(v) {}
    Value(std::string v) : t(T::Str), s(std::move(v)) {}

    static Value arr() { Value v; v.t = T::Arr; v.a = std::make_shared<Array>(); return v; }
    static Value obj() { Value v; v.t = T::Obj; v.o = std::make_shared<Object>(); return v; }

    bool isNull() const { return t == T::Null; }
    bool isBool() const { return t == T::Bool; }
    bool isNum() const { return t == T::Num; }
    bool isStr() const { return t == T::Str; }
    bool isArr() const { return t == T::Arr && a != nullptr; }
    bool isObj() const { return t == T::Obj && o != nullptr; }

    Value& set(const std::string& k, Value v) {
        if (!isObj()) { t = T::Obj; o = std::make_shared<Object>(); }
        (*o)[k] = std::move(v);
        return *this;
    }
    void push(Value v) {
        if (!isArr()) { t = T::Arr; a = std::make_shared<Array>(); }
        a->push_back(std::move(v));
    }
    const Value& get(const std::string& k) const {
        static const Value nul;
        if (!isObj()) return nul;
        auto it = o->find(k);
        return it == o->end() ? nul : it->second;
    }
    std::string str(const std::string& k, const std::string& d = "") const {
        const Value& v = get(k);
        return v.isStr() ? v.s : d;
    }
    double num(const std::string& k, double d = 0) const {
        const Value& v = get(k);
        return v.isNum() ? v.n : d;
    }
    bool boolean(const std::string& k, bool d = false) const {
        const Value& v = get(k);
        return v.isBool() ? v.b : d;
    }
    const Array& items() const { static const Array e; return isArr() ? *a : e; }
    const Object& fields() const { static const Object e; return isObj() ? *o : e; }

    std::string dump() const {
        std::string out;
        write(out);
        return out;
    }

    static Value parse(const std::string& text) {
        Parser p{text.c_str(), text.c_str() + text.size()};
        p.ws();
        Value v = p.value();
        p.ws();
        if (p.p != p.end) p.fail("trailing data");
        return v;
    }

private:
    struct Parser {
        const char* p;
        const char* end;

        [[noreturn]] void fail(const std::string& m) const {
            throw std::runtime_error("json: " + m);
        }
        void ws() {
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
        }
        char peek() const {
            if (p >= end) throw std::runtime_error("json: unexpected end");
            return *p;
        }
        bool lit(const char* word, size_t len) {
            if (size_t(end - p) < len) return false;
            for (size_t i = 0; i < len; i++)
                if (p[i] != word[i]) return false;
            p += len;
            return true;
        }
        unsigned hex4() {
            if (end - p < 4) fail("bad \\u escape");
            unsigned v = 0;
            for (int i = 0; i < 4; i++) {
                char c = *p++;
                v <<= 4;
                if (c >= '0' && c <= '9') v += unsigned(c - '0');
                else if (c >= 'a' && c <= 'f') v += unsigned(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v += unsigned(c - 'A' + 10);
                else fail("bad \\u escape");
            }
            return v;
        }
        static void utf8(std::string& out, unsigned cp) {
            if (cp < 0x80) {
                out += char(cp);
            } else if (cp < 0x800) {
                out += char(0xC0 | (cp >> 6));
                out += char(0x80 | (cp & 63));
            } else if (cp < 0x10000) {
                out += char(0xE0 | (cp >> 12));
                out += char(0x80 | ((cp >> 6) & 63));
                out += char(0x80 | (cp & 63));
            } else {
                out += char(0xF0 | (cp >> 18));
                out += char(0x80 | ((cp >> 12) & 63));
                out += char(0x80 | ((cp >> 6) & 63));
                out += char(0x80 | (cp & 63));
            }
        }
        std::string strv() {
            if (peek() != '"') fail("expected string");
            ++p;
            std::string out;
            for (;;) {
                if (p >= end) fail("unterminated string");
                unsigned char c = (unsigned char)*p++;
                if (c == '"') break;
                if (c != '\\') {
                    out += char(c);
                    continue;
                }
                if (p >= end) fail("bad escape");
                char e = *p++;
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
                        unsigned cp = hex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (end - p >= 2 && p[0] == '\\' && p[1] == 'u') {
                                p += 2;
                                unsigned lo = hex4();
                                if (lo < 0xDC00 || lo > 0xDFFF) fail("bad surrogate pair");
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                fail("bad surrogate pair");
                            }
                        }
                        utf8(out, cp);
                        break;
                    }
                    default: fail("bad escape");
                }
            }
            return out;
        }
        Value value() {
            switch (peek()) {
                case '{': {
                    ++p;
                    Value v = Value::obj();
                    ws();
                    if (peek() == '}') { ++p; return v; }
                    for (;;) {
                        ws();
                        std::string k = strv();
                        ws();
                        if (peek() != ':') fail("expected ':'");
                        ++p;
                        ws();
                        (*v.o)[k] = value();
                        ws();
                        char c = peek();
                        if (c == ',') { ++p; continue; }
                        if (c == '}') { ++p; return v; }
                        fail("expected ',' or '}'");
                    }
                }
                case '[': {
                    ++p;
                    Value v = Value::arr();
                    ws();
                    if (peek() == ']') { ++p; return v; }
                    for (;;) {
                        ws();
                        v.a->push_back(value());
                        ws();
                        char c = peek();
                        if (c == ',') { ++p; continue; }
                        if (c == ']') { ++p; return v; }
                        fail("expected ',' or ']'");
                    }
                }
                case '"': return Value(strv());
                case 't': if (lit("true", 4)) return Value(true); fail("bad literal");
                case 'f': if (lit("false", 5)) return Value(false); fail("bad literal");
                case 'n': if (lit("null", 4)) return Value(nullptr); fail("bad literal");
                default: {
                    char* e = nullptr;
                    double d = strtod(p, &e);
                    if (e == p) fail("bad value");
                    p = e;
                    return Value(d);
                }
            }
        }
    };

    static void writeStr(std::string& out, const std::string& s) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        snprintf(buf, sizeof buf, "\\u%04x", c);
                        out += buf;
                    } else {
                        out += char(c);
                    }
            }
        }
        out += '"';
    }

    void write(std::string& out) const {
        switch (t) {
            case T::Null: out += "null"; break;
            case T::Bool: out += b ? "true" : "false"; break;
            case T::Num: {
                double v = n;
                if (v != v || v > 1e308 || v < -1e308) v = 0;  // no nan/inf in JSON
                char buf[40];
                long long ll = (long long)v;
                if (double(ll) == v && v > -9.0e15 && v < 9.0e15)
                    snprintf(buf, sizeof buf, "%lld", ll);
                else
                    snprintf(buf, sizeof buf, "%.15g", v);
                out += buf;
                break;
            }
            case T::Str: writeStr(out, s); break;
            case T::Arr: {
                out += '[';
                bool first = true;
                for (const Value& v : items()) {
                    if (!first) out += ',';
                    first = false;
                    v.write(out);
                }
                out += ']';
                break;
            }
            case T::Obj: {
                out += '{';
                bool first = true;
                for (const auto& kv : fields()) {
                    if (!first) out += ',';
                    first = false;
                    writeStr(out, kv.first);
                    out += ':';
                    kv.second.write(out);
                }
                out += '}';
                break;
            }
        }
    }
};

}  // namespace tj
