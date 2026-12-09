// Session 层验收（README §6 S-1…S-5、S-7）。
#include <doctest/doctest.h>
#include "core/config.hpp"
#include "service/session.hpp"

namespace {

using gacha::CampaignConfig;
using gacha::Force;
using gacha::Pool;
using gacha::Source;
using gacha::Star;
using gacha::service::Session;
using gacha::service::StateImport;

CampaignConfig twoPools() {
  CampaignConfig cfg;
  for (int i = 0; i < 2; ++i) {
    Pool p;
    p.id = "p" + std::to_string(i);
    p.name = "池" + std::to_string(i);
    p.limitedChar = "char_" + std::to_string(i);
    p.nonLimited = {"std_6_0"};
    cfg.pools.push_back(std::move(p));
  }
  return cfg;
}

CampaignConfig threePools() {
  CampaignConfig cfg;
  for (int i = 0; i < 3; ++i) {
    Pool p;
    p.id = "p" + std::to_string(i);
    p.name = "池" + std::to_string(i);
    p.limitedChar = "char_" + std::to_string(i);
    p.nonLimited = {"std_6_0"};
    cfg.pools.push_back(std::move(p));
  }
  return cfg;
}

} // namespace

// S-1：十连 → 10 个结果、poolPulls=10、成本 10；非法 count → 400。
TEST_CASE("S1_pull_ten") {
  Session s(123);
  s.replaceConfig(twoPools());
  auto op = s.pull(10);
  REQUIRE(op.ok());
  REQUIRE_EQ(op.resp.results.size(), 10u);
  REQUIRE_EQ(op.resp.state.poolPulls, 10);
  REQUIRE_EQ(op.resp.costThisAction, 10);
  REQUIRE_EQ(op.resp.state.paidPulls, 10);
  REQUIRE_EQ(s.pull(5).code, 400);
}

// S-2：第 30 抽发放免费十连；使用后不推进计数；重复使用 → 409。
TEST_CASE("S2_free_ten_flow") {
  Session s(123);
  s.replaceConfig(twoPools());
  bool grantedAt30 = false;
  for (int k = 0; k < 3; ++k) {
    auto op = s.pull(10);
    REQUIRE(op.ok());
    if (k == 2)
      for (const auto& o : op.resp.results) grantedAt30 = grantedAt30 || o.eventFreeTen;
  }
  REQUIRE(grantedAt30);
  const auto before = s.snapshot();
  auto ft = s.useFreeTen();
  REQUIRE(ft.ok());
  REQUIRE_EQ(ft.resp.results.size(), 10u);
  for (const auto& o : ft.resp.results) REQUIRE_EQ(o.source, Source::FREE_TEN);
  const auto after = s.snapshot();
  REQUIRE_EQ(after.poolPulls, before.poolPulls); // 不推进
  REQUIRE(after.freeTenUsed);
  REQUIRE_EQ(s.useFreeTen().code, 409);
}

// S-3：第 60 抽发放 bonus；切池后前 10 个普通抽为 NEXT_BONUS（成本 0）。
TEST_CASE("S3_bonus_and_switch") {
  Session s(123);
  s.replaceConfig(threePools());
  for (int k = 0; k < 6; ++k) REQUIRE(s.pull(10).ok());
  REQUIRE(s.snapshot().nextBonusGranted);
  REQUIRE_EQ(s.switchPool(2).code, 409); // 非相邻（在范围内）
  auto sw = s.switchPool(1);
  REQUIRE(sw.ok());
  REQUIRE_EQ(sw.resp.state.activePool, 1);
  REQUIRE_EQ(sw.resp.state.bonusPullsRemaining, 10);

  auto p1 = s.pull(10);
  REQUIRE(p1.ok());
  int bonusCount = 0;
  for (const auto& o : p1.resp.results)
    if (o.source == Source::NEXT_BONUS) ++bonusCount;
  REQUIRE_EQ(bonusCount, 10);
  REQUIRE_EQ(p1.resp.costThisAction, 0); // bonus 免费
  auto a = s.pull(1);
  auto b = s.pull(1);
  REQUIRE_EQ(a.resp.results[0].source, Source::NORMAL);
  REQUIRE_EQ(b.resp.results[0].source, Source::NORMAL);
  REQUIRE_EQ(a.resp.costThisAction + b.resp.costThisAction, 2);
  REQUIRE_EQ(s.snapshot().poolPulls, 12);
}

// S-4：导入 nLim=119 → 下一普通抽必为强制限定（LIM_120）。
TEST_CASE("S4_forced_limited_via_import") {
  Session s(99);
  s.replaceConfig(twoPools());
  StateImport imp;
  imp.nLim = 119;
  imp.poolPulls = 119;
  REQUIRE(s.importState(imp).ok());
  auto p = s.pull(1);
  REQUIRE(p.ok());
  REQUIRE_EQ(p.resp.results[0].forced, Force::LIM_120);
  REQUIRE(p.resp.results[0].isLimited);
}

// S-5：导入 n6=79 → 下一普通抽必出 6★（硬保底）。
TEST_CASE("S5_hard6_via_import") {
  Session s(98);
  s.replaceConfig(twoPools());
  StateImport imp;
  imp.n6 = 79;
  imp.poolPulls = 79;
  REQUIRE(s.importState(imp).ok());
  auto p = s.pull(1);
  REQUIRE(p.ok());
  REQUIRE_EQ(p.resp.results[0].star, Star::S6);
}

// S-7：状态导入校验 —— 非法值 400（字段级），合法值生效。
TEST_CASE("S7_import_validation") {
  Session s(7);
  s.replaceConfig(twoPools());
  StateImport bad1;
  bad1.n5 = 12;
  REQUIRE_EQ(s.importState(bad1).code, 400);
  StateImport bad2;
  bad2.poolPulls = 3;
  bad2.n6 = 79; // poolPulls < n6
  REQUIRE_EQ(s.importState(bad2).code, 400);
  StateImport bad3;
  bad3.limitedOwnedEver = true; // owned 不含 char_0
  REQUIRE_EQ(s.importState(bad3).code, 400);
  StateImport ok1;
  ok1.n6 = 79;
  ok1.poolPulls = 79;
  auto op = s.importState(ok1);
  REQUIRE(op.ok());
  REQUIRE_EQ(op.resp.state.n6, 79);
}
