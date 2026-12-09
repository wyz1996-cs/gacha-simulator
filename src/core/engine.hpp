#pragma once
// 规则引擎：README §3.2 / §3.3 的逐行实现。无 I/O，完全可单测。
#include "config.hpp"
#include "rng.hpp"
#include <vector>

namespace gacha {

inline constexpr int kFreeTenSize = 10; // R5
inline constexpr int kBonusSize = 10;   // R6

class Engine {
public:
  Engine(const CampaignConfig& cfg, IRng& rng) : cfg_(cfg), rng_(rng) {}

  // 单个普通抽（README §3.2）：推进全部计数；可能携带发放事件。
  Outcome normalPull(const Pool& pool, PoolState& S);

  // 免费十连（README §3.3）：10 次纯基础概率抽取，不推进任何计数。
  std::vector<Outcome> freeTen(const Pool& pool, PoolState& S);

  // 进入卡池：若上池发放了 R6 bonus，则本池前 kBonusSize 个普通抽为 bonus（成本 0）。
  static void enterPool(PoolState& S, bool withBonus) {
    S.bonusPullsRemaining = withBonus ? kBonusSize : 0;
  }

  // trace 模式：记录每个普通抽的决策输入（README §4.4）。
  void setTrace(bool on) { trace_.clear(); traceOn_ = on; }
  const std::vector<Decision>& decisions() const { return trace_; }

private:
  const CampaignConfig& cfg_;
  IRng& rng_;
  bool traceOn_ = false;
  std::vector<Decision> trace_;
};

} // namespace gacha
