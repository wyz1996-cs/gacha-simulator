#pragma once
// 极简 HTTP/1.1 服务：每连接一线程、Connection: close，无外部依赖。
// /api/* 走注册路由；其余 GET 从 webRoot 提供静态文件（M3 起为 Web UI）。
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace gacha::web {

struct HttpRequest {
  std::string method;
  std::string path; // 不含 query
  std::map<std::string, std::string> query;
  std::map<std::string, std::string> params; // 路由 {name} 参数
  std::string body;
};

struct HttpResponse {
  int status = 200;
  std::string contentType = "application/json; charset=utf-8";
  std::string body;
};

class HttpServer {
public:
  using Handler = std::function<HttpResponse(const HttpRequest&)>;

  HttpServer();
  ~HttpServer();

  // 注册路由；pattern 支持 {param} 段，如 "/api/jobs/{id}"。
  void addRoute(const std::string& method, const std::string& pattern, Handler h);
  bool start(const std::string& host, int port, const std::string& webRoot);
  int port() const; // start 后为实际绑定端口（port=0 时取系统分配）
  void stop();
  void setWebRoot(const std::string& root) { webRoot_ = root; }

  // 请求分发（不经过 socket）：/api/* 走路由，其余 GET 走静态文件。测试可直接调用。
  HttpResponse dispatch(const HttpRequest& req);

private:
  struct Route { std::string method, pattern; Handler handler; };
  void acceptLoop();
  void handleConnection(int fd);
  HttpResponse serveStatic(const std::string& path);
  static bool readRequest(int fd, std::string& request);
  static bool parseRequest(const std::string& raw, HttpRequest& out);
  static bool writeAll(int fd, const std::string& data);

  std::vector<Route> routes_;
  std::string webRoot_ = ".";
  int listenFd_ = -1;
  int port_ = 0;
  std::thread acceptThread_;
  volatile bool stop_ = false;
};

} // namespace gacha::web
