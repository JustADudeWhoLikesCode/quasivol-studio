// The web server for the app's page: takes requests from this computer only, and checks the
// secret key of each.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "http.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <utility>

namespace qv {

namespace {
#ifdef _WIN32
using Sock = SOCKET;
void closeSocket(intptr_t s) { closesocket(Sock(s)); }
#else
using Sock = int;
void closeSocket(intptr_t s) { ::close(int(s)); }
#endif

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
std::string decode(const std::string& s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      r += char(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else {
      r += s[i] == '+' ? ' ' : s[i];
    }
  }
  return r;
}
bool sendAll(intptr_t s, const char* p, size_t n) {
#ifdef MSG_NOSIGNAL
  constexpr int kFlags = MSG_NOSIGNAL;
#else
  constexpr int kFlags = 0;
#endif
  while (n) {
    const auto k = ::send(Sock(s), p, int(std::min<size_t>(n, 1 << 20)), kFlags);
    if (k <= 0) return false;
    p += k, n -= size_t(k);
  }
  return true;
}
const char* reason(int s) {
  switch (s) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 413: return "Payload Too Large";
  }
  return "Error";
}
}  // namespace

std::string HttpRequest::header(const char* name) const {
  const auto i = headers.find(name);
  return i == headers.end() ? "" : i->second;
}
std::string HttpRequest::param(const char* name) const {
  size_t at = 0;
  while (at < query.size()) {
    size_t end = query.find('&', at);
    if (end == std::string::npos) end = query.size();
    const std::string part = query.substr(at, end - at);
    const size_t eq = part.find('=');
    if (decode(part.substr(0, eq)) == name) return eq == std::string::npos ? "" : decode(part.substr(eq + 1));
    at = end + 1;
  }
  return "";
}

// Opens the port on this computer's own address only.
int HttpServer::listen(int port, std::string& err) {
#ifdef _WIN32
  WSADATA d;
  if (WSAStartup(MAKEWORD(2, 2), &d) != 0) return err = "Windows networking isn't available.", 0;
#endif
  const Sock s = ::socket(AF_INET, SOCK_STREAM, 0);
  if (intptr_t(s) < 0) return err = "Can't open a local connection.", 0;
#ifndef _WIN32
  const int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // never reachable from other computers
  socklen_t n = sizeof a;
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), n) != 0 || ::listen(s, 64) != 0 || ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &n) != 0) {
    closeSocket(intptr_t(s));
    return err = "Port " + std::to_string(port) + " is already in use.", 0;
  }
  listener_ = intptr_t(s);
  return port_ = ntohs(a.sin_port);
}

// One thread for each connection, up to a limit.
void HttpServer::run(Handler h) {
  handler_ = std::move(h);
  for (;;) {
    const Sock s = ::accept(Sock(listener_), nullptr, nullptr);
#ifdef _WIN32
    if (s == INVALID_SOCKET) continue;
    const DWORD wait = 60000;
#else
    if (s < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      continue;
    }
    timeval wait{60, 0};
#endif
    const int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof wait);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&wait), sizeof wait);
    std::thread([this, s] {
      try {
        serve(intptr_t(s));
      } catch (...) {
      }
      closeSocket(intptr_t(s));
    }).detach();
  }
}

// Reads requests until the page closes the connection.
void HttpServer::serve(intptr_t s) {
  std::string in;
  char buf[65536];
  auto more = [&] {
    const auto k = ::recv(Sock(s), buf, sizeof buf, 0);
    if (k <= 0) return false;
    in.append(buf, size_t(k));
    return true;
  };
  for (;;) {
    size_t end;
    while ((end = in.find("\r\n\r\n")) == std::string::npos)
      if (in.size() > 65536 || !more()) return;
    HttpRequest q;
    HttpResponse r;
    const std::string head = in.substr(0, end);
    in.erase(0, end + 4);
    size_t at = head.find("\r\n");
    const std::string first = head.substr(0, at);
    const size_t a = first.find(' '), b = first.rfind(' ');
    if (a == std::string::npos || b <= a) return;
    q.method = first.substr(0, a);
    std::string target = first.substr(a + 1, b - a - 1);
    if (const size_t m = target.find('?'); m != std::string::npos) q.query = target.substr(m + 1), target.resize(m);
    q.path = decode(target);
    while (at != std::string::npos) {
      const size_t from = at + 2;
      at = head.find("\r\n", from);
      const std::string line = head.substr(from, at == std::string::npos ? at : at - from);
      const size_t c = line.find(':');
      if (c == std::string::npos) continue;
      size_t v = c + 1;
      while (v < line.size() && line[v] == ' ') v++;
      q.headers[lower(line.substr(0, c))] = line.substr(v);
    }
    const uint64_t length = std::strtoull(q.header("content-length").c_str(), nullptr, 10);
    bool keep = lower(q.header("connection")) != "close";
    // A web page on the internet can make a browser send requests here under
    // another name; only this computer's own names are answered.
    const std::string port = ":" + std::to_string(port_), host = lower(q.header("host")), origin = lower(q.header("origin"));
    auto own = [&](const std::string& h) { return h == "127.0.0.1" + port || h == "localhost" + port; };
    if (length > kMaxBody || q.headers.count("transfer-encoding")) {
      r.status = 413, keep = false;
    } else if (!own(host) || (!origin.empty() && !own(origin.substr(std::min(origin.size(), size_t(7)))))) {
      r.status = 403, keep = false;
    } else {
      while (in.size() < length)
        if (!more()) return;
      q.body = in.substr(0, size_t(length));
      in.erase(0, size_t(length));
      r = handler_(q);
    }
    std::string out = "HTTP/1.1 " + std::to_string(r.status) + " " + reason(r.status) + "\r\nContent-Type: " + r.type +
                      "\r\nContent-Length: " + std::to_string(r.body.size()) +
                      "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\nConnection: " +
                      (keep ? "keep-alive" : "close") + "\r\n";
    for (const auto& [k, v] : r.headers) out += k + ": " + v + "\r\n";
    out += "\r\n";
    if (r.body.size() < 32768) out += r.body;
    if (!sendAll(s, out.data(), out.size())) return;
    if (r.body.size() >= 32768 && !sendAll(s, r.body.data(), r.body.size())) return;
    if (!keep) return;
  }
}

}  // namespace qv
