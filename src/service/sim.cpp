#include "service/sim.hpp"
#include "core/engine.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace gacha::sim {

namespace {

struct TrialAcc {
  int normalPulls = 0; // NORMAL + NEXT_BONUS
  int totalDraws = 0;  // normal + 免费十连
  int cost = 0;        // 仅 NORMAL（付费）
  bool firstLimitedSet = false;
  LimitedSource firstLimited = LimitedSource::NORMAL_NATURAL;
};

bool all6starOwned(const gacha::Pool& pool, const gacha::PoolState& S) {
  if (!S.limitedOwnedEver) return false;
  for (const auto& c : pool.nonLimited)
    if (!S.owns(c)) return false;
  return true;
}

void noteFirstLimited(TrialAcc& acc, const gacha::Outcome& o) {
  if (acc.firstLimitedSet || !o.isLimited) return;
  acc.firstLimitedSet = true;
  if (o.source == gacha::Source::FREE_TEN) acc.firstLimited = LimitedSource::FREE_TEN;
  else if (o.forced == gacha::Force::LIM_120) acc.firstLimited = LimitedSource::NORMAL_FORCED_120;
  else acc.firstLimited = LimitedSource::NORMAL_NATURAL;
}

bool goalReached(Goal g, const gacha::Pool& pool, const gacha::PoolState& S, const gacha::Outcome* lastO) {
  switch (g) {
    case Goal::LIMITED: return S.limitedOwnedEver;
    case Goal::ALL_6STAR: return all6starOwned(pool, S);
    case Goal::FIRST_6STAR: return lastO != nullptr && lastO->star == gacha::Star::S6;
  }
  return false;
}

Dist distFrom(std::vector<int> v) {
  Dist d;
  if (v.empty()) return d;
  std::sort(v.begin(), v.end());
  const std::size_t n = v.size();
  long long sum = 0;
  for (int x : v) sum += x;
  d.mean = static_cast<double>(sum) / static_cast<double>(n);
  auto q = [&](double p) -> long { // nearest-rank 分位数
    std::size_t idx = static_cast<std::size_t>(std::ceil(p * static_cast<double>(n))) - 1;
    if (idx > n - 1) idx = n - 1;
    return v[idx];
  };
  d.min = v.front();
  d.max = v.back();
  d.p50 = q(0.50);
  d.p90 = q(0.90);
  d.p95 = q(0.95);
  d.p99 = q(0.99);
  return d;
}

std::vector<HistBin> makeHistogram(const std::vector<int>& v, int requestedBins) {
  std::vector<HistBin> bins;
  if (v.empty()) return bins;
  int mn = *std::min_element(v.begin(), v.end());
  int mx = *std::max_element(v.begin(), v.end());
  const int nbins = requestedBins > 0 ? requestedBins : 20;
  if (mx == mn) {
    bins.push_back({mn, 1, static_cast<long>(v.size())});
    return bins;
  }
  const int width = std::max(1, (mx - mn + 1 + nbins - 1) / nbins);
  const int count = (mx - mn) / width + 1;
  bins.resize(count);
  for (int i = 0; i < count; ++i) {
    bins[i].start = mn + i * width;
    bins[i].width = width;
  }
  for (int x : v) {
    int idx = (x - mn) / width;
    if (idx >= count) idx = count - 1;
    ++bins[idx].count;
  }
  return bins;
}

} // namespace

const char* goalName(Goal g) {
  switch (g) {
    case Goal::LIMITED: return "LIMITED";
    case Goal::ALL_6STAR: return "ALL_6STAR";
    case Goal::FIRST_6STAR: return "FIRST_6STAR";
  }
  return "?";
}

SimResult run(const gacha::CampaignConfig& cfg, const SimRequest& req, const RunControl* ctl) {
  const auto t0 = std::chrono::steady_clock::now();
  SimResult res;
  res.trials = req.trials;
  res.goal = req.goal;
  int K = std::min(req.campaignLength < 1 ? 1 : req.campaignLength, static_cast<int>(cfg.pools.size()));
  if (req.goal == Goal::FIRST_6STAR) K = 1; // 诊断目标：单池（README §3.6）
  res.campaignLength = K;
  if (K < 1 || cfg.pools.empty() || req.trials == 0) return res;

  const bool useFreeTen = req.goal != Goal::FIRST_6STAR; // FIRST_6STAR 不启用免费十连，保持 §3.6 数学干净

  std::vector<int> vNormal(req.trials), vTotal(req.trials), vCost(req.trials);
  long srcCounts[3] = {0, 0, 0};
  uint64_t done = 0;

  for (uint64_t t = 0; t < req.trials; ++t) {
    if (ctl && ctl->cancel && *ctl->cancel) break;
    gacha::Xoshiro256Rng rng(gacha::deriveTrialSeed(req.seed, t));
    gacha::Engine eng(cfg, rng);
    TrialAcc acc;
    bool prevBonus = false;

    for (int pi = 0; pi < K; ++pi) {
      const auto& pool = cfg.pools[pi];
      gacha::PoolState S;
      gacha::Engine::enterPool(S, prevBonus);
      prevBonus = false;

      while (true) {
        const gacha::Outcome o = eng.normalPull(pool, S);
        ++acc.normalPulls;
        ++acc.totalDraws;
        if (o.source == gacha::Source::NORMAL) ++acc.cost;
        noteFirstLimited(acc, o);

        bool poolDone = goalReached(req.goal, pool, S, &o);

        // 批量模拟策略：免费十连发放后立即使用（README §3.7）。
        if (!poolDone && useFreeTen && o.eventFreeTen && !S.freeTenUsed) {
          const auto ft = eng.freeTen(pool, S);
          acc.totalDraws += static_cast<int>(ft.size());
          for (const auto& fo : ft) noteFirstLimited(acc, fo);
          poolDone = goalReached(req.goal, pool, S, nullptr);
        }
        if (poolDone) break; // leavePolicy = on_goal
      }
      prevBonus = S.nextBonusGranted;
    }

    vNormal[t] = acc.normalPulls;
    vTotal[t] = acc.totalDraws;
    vCost[t] = acc.cost;
    if (acc.firstLimitedSet) ++srcCounts[static_cast<int>(acc.firstLimited)];
    if (ctl && ctl->progress) ctl->progress->store(t + 1);
    ++done;
  }

  const bool cancelled = ctl != nullptr && ctl->cancel != nullptr && *ctl->cancel;
  if (cancelled) {
    res.cancelled = true;
    vNormal.resize(done);
    vTotal.resize(done);
    vCost.resize(done);
    res.trials = done;
  }

  res.histogram = makeHistogram(vNormal, req.histBins);
  res.normalPulls = distFrom(std::move(vNormal));
  res.totalDraws = distFrom(std::move(vTotal));
  res.cost = distFrom(std::move(vCost));
  for (int i = 0; i < 3; ++i) res.limitedSourceCounts[i] = srcCounts[i];
  const auto t1 = std::chrono::steady_clock::now();
  res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
  return res;
}

} // namespace gacha::sim
