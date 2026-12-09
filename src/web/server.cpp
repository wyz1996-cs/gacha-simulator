#include "web/server.hpp"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace gacha::web {

namespace {

std::string statusText(int s) {
  switch (s) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    default: return "Internal Server Error";
  }
}

std::string contentTypeFor(const std::string& path) {
  const auto dot = path.find_last_of('.');
  if (dot == std::string::npos) return "application/octet-stream";
  const std::string ext = path.substr(dot);
  if (ext == ".html") return "text/html; charset=utf-8";
  if (ext == ".js") return "text/javascript; charset=utf-8";
  if (ext == ".css") return "text/css; charset=utf-8";
  if (ext == ".json") return "application/json; charset=utf-8";
  if (ext == ".svg") return "image/svg+xml";
  return "application/octet-stream";
}

std::vector<std::string> splitPath(const std::string& p) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : p) {
    if (c == '/') {
      if (!cur.empty()) { out.push_back(cur); cur.clear(); }
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

} // namespace

HttpServer::HttpServer() = default;
HttpServer::~HttpServer() { stop(); }

void HttpServer::addRoute(const std::string& method, const std::string& pattern, Handler h) {
  routes_.push_back({method, pattern, std::move(h)});
}

bool HttpServer::start(const std::string& host, int port, const std::string& webRoot) {
  webRoot_ = webRoot;
  listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listenFd_ < 0) return false;
  int opt = 1;
  ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = static_cast<uint16_t>(port);
  if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  }
  if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) return false;
  if (::listen(listenFd_, 64) < 0) return false;
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  if (::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&bound), &len) == 0) {
    port_ = ntohs(bound.sin_port);
  }
  stop_ = false;
  acceptThread_ = std::thread([this] { acceptLoop(); });
  return true;
}

int HttpServer::port() const { return port_; }

void HttpServer::stop() {
  if (stop_) return;
  stop_ = true;
  if (acceptThread_.joinable()) acceptThread_.join(); // poll 周期 ≤200ms，快速退出
  if (listenFd_ >= 0) {
    ::close(listenFd_);
    listenFd_ = -1;
  }
}

void HttpServer::acceptLoop() {
  // 顺序处理连接（本地单用户工具足够）；poll 200ms 周期检查 stop_，
  // 避免"close 正在阻塞 accept 的 fd"这种不可靠唤醒。
  while (true) {
    pollfd pfd{};
    pfd.fd = listenFd_;
    pfd.events = POLLIN;
    const int pr = ::poll(&pfd, 1, 200);
    if (stop_) break;
    if (pr <= 0) continue;
    const int fd = ::accept(listenFd_, nullptr, nullptr);
    if (fd < 0) {
      if (stop_) break;
      continue; // EINTR 等，继续
    }
    handleConnection(fd);
  }
}

