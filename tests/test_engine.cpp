// 引擎单元测试：T1–T6、T8、T9（README §7）。
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN // 本 TU 提供 doctest main()
#include <doctest/doctest.h>
#include "core/config.hpp"
#include "core/engine.hpp"
#include "core/rng.hpp"
#include <cmath>

namespace {

gacha::CampaignConfig makeCfg() {
  gacha::CampaignConfig cfg;
  gacha::Pool p;
  p.id = "p0";
  p.name = "P0";
  p.limitedChar = "char_0";
  p.nonLimited = {"std_6_0"}; // 单元素 roster：pick 不消耗随机数（保持模式对齐）
  cfg.pools.push_back(std::move(p));
  return cfg;
}

} // namespace

// T1（R2）：恒 r=0.99 —— 每第 10 个普通抽必为保底 5★，其余为 4★；第 80 抽必出 6★。
TEST_CASE("T1_pity10") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.99});
  gacha::Engine eng(cfg, rng);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  gacha::Engine::enterPool(S, false);
  for (int k = 1; k <= 80; ++k) {
    const auto o = eng.normalPull(pool, S);
    if (k == 80) {
      REQUIRE_EQ(o.star, gacha::Star::S6);
      REQUIRE_EQ(o.forced, gacha::Force::HARD_6);
    } else if (k % 10 == 0) {
      REQUIRE_EQ(o.star, gacha::Star::S5);
      REQUIRE_EQ(o.forced, gacha::Force::PITY_10);
      REQUIRE_EQ(S.n5, 0); // 出后立刻重置
    } else {
      REQUIRE_EQ(o.star, gacha::Star::S4);
      REQUIRE_EQ(o.forced, gacha::Force::NONE);
    }
  }
}

// T2（R3）：软保底概率表 + 硬保底；trace 断言 p6(66)=5.8%、p6(79)=70.8%。
TEST_CASE("T2_soft_hard_pity") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.99});
  gacha::Engine eng(cfg, rng);
  eng.setTrace(true);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  int first6 = -1;
  for (int k = 1; k <= 80; ++k) {
    const auto o = eng.normalPull(pool, S);
    if (o.star == gacha::Star::S6) { first6 = k; break; }
  }
  REQUIRE_EQ(first6, 80); // 恒 r=0.99：前 79 抽 p6 ≤ 70.8% < 99%，第 80 抽 p6=100%
  const auto& d = eng.decisions();
  REQUIRE_EQ(d.size(), 80u);
  REQUIRE((std::abs(d[65].p6 - 0.058) <= 1e-12)); // 第 66 抽（解释 A）
  REQUIRE((std::abs(d[78].p6 - 0.708) <= 1e-12)); // 第 79 抽
  REQUIRE(d[79].hard6);
}

// T3（R4 50/50）：模式 [0.001, 0.4, 0.001, 0.6] —— 每抽必 6★，限定判定交替 0.4/0.6。
TEST_CASE("T3_limited_5050") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.001, 0.4, 0.001, 0.6});
  gacha::Engine eng(cfg, rng);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  int limited = 0;
  for (int k = 1; k <= 100; ++k) {
    const auto o = eng.normalPull(pool, S);
    REQUIRE_EQ(o.star, gacha::Star::S6); // r=0.001 < base6，每次都是 6★
    limited += o.isLimited ? 1 : 0;
  }
  REQUIRE_EQ(limited, 50);
}

// T4（R4 大保底）：恒 r=0.99 —— 第 80 抽自然 6★ 为非限定；第 120 个普通抽必为强制限定。
TEST_CASE("T4_limited_pity_120") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.99});
  gacha::Engine eng(cfg, rng);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  bool limitedBefore120 = false;
  for (int k = 1; k <= 120; ++k) {
    const auto o = eng.normalPull(pool, S);
    if (o.isLimited && k < 120) limitedBefore120 = true;
    if (k == 120) {
      REQUIRE_EQ(o.star, gacha::Star::S6);
      REQUIRE_EQ(o.forced, gacha::Force::LIM_120);
      REQUIRE(o.isLimited);
      REQUIRE_EQ(o.charId, pool.limitedChar);
    }
  }
  CHECK(!limitedBefore120);
}

