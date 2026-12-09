// 模拟器统计测试：T7 系列（README §3.6 / §7）。
#include <doctest/doctest.h>
#include "core/config.hpp"
#include "service/sim.hpp"

namespace {

gacha::CampaignConfig makeCfg(int pools) {
  gacha::CampaignConfig cfg;
  for (int i = 0; i < pools; ++i) {
    gacha::Pool p;
    p.id = "p" + std::to_string(i);
    p.name = "P" + std::to_string(i);
    p.limitedChar = "char_" + std::to_string(i);
    p.nonLimited = {"std_6_0"};
    cfg.pools.push_back(std::move(p));
  }
  return cfg;
}

} // namespace

// T7（§3.6 回归基准）：E[首个 6★] ≈ 53.9，验收带 [53, 55]；硬保底 ⇒ max ≤ 80。
TEST_CASE("T7_first6star_regression") {
  auto cfg = makeCfg(1);
  gacha::sim::SimRequest req;
  req.trials = 200000;
  req.goal = gacha::sim::Goal::FIRST_6STAR;
  req.seed = 42;
  const auto res = gacha::sim::run(cfg, req);
  CHECK(res.normalPulls.mean >= 53.0);
  CHECK(res.normalPulls.mean <= 55.0);
  REQUIRE(res.normalPulls.max <= 80);
  REQUIRE(res.normalPulls.min >= 1);
}

// T7b（LIMITED 目标）：大保底封顶 max ≤ 120；分位数单调；直方图计数和 = trials；
// 来源构成中 FREE_TEN / FORCED_120 均非零。
TEST_CASE("T7b_limited_goal_sanity") {
  auto cfg = makeCfg(1);
  gacha::sim::SimRequest req;
  req.trials = 20000;
  req.goal = gacha::sim::Goal::LIMITED;
  req.seed = 7;
  const auto res = gacha::sim::run(cfg, req);

  REQUIRE(res.normalPulls.max <= 120); // R4 大保底封顶
  CHECK(res.normalPulls.mean >= 70.0);
  CHECK(res.normalPulls.mean <= 125.0);
  const auto& d = res.normalPulls;
  CHECK(((d.min <= d.p50) && (d.p50 <= d.p90) && (d.p90 <= d.p95) && (d.p95 <= d.p99) && (d.p99 <= d.max)));

  REQUIRE(res.limitedSourceCounts[static_cast<int>(gacha::sim::LimitedSource::FREE_TEN)] > 0);
  REQUIRE(res.limitedSourceCounts[static_cast<int>(gacha::sim::LimitedSource::NORMAL_FORCED_120)] > 0);

  long histSum = 0;
  for (const auto& b : res.histogram) histSum += b.count;
  REQUIRE_EQ(histSum, static_cast<long>(res.trials));
}

// T7c（campaign）：K=2 时总普通抽 max ≤ 2×120；R6 bonus 使 cost < normalPulls 的试验存在。
TEST_CASE("T7c_campaign_two_pools") {
  auto cfg = makeCfg(2);
  gacha::sim::SimRequest req;
  req.trials = 5000;
  req.goal = gacha::sim::Goal::LIMITED;
  req.campaignLength = 2;
  req.seed = 3;
  const auto res = gacha::sim::run(cfg, req);
  REQUIRE(res.normalPulls.max <= 240);
  CHECK(((res.cost.max < res.normalPulls.max) || (res.cost.mean < res.normalPulls.mean))); // bonus 降低成本
}
