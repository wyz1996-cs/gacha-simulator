#pragma once
// 测试用极简 HTTP/1.1 客户端（每请求一条连接；服务端 Connection: close）。
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <string>

namespace gtest_http {

struct Response {
  int status = 0;
  std::string body;
  bool ok = false;
};

inline Response request(const std::string& host, int port, const std::string& method,
                        const std::string& path, const std::string& body = "") {
  Response r;
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return r;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = static_cast<uint16_t>(port);
  ::inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
  // 非阻塞 connect + poll 超时：包被丢弃的环境中避免内核 SYN 重试阻塞 ~2 分钟。
  const int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  bool connected = false;
  const int cr = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  if (cr == 0) {
    connected = true;
  } else if (errno == EINPROGRESS) {
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLOUT;
    if (::poll(&pfd, 1, 1500) > 0 && (pfd.revents & POLLOUT)) {
      int soerr = 0;
      socklen_t sl = sizeof(soerr);
      ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
      connected = soerr == 0;
    }
  }
  fcntl(fd, F_SETFL, flags); // 恢复阻塞模式
  if (!connected) {
    ::close(fd);
    return r;
  }
  timeval tv{10, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) +
                    "\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  bool sendOk = true;
  std::size_t off = 0;
  while (off < req.size()) {
    const ssize_t n = ::send(fd, req.data() + off, req.size() - off, 0);
    if (n <= 0) { sendOk = false; break; }
    off += static_cast<std::size_t>(n);
  }
  if (!sendOk) {
    ::close(fd);
    return r;
  }
  std::string buf;
  char tmp[4096];
  while (true) {
    const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
    if (n <= 0) break;
    buf.append(tmp, static_cast<std::size_t>(n));
  }
  ::close(fd);
  const auto he = buf.find("\r\n\r\n");
  if (he == std::string::npos) return r;
  int code = 0;
  std::sscanf(buf.c_str(), "HTTP/1.1 %d", &code);
  r.status = code;
  r.body = buf.substr(he + 4);
  r.ok = code >= 200 && code < 300;
  return r;
}

} // namespace gtest_http
