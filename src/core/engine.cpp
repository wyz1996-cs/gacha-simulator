#include "core/engine.hpp"
#include <algorithm>

namespace gacha {
namespace detail {

inline std::string starPlaceholder(Star s) { return s == Star::S5 ? "std_5" : "std_4"; }

// 非限定 6★ 均匀选择；roster 为空/单元素时不消耗随机数（保持测试模式对齐）。
inline std::string pickNonLimited(const Pool& pool, IRng& rng) {
  if (pool.nonLimited.empty()) return "nonlimited_6";
  if (pool.nonLimited.size() == 1) return pool.nonLimited[0];
  const std::size_t idx = static_cast<std::size_t>(rng.uniform() * pool.nonLimited.size());
  return pool.nonLimited[idx < pool.nonLimited.size() ? idx : pool.nonLimited.size() - 1];
}

} // namespace detail

Outcome Engine::normalPull(const Pool& pool, PoolState& S) {
  const auto& P = cfg_.prob;

  // ---- 推进计数器（README §3.2）----
  ++S.poolPulls;
  ++S.n5;
  ++S.n6;
  const bool incLim = P.limMode == ProbConfig::LimMode::ROLLING || !S.limitedOwnedEver;
  if (incLim) ++S.nLim;

  Outcome o;
  o.seqInPool = S.poolPulls;

  const double r = rng_.uniform();
  // 当前 6★ 概率（软/硬保底）。无条件计算，便于 trace。
  double p6 = P.base6 + std::max(0, S.n6 - P.softStart) * P.softStep;
  if (S.n6 >= P.hardPity) p6 = 1.0;
  p6 = std::min(1.0, p6);

  bool forcedLim120 = false, forcedPity10 = false, hard6 = false;

  if (!S.limitedOwnedEver && S.nLim >= P.limitedPity) {
    // R4 大保底：最高优先级，必为限定 6★。
    o.star = Star::S6;
    o.charId = pool.limitedChar;
    o.isLimited = true;
    o.forced = Force::LIM_120;
    forcedLim120 = true;
  } else if (r < p6) {
    // R3：软/硬保底下的 6★（n6 >= hardPity 时 p6 == 1，即硬保底）。
    o.star = Star::S6;
    hard6 = S.n6 >= P.hardPity;
    if (hard6) o.forced = Force::HARD_6;
  } else if (S.n5 >= P.pity10 || r < p6 + P.base5) {
    // R2：第 pity10 个无 5★+ 普通抽保底"5★及以上"（先掷 6★，未中强制 5★）。
    o.star = Star::S5;
    forcedPity10 = S.n5 >= P.pity10 && r >= p6;
    if (forcedPity10) o.forced = Force::PITY_10;
  } else {
    o.star = Star::S4;
  }

  if (traceOn_) {
    // 在结果驱动重置之前捕获决策现场。
    trace_.push_back({S.poolPulls, S.n5, S.n6, S.nLim, r, p6, forcedLim120, forcedPity10, hard6});
  }

  if (o.star == Star::S6 && !forcedLim120) {
    // R4：每个 6★ 50/50 限定/非限定。
    o.isLimited = rng_.uniform() < P.limitedChance;
    o.charId = o.isLimited ? pool.limitedChar : detail::pickNonLimited(pool, rng_);
  } else if (o.star != Star::S6) {
    o.charId = detail::starPlaceholder(o.star);
  }

  // ---- 结果驱动的计数器重置（对任何来源生效，README §3.4）----
  if (o.star >= Star::S5) S.n5 = 0;
  if (o.star == Star::S6) {
    S.n6 = 0;
    if (o.isLimited) {
      S.limitedOwnedEver = true;
      if (P.limMode == ProbConfig::LimMode::ROLLING) S.nLim = 0;
    }
  }
  if (!S.owns(o.charId)) S.owned.push_back(o.charId);

  // ---- 奖励事件（每池各一次，由 poolPulls 精确达到阈值触发）----
  if (S.poolPulls == cfg_.freeTenAt && !S.freeTenGranted) {
    S.freeTenGranted = true;
    o.eventFreeTen = true;
  }
  if (S.poolPulls == cfg_.nextBonusAt && !S.nextBonusGranted) {
    S.nextBonusGranted = true;
    o.eventNextBonus = true;
  }

  // ---- 来源与 bonus 抵扣 ----
  if (S.bonusPullsRemaining > 0) {
    o.source = Source::NEXT_BONUS;
    --S.bonusPullsRemaining;
  } else {
    o.source = Source::NORMAL;
  }

  return o;
}

std::vector<Outcome> Engine::freeTen(const Pool& pool, PoolState& S) {
  const auto& P = cfg_.prob;
  std::vector<Outcome> out;
  out.reserve(kFreeTenSize);
  for (int i = 1; i <= kFreeTenSize; ++i) {
    Outcome o;
    o.seqInPool = 0;
    o.source = Source::FREE_TEN;

    const double r = rng_.uniform();
    if (r < P.base6) o.star = Star::S6;
    else if (r < P.base6 + P.base5) o.star = Star::S5;
    else o.star = Star::S4;

    if (o.star == Star::S6) {
      o.isLimited = rng_.uniform() < P.limitedChance;
      o.charId = o.isLimited ? pool.limitedChar : detail::pickNonLimited(pool, rng_);
    } else {
      o.charId = detail::starPlaceholder(o.star);
    }

    // A2：默认 RESET_ONLY —— 免费十连不推进计数，但结果可触发规则重置。
    if (cfg_.freeSem == CampaignConfig::FreeSem::RESET_ONLY) {
      if (o.star >= Star::S5) S.n5 = 0;
      if (o.star == Star::S6) {
        S.n6 = 0;
        if (o.isLimited) {
          S.limitedOwnedEver = true;
          if (P.limMode == ProbConfig::LimMode::ROLLING) S.nLim = 0;
        }
      }
    }
    if (!S.owns(o.charId)) S.owned.push_back(o.charId);
    out.push_back(std::move(o));
  }
  S.freeTenUsed = true;
  return out;
}

} // namespace gacha