// T5（R5）：免费十连不推进任何计数；其后 R2 周期仍按普通抽计。
TEST_CASE("T5_free_ten_no_counter_advance") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.99});
  gacha::Engine eng(cfg, rng);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  for (int k = 1; k <= 30; ++k) eng.normalPull(pool, S);
  REQUIRE_EQ(S.poolPulls, 30);
  REQUIRE(S.freeTenGranted);
  const int n5a = S.n5, n6a = S.n6, nLima = S.nLim;

  const auto ft = eng.freeTen(pool, S);
  REQUIRE_EQ(ft.size(), 10u);
  for (const auto& o : ft) {
    REQUIRE_EQ(o.source, gacha::Source::FREE_TEN);
    REQUIRE_EQ(o.star, gacha::Star::S4); // r=0.99 ≥ base6+base5，纯基础概率全 4★
  }
  REQUIRE_EQ(S.poolPulls, 30); // 不推进
  REQUIRE_EQ(S.n5, n5a);
  REQUIRE_EQ(S.n6, n6a);
  REQUIRE_EQ(S.nLim, nLima);
  REQUIRE(S.freeTenUsed);

  // 免费十连后的下一个 R2 周期仍是"10 个普通抽"（第 40 抽保底，而非第 39/41）
  for (int k = 31; k <= 40; ++k) {
    const auto o = eng.normalPull(pool, S);
    if (k == 40) REQUIRE_EQ(o.star, gacha::Star::S5);
    else REQUIRE_EQ(o.star, gacha::Star::S4);
  }
}

// T6（R6）：第 60 抽发放下池 bonus；新池前 10 个普通抽 source=NEXT_BONUS、成本 0。
TEST_CASE("T6_next_pool_bonus") {
  auto cfg = makeCfg();
  gacha::ScriptedRng rng({0.99});
  gacha::Engine eng(cfg, rng);
  const auto& poolA = cfg.pools[0];
  gacha::PoolState SA;
  bool eventAt60 = false;
  for (int k = 1; k <= 60; ++k) {
    const auto o = eng.normalPull(poolA, SA);
    if (k == 60) eventAt60 = o.eventNextBonus;
  }
  REQUIRE(eventAt60);
  REQUIRE(SA.nextBonusGranted);

  gacha::PoolState SB;
  gacha::Engine::enterPool(SB, /*withBonus=*/true);
  REQUIRE_EQ(SB.bonusPullsRemaining, 10);
  int bonusCount = 0;
  for (int k = 1; k <= 12; ++k) {
    const auto o = eng.normalPull(poolA, SB); // 池对象仅读字段，复用无妨
    if (o.source == gacha::Source::NEXT_BONUS) ++bonusCount;
  }
  REQUIRE_EQ(bonusCount, 10);
  REQUIRE_EQ(SB.poolPulls, 12);
  REQUIRE_EQ(SB.bonusPullsRemaining, 0);
}

// T8（不变量 fuzz）：随机种子跑 1e6 普通抽，计数器边界恒成立。
TEST_CASE("T8_invariants_fuzz") {
  auto cfg = makeCfg();
  gacha::Xoshiro256Rng rng(12345ULL);
  gacha::Engine eng(cfg, rng);
  const auto& pool = cfg.pools[0];
  gacha::PoolState S;
  for (int k = 0; k < 1000000; ++k) {
    eng.normalPull(pool, S);
    CHECK(S.n5 <= 9);
    CHECK(S.n6 <= 79);
    // 默认模式：nLim 达到 120 当抽必得限定并冻结，故 nLim==120 仅当已持有限定。
    CHECK(((S.nLim <= 120) && (S.nLim < 120 || S.limitedOwnedEver)));
    CHECK(S.poolPulls == k + 1);
    CHECK((!S.limitedOwnedEver || S.owns(pool.limitedChar)));
  }
}

// T9（可复现）：同种子两次运行，逐抽结果序列完全一致。
TEST_CASE("T9_reproducible") {
  auto cfg = makeCfg();
  const int N = 20000;
  auto runOnce = [&](uint64_t seed) {
    gacha::Xoshiro256Rng rng(seed);
    gacha::Engine eng(cfg, rng);
    const auto& pool = cfg.pools[0];
    gacha::PoolState S;
    std::vector<std::pair<int, int>> seq;
    seq.reserve(N);
    for (int k = 0; k < N; ++k) {
      const auto o = eng.normalPull(pool, S);
      seq.push_back({static_cast<int>(o.star), static_cast<int>(o.forced)});
    }
    return seq;
  };
  const auto a = runOnce(42);
  const auto b = runOnce(42);
  REQUIRE(a == b);
  bool varied = false;
  for (std::size_t i = 1; i < a.size(); ++i)
    if (a[i] != a[0]) { varied = true; break; }
  CHECK(varied); // RNG 确实在变化
}