bool HttpServer::readRequest(int fd, std::string& out) {
  timeval tv{10, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::string buf;
  char tmp[4096];
  std::size_t headerEnd = std::string::npos;
  while (true) {
    const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
    if (n <= 0) return false;
    buf.append(tmp, static_cast<std::size_t>(n));
    headerEnd = buf.find("\r\n\r\n");
    if (headerEnd != std::string::npos) break;
    if (buf.size() > 65536) return false;
  }
  std::size_t contentLength = 0;
  const std::string headPart = buf.substr(0, headerEnd);
  const auto pos = headPart.find("\r\n");
  // 逐行找 Content-Length（不区分大小写）
  {
    std::size_t from = 0;
    while (from < headPart.size()) {
      const auto e = headPart.find("\r\n", from);
      if (e == std::string::npos) break;
      const std::string line = headPart.substr(from, e - from);
      const auto colon = line.find(':');
      if (colon != std::string::npos && lower(line.substr(0, colon)) == "content-length") {
        try { contentLength = static_cast<std::size_t>(std::stoul(line.substr(colon + 1))); } catch (...) {}
      }
      from = e + 2;
    }
  }
  const std::size_t total = headerEnd + 4 + contentLength;
  while (buf.size() < total) {
    const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
    if (n <= 0) return false;
    buf.append(tmp, static_cast<std::size_t>(n));
  }
  out = buf.substr(0, total);
  return true;
}

bool HttpServer::parseRequest(const std::string& raw, HttpRequest& out) {
  const auto headerEnd = raw.find("\r\n\r\n");
  if (headerEnd == std::string::npos) return false;
  const std::string headPart = raw.substr(0, headerEnd);
  const std::string body = raw.substr(headerEnd + 4);
  const auto lineEnd = headPart.find("\r\n");
  const std::string requestLine = headPart.substr(0, lineEnd);
  // METHOD SP PATH SP HTTP/1.1
  std::size_t a = requestLine.find(' ');
  std::size_t b = requestLine.rfind(' ');
  if (a == std::string::npos || b == std::string::npos || b <= a) return false;
  out.method = requestLine.substr(0, a);
  const std::string target = requestLine.substr(a + 1, b - a - 1);
  const auto q = target.find('?');
  out.path = target.substr(0, q);
  if (q != std::string::npos) {
    std::size_t from = q + 1;
    while (from < target.size()) {
      const auto e = target.find('&', from);
      const std::string kv = target.substr(from, e == std::string::npos ? std::string::npos : e - from);
      const auto eq = kv.find('=');
      if (eq != std::string::npos) out.query[kv.substr(0, eq)] = kv.substr(eq + 1);
      else out.query[kv] = "";
      if (e == std::string::npos) break;
      from = e + 1;
    }
  }
  out.body = body;
  return true;
}

bool HttpServer::writeAll(int fd, const std::string& data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const ssize_t n = ::send(fd, data.data() + off, data.size() - off, 0);
    if (n <= 0) return false;
    off += static_cast<std::size_t>(n);
  }
  return true;
}

void HttpServer::handleConnection(int fd) {
  std::string raw;
  HttpRequest req;
  HttpResponse resp{400, "text/plain; charset=utf-8", "bad request"};
  if (readRequest(fd, raw) && parseRequest(raw, req)) {
    resp = dispatch(req);
  }
  const std::string head = "HTTP/1.1 " + std::to_string(resp.status) + " " + statusText(resp.status) +
                          "\r\nContent-Type: " + resp.contentType +
                          "\r\nContent-Length: " + std::to_string(resp.body.size()) +
                          "\r\nConnection: close\r\n\r\n";
  std::string out = head;
  out += resp.body;
  writeAll(fd, out);
  ::close(fd);
}

HttpResponse HttpServer::dispatch(const HttpRequest& req) {
  if (req.path == "/api" || req.path.rfind("/api/", 0) == 0) {
    for (const auto& r : routes_) {
      if (r.method != req.method) continue;
      const auto ps = splitPath(r.pattern);
      const auto qs = splitPath(req.path);
      if (ps.size() != qs.size()) continue;
      HttpRequest rr = req;
      bool match = true;
      for (std::size_t i = 0; i < ps.size(); ++i) {
        const std::string& a = ps[i];
        const std::string& b = qs[i];
        if (a.size() > 2 && a.front() == '{' && a.back() == '}') {
          if (b.empty()) { match = false; break; }
          rr.params[a.substr(1, a.size() - 2)] = b;
        } else if (a != b) {
          match = false;
          break;
        }
      }
      if (match) return r.handler(rr);
    }
    return {404, "application/json; charset=utf-8", "{\"error\":\"api not found\"}"};
  }
  if (req.method == "GET") return serveStatic(req.path);
  return {405, "text/plain; charset=utf-8", "method not allowed"};
}

HttpResponse HttpServer::serveStatic(const std::string& path) {
  std::string p = path == "/" ? "/index.html" : path;
  if (p.find("..") != std::string::npos || p.front() != '/') {
    return {400, "text/plain", "bad path"};
  }
  const std::string file = webRoot_ + p;
  std::ifstream in(file, std::ios::binary);
  if (!in) return {404, "text/plain; charset=utf-8", "not found"};
  std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return {200, contentTypeFor(p), std::move(body)};
}

} // namespace gacha::web
