#pragma once
// Minimal blocking HTTP/1.1 server bound to 127.0.0.1 only. One connection at
// a time; the handler is expected to be fast (local single-user UI).
#include <functional>
#include <map>
#include <string>

namespace app {

struct http_request {
	::std::string method, path, body;
	::std::map<::std::string, ::std::string> headers;  // keys lowercased
};

struct http_response {
	int status = 200;
	::std::string content_type = "application/json; charset=utf-8";
	::std::string body;
};

using http_handler = ::std::function<http_response(http_request const&)>;

// Blocks forever serving requests; returns false if the port cannot be bound.
// on_listening (optional) fires exactly once, after the port is successfully
// bound — print "server is up" banners there, not before calling serve().
auto serve(int port, http_handler const& h,
           ::std::function<void()> const& on_listening = {}) -> bool;

}  // namespace app
