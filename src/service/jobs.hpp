#pragma once
// 批量模拟任务管理（README §4.2/§4.3）：单 worker 线程、进度上报、可取消。
#include "service/sim.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

namespace gacha::service {

class JobManager {
public:
  struct View {
    int id = -1;
    std::string status; // queued | running | done | cancelled
    double progress = 0.0;
    nlohmann::json result; // done/cancelled 时有效
  };

  JobManager();
  ~JobManager();

  // 提交任务；队列（含运行中）达到上限时返回 -1（API 层 => 409）。
  int submit(gacha::CampaignConfig cfg, gacha::sim::SimRequest req);
  std::optional<View> get(int id) const;
  bool cancel(int id); // 已完成的任务不可取消

private:
  struct Job {
    int id = -1;
    gacha::CampaignConfig cfg;
    gacha::sim::SimRequest req;
    std::atomic<uint64_t> done{0};
    std::atomic<bool> cancelled{false};
    std::string status = "queued";
    nlohmann::json result;
  };
  void workerLoop();
  View makeView(const Job& j) const;
  static nlohmann::json simResultToJson(const gacha::sim::SimResult& r);

  mutable std::mutex m_;
  std::condition_variable cv_;
  std::thread worker_;
  std::map<int, std::unique_ptr<Job>> jobs_;
  std::deque<int> pending_;
  int nextId_ = 1;
  bool stop_ = false;
  static constexpr int kMaxJobs = 3; // 排队 + 运行中上限
};

} // namespace gacha::service
