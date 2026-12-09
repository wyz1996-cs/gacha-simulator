#pragma once
// 批量模拟与统计（README §3.7 / §4.2 service::Simulator、service::Stats）。
#include <atomic>
#include <cstdint>
#include <vector>
#include "core/config.hpp"

namespace gacha::sim {

enum class Goal { LIMITED, ALL_6STAR, FIRST_6STAR };
// 首次获得限定的来源构成（README §4.2 Stats）。
enum class LimitedSource { NORMAL_NATURAL = 0, NORMAL_FORCED_120 = 1, FREE_TEN = 2 };

struct SimRequest {
  uint64_t trials = 100000;
  Goal goal = Goal::LIMITED;
  int campaignLength = 1; // FIRST_6STAR 诊断目标恒为单池（§3.6 数学干净）
  uint64_t seed = 42;
  int histBins = 0;       // 0 => 自动 20 bin
};

struct Dist {
  double mean = 0.0;
  long min = 0, p50 = 0, p90 = 0, p95 = 0, p99 = 0, max = 0;
};

struct HistBin { int start = 0; int width = 1; long count = 0; };

// 运行控制（M2 后台任务）：进度上报与取消。全部可选，CLI 传 nullptr。
struct RunControl {
  std::atomic<uint64_t>* progress = nullptr; // 每完成一个试验 store(done)
  const std::atomic<bool>* cancel = nullptr; // 置位后尽快结束（部分结果）
};

struct SimResult {
  uint64_t trials = 0;
  Goal goal = Goal::LIMITED;
  int campaignLength = 1;
  Dist normalPulls{}; // 达成目标所需普通抽数（含 bonus，成本 0）
  Dist totalDraws{};  // 全部抽取（普通 + 免费十连）
  Dist cost{};        // 仅付费普通抽（source == NORMAL）
  long limitedSourceCounts[3] = {0, 0, 0}; // 按 LimitedSource 索引
  std::vector<HistBin> histogram;          // normalPullsToGoal 分布
  double elapsedMs = 0.0;
  bool cancelled = false;                  // true 时 trials 为已完成部分
};

// 同步批量模拟（CLI 直接调用；M2 的后台任务将包一层 worker 线程）。
SimResult run(const gacha::CampaignConfig& cfg, const SimRequest& req, const RunControl* ctl = nullptr);

const char* goalName(Goal g);

} // namespace gacha::sim
