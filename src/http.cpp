#include "http.hpp"

#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
static void closeSock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
static void closeSock(sock_t s) { close(s); }
#endif

namespace taglens {

static bool sendAll(sock_t c, const char* p, size_t n) {
    while (n > 0) {
        int k = (int)send(c, p, (int)n, 0);
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static const char* statusText(int s) {
    switch (s) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        default: return "Internal Server Error";
    }
}

static std::string urlDecode(const std::string& in) {
    std::string out;
    auto hx = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int a = hx(in[i + 1]), b = hx(in[i + 2]);
            if (a >= 0 && b >= 0) {
                out += char(a * 16 + b);
                i += 2;
                continue;
            }
        }
        out += in[i];
    }
    return out;
}

static void handleConn(sock_t c, const Handler& h) {
    std::string buf;
    char tmp[8192];
    size_t headerEnd = std::string::npos;
    while (buf.size() < 65536) {
        int n = (int)recv(c, tmp, sizeof tmp, 0);
        if (n <= 0) return;
        buf.append(tmp, (size_t)n);
        headerEnd = buf.find("\r\n\r\n");
        if (headerEnd != std::string::npos) break;
    }
    if (headerEnd == std::string::npos) return;

    Request rq;
    size_t lineEnd = buf.find("\r\n");
    {
        std::string line = buf.substr(0, lineEnd);
        size_t sp1 = line.find(' ');
        size_t sp2 = line.rfind(' ');
        if (sp1 == std::string::npos || sp2 == std::string::npos || sp2 <= sp1) return;
        rq.method = line.substr(0, sp1);
        std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
        size_t q = target.find('?');
        rq.path = urlDecode(q == std::string::npos ? target : target.substr(0, q));
    }
    size_t pos = lineEnd + 2;
    while (pos < headerEnd) {
        size_t e = buf.find("\r\n", pos);
        if (e == std::string::npos || e > headerEnd) e = headerEnd;
        std::string hl = buf.substr(pos, e - pos);
        pos = e + 2;
        size_t col = hl.find(':');
        if (col == std::string::npos) continue;
        std::string k = hl.substr(0, col);
        for (char& ch : k)
            if (ch >= 'A' && ch <= 'Z') ch = char(ch + 32);
        size_t vs = col + 1;
        while (vs < hl.size() && hl[vs] == ' ') vs++;
        rq.headers[k] = hl.substr(vs);
    }

    size_t want = 0;
    {
        auto it = rq.headers.find("content-length");
        if (it != rq.headers.end()) want = (size_t)strtoull(it->second.c_str(), nullptr, 10);
        if (want > 16u * 1024 * 1024) return;
    }
    rq.body = buf.substr(headerEnd + 4);
    while (rq.body.size() < want) {
        int n = (int)recv(c, tmp, sizeof tmp, 0);
        if (n <= 0) return;
        rq.body.append(tmp, (size_t)n);
    }
    if (rq.body.size() > want) rq.body.resize(want);

    Response rs;
    try {
        rs = h(rq);
    } catch (...) {
        rs = Response();
        rs.status = 500;
        rs.body = "{\"ok\":false,\"error\":\"internal error\"}";
    }
    std::string head = "HTTP/1.1 " + std::to_string(rs.status) + " " + statusText(rs.status) +
                       "\r\nContent-Type: " + rs.contentType +
                       "\r\nContent-Length: " + std::to_string(rs.body.size()) +
                       "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    sendAll(c, head.data(), head.size());
    sendAll(c, rs.body.data(), rs.body.size());
}

bool serve(int port, const Handler& h, const std::function<void()>& onListening) {
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
#endif
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return false;
#ifdef _WIN32
    // refuse hijack-style rebinding of this port by other sockets
    int excl = 1;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
#else
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof yes);
#endif
    sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (sockaddr*)&addr, sizeof addr) != 0) {
        closeSock(s);
        return false;
    }
    if (listen(s, 16) != 0) {
        closeSock(s);
        return false;
    }
    if (onListening) onListening();
    for (;;) {
        sock_t c = accept(s, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
#ifdef _WIN32
        DWORD tv = 10000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
#else
        timeval tv{10, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
#endif
        handleConn(c, h);
        closeSock(c);
    }
}

}  // namespace taglens
