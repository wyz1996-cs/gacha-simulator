// gacha 入口。M1：--simulate CLI；M2：--serve Web 服务（REST API + 静态文件）。
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include "core/config.hpp"
#include "service/jobs.hpp"
#include "service/sim.hpp"
#include "service/session.hpp"
#include "web/api.hpp"
#include "web/json_io.hpp"
#include "web/server.hpp"

#include <nlohmann/json.hpp>

namespace {

using nlohmann::json;
using gacha::web::HttpResponse;

void usage() {
  std::printf(
      "gacha — 卡池抽卡模拟器\n"
      "用法:\n"
      "  gacha --simulate [选项]                    CLI 批量模拟（M1）\n"
      "      --trials N             试验数（默认 100000）\n"
      "      --goal G               LIMITED | ALL_6STAR | FIRST_6STAR（默认 LIMITED）\n"
      "      --campaign-length K    campaign 卡池数（默认 1）\n"
      "      --seed S               主种子（默认 42）\n"
      "      --hist-bins B          直方图 bin 数，0=自动 20（默认 0）\n"
      "      --pools P              campaign 池数（默认 max(1, campaign-length)）\n"
      "      --non-limited N        每池非限定 6★ roster 大小（默认 1）\n"
      "  gacha --serve [选项]                       Web 服务（M2）\n"
      "      --host H               绑定地址（默认 127.0.0.1）\n"
      "      --port P               端口（默认 8080；0=随机）\n"
      "      --web-root DIR         静态资源目录（默认 ./web）\n"
      "      --session-seed S       交互会话随机种子（默认随机）\n");
}

json distJson(const gacha::sim::Dist& d) {
  return {{"mean", d.mean}, {"min", d.min}, {"p50", d.p50}, {"p90", d.p90},
          {"p95", d.p95}, {"p99", d.p99}, {"max", d.max}};
}

int runSimulate(int argc, char** argv) {
  using gacha::sim::SimRequest;
  SimRequest req;
  int pools = -1, nonLimited = 1;
  try {
    for (int i = 2; i < argc; ++i) {
      if (!std::strcmp(argv[i], "--trials")) req.trials = std::stoull(argv[++i]);
      else if (!std::strcmp(argv[i], "--goal")) {
        const std::string g = argv[++i];
        if (g == "LIMITED") req.goal = gacha::sim::Goal::LIMITED;
        else if (g == "ALL_6STAR") req.goal = gacha::sim::Goal::ALL_6STAR;
        else if (g == "FIRST_6STAR") req.goal = gacha::sim::Goal::FIRST_6STAR;
        else { std::fprintf(stderr, "无效 --goal: %s\n", g.c_str()); return 1; }
      }
      else if (!std::strcmp(argv[i], "--campaign-length")) req.campaignLength = std::stoi(argv[++i]);
      else if (!std::strcmp(argv[i], "--seed")) req.seed = std::stoull(argv[++i]);
      else if (!std::strcmp(argv[i], "--hist-bins")) req.histBins = std::stoi(argv[++i]);
      else if (!std::strcmp(argv[i], "--pools")) pools = std::stoi(argv[++i]);
      else if (!std::strcmp(argv[i], "--non-limited")) nonLimited = std::stoi(argv[++i]);
      else { std::fprintf(stderr, "未知选项: %s\n", argv[i]); usage(); return 1; }
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "参数解析失败: %s\n", e.what());
    return 1;
  }

  gacha::CampaignConfig cfg;
  const int npools = pools > 0 ? pools : std::max(1, req.campaignLength);
  for (int i = 0; i < npools; ++i) {
    gacha::Pool p;
    p.id = "p" + std::to_string(i);
    p.name = "池" + std::to_string(i);
    p.limitedChar = "char_" + std::to_string(i);
    for (int j = 0; j < nonLimited; ++j) p.nonLimited.push_back("std_6_" + std::to_string(j));
    cfg.pools.push_back(std::move(p));
  }

  const auto res = gacha::sim::run(cfg, req);
  json j;
  j["goal"] = gacha::sim::goalName(res.goal);
  j["trials"] = res.trials;
  j["seed"] = req.seed;
  j["campaignLength"] = res.campaignLength;
  j["normalPullsToGoal"] = distJson(res.normalPulls);
  j["totalDrawsToGoal"] = distJson(res.totalDraws);
  j["costToGoal"] = distJson(res.cost);
  const double n = res.trials ? static_cast<double>(res.trials) : 1.0;
  j["firstLimitedSource"] = {
      {"NORMAL_NATURAL", res.limitedSourceCounts[0] / n},
      {"NORMAL_FORCED_120", res.limitedSourceCounts[1] / n},
      {"FREE_TEN", res.limitedSourceCounts[2] / n}};
  json hist = json::array();
  for (const auto& b : res.histogram) hist.push_back({{"binStart", b.start}, {"binWidth", b.width}, {"count", b.count}});
  j["histogram"] = std::move(hist);
  j["elapsedMs"] = res.elapsedMs;
  std::cout << j.dump(2) << "\n";
  return 0;
}

// ---------------- M2：Web 服务 ----------------

int runServe(const std::string& host, int port, const std::string& webRoot, uint64_t sessionSeed) {
  auto session = std::make_unique<gacha::service::Session>(sessionSeed);
  gacha::service::JobManager jobs;
  gacha::web::HttpServer srv;
  gacha::web::registerApiRoutes(srv, *session, jobs);

  if (!srv.start(host, port, webRoot)) {
    std::fprintf(stderr, "绑定 %s:%d 失败\n", host.c_str(), port);
    return 1;
  }
  std::printf("gacha Web 服务已启动: http://%s:%d （Ctrl-C 退出）\n", host.c_str(), srv.port());
  // 阻塞主线程直至 Ctrl-C（M5 可加优雅关闭）。
  volatile bool running = true;
  while (running) {
    std::this_thread::sleep_for(std::chrono::seconds(3600));
  }
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2 || std::strcmp(argv[1], "--help") == 0) {
    usage();
    return argc < 2 ? 1 : 0;
  }
  if (!std::strcmp(argv[1], "--simulate")) return runSimulate(argc, argv);
  if (!std::strcmp(argv[1], "--serve")) {
    std::string host = "127.0.0.1";
    int port = 8080;
    std::string webRoot = "./web";
    uint64_t sessionSeed = 0;
    for (int i = 2; i < argc; ++i) {
      if (!std::strcmp(argv[i], "--host")) host = argv[++i];
      else if (!std::strcmp(argv[i], "--port")) port = std::stoi(argv[++i]);
      else if (!std::strcmp(argv[i], "--web-root")) webRoot = argv[++i];
      else if (!std::strcmp(argv[i], "--session-seed")) sessionSeed = std::stoull(argv[++i]);
      else { std::fprintf(stderr, "未知选项: %s\n", argv[i]); usage(); return 1; }
    }
    return runServe(host, port, webRoot, sessionSeed);
  }
  std::fprintf(stderr, "未知模式: %s\n", argv[1]);
  usage();
  return 1;
}
