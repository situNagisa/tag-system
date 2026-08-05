#include "http.hpp"

#include <cstdlib>
#include <cstring>
#include <format>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

namespace app {

namespace {

auto send_all(SOCKET const c, char const* p, ::std::size_t n) -> bool {
	while (n > 0) {
		auto const k = send(c, p, static_cast<int>(n), 0);
		if (k <= 0) return false;
		p += k;
		n -= static_cast<::std::size_t>(k);
	}
	return true;
}

constexpr auto status_text(int const s) noexcept -> char const* {
	switch (s) {
		case 200: return "OK";
		case 400: return "Bad Request";
		case 404: return "Not Found";
		case 405: return "Method Not Allowed";
		default: return "Internal Server Error";
	}
}

auto url_decode(::std::string_view const in) -> ::std::string {
	constexpr auto hx = [](char const c) -> int {
		if (c >= '0' && c <= '9') return c - '0';
		if (c >= 'a' && c <= 'f') return c - 'a' + 10;
		if (c >= 'A' && c <= 'F') return c - 'A' + 10;
		return -1;
	};
	::std::string out;
	for (::std::size_t i = 0; i < in.size(); i++) {
		if (in[i] == '%' && i + 2 < in.size()) {
			auto const a = hx(in[i + 1]);
			auto const b = hx(in[i + 2]);
			if (a >= 0 && b >= 0) {
				out += static_cast<char>(a * 16 + b);
				i += 2;
				continue;
			}
		}
		out += in[i];
	}
	return out;
}

void handle_conn(SOCKET const c, http_handler const& h) {
	::std::string buf;
	char tmp[8192];
	auto header_end = ::std::string::npos;
	while (buf.size() < 65536) {
		auto const n = recv(c, tmp, sizeof tmp, 0);
		if (n <= 0) return;
		buf.append(tmp, static_cast<::std::size_t>(n));
		header_end = buf.find("\r\n\r\n");
		if (header_end != ::std::string::npos) break;
	}
	if (header_end == ::std::string::npos) return;

	http_request rq;
	auto const line_end = buf.find("\r\n");
	{
		auto const line = buf.substr(0, line_end);
		auto const sp1 = line.find(' ');
		auto const sp2 = line.rfind(' ');
		if (sp1 == ::std::string::npos || sp2 == ::std::string::npos || sp2 <= sp1) return;
		rq.method = line.substr(0, sp1);
		auto const target = line.substr(sp1 + 1, sp2 - sp1 - 1);
		auto const q = target.find('?');
		rq.path = url_decode(q == ::std::string::npos ? target : target.substr(0, q));
	}
	auto pos = line_end + 2;
	while (pos < header_end) {
		auto e = buf.find("\r\n", pos);
		if (e == ::std::string::npos || e > header_end) e = header_end;
		auto const hl = buf.substr(pos, e - pos);
		pos = e + 2;
		auto const col = hl.find(':');
		if (col == ::std::string::npos) continue;
		auto k = hl.substr(0, col);
		for (auto&& ch : k)
			if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
		auto vs = col + 1;
		while (vs < hl.size() && hl[vs] == ' ') vs++;
		rq.headers[k] = hl.substr(vs);
	}

	::std::size_t want = 0;
	if (auto const it = rq.headers.find("content-length"); it != rq.headers.end()) {
		want = static_cast<::std::size_t>(::std::strtoull(it->second.c_str(), nullptr, 10));
		if (want > 16u * 1024 * 1024) return;
	}
	rq.body = buf.substr(header_end + 4);
	while (rq.body.size() < want) {
		auto const n = recv(c, tmp, sizeof tmp, 0);
		if (n <= 0) return;
		rq.body.append(tmp, static_cast<::std::size_t>(n));
	}
	if (rq.body.size() > want) rq.body.resize(want);

	http_response rs;
	try {
		rs = h(rq);
	} catch (...) {
		rs = http_response{.status = 500,
		                   .body = R"({"ok":false,"error":"internal error"})"};
	}
	auto const head = ::std::format(
	    "HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\n"
	    "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
	    rs.status, status_text(rs.status), rs.content_type, rs.body.size());
	send_all(c, head.data(), head.size());
	send_all(c, rs.body.data(), rs.body.size());
}

}  // namespace

auto serve(int const port, http_handler const& h,
           ::std::function<void()> const& on_listening) -> bool {
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
	auto const s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == INVALID_SOCKET) return false;
	// refuse hijack-style rebinding of this port by other sockets
	int const excl = 1;
	setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
	           reinterpret_cast<char const*>(&excl), sizeof excl);
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(static_cast<unsigned short>(port));
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
		closesocket(s);
		return false;
	}
	if (listen(s, 16) != 0) {
		closesocket(s);
		return false;
	}
	if (on_listening) on_listening();
	for (;;) {
		auto const c = accept(s, nullptr, nullptr);
		if (c == INVALID_SOCKET) continue;
		DWORD const tv = 10000;
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char const*>(&tv), sizeof tv);
		// one thread per connection: a slow request (manual tasks.sync runs
		// subprocesses for many seconds) must never make the port unreachable —
		// that reads as "backend down" in the UI. The handler owns its locking.
		::std::thread([c, &h] {
			handle_conn(c, h);
			closesocket(c);
		}).detach();
	}
}

}  // namespace app
