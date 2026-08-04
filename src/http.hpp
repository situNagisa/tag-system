#pragma once
// Minimal blocking HTTP/1.1 server bound to 127.0.0.1 only. One connection at
// a time; the handler is expected to be fast (local single-user UI).
#include <functional>
#include <map>
#include <string>

namespace taglens {

struct Request {
    std::string method, path, body;
    std::map<std::string, std::string> headers;  // keys lowercased
};

struct Response {
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
};

using Handler = std::function<Response(const Request&)>;

// Blocks forever serving requests; returns false if the port cannot be bound.
// onListening (optional) fires exactly once, after the port is successfully
// bound — print "server is up" banners there, not before calling serve().
bool serve(int port, const Handler& h, const std::function<void()>& onListening = {});

}  // namespace taglens
