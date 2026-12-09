#include "service/session.hpp"
#include "core/engine.hpp"
#include <algorithm>
#include <chrono>
#include <memory>

namespace gacha::service {

namespace {

gacha::CampaignConfig defaultCampaign() {
  gacha::CampaignConfig cfg;
  gacha::Pool p;
  p.id = "p0";
  p.name = "池0";
  p.limitedChar = "char_0";
  p.nonLimited = {"std_6_0"};
  cfg.pools.push_back(std::move(p));
  return cfg;
}

int starCost(const gacha::Outcome& o) { return o.source == gacha::Source::NORMAL ? 1 : 0; }

bool inRange(int v, int lo, int hi) { return v >= lo && v <= hi; }

} // namespace

Session::Session(uint64_t rngSeed)
    : cfg_(defaultCampaign()), rngSeed_(rngSeed) {
  if (rngSeed_ == 0) {
    rngSeed_ = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count() * 0x9E3779B97F4A7C15ULL);
  }
  rng_ = std::make_unique<gacha::Xoshiro256Rng>(rngSeed_);
}

Session::~Session() = default;

gacha::CampaignConfig Session::config() const {
  std::lock_guard lk(m_);
  return cfg_;
}

uint64_t Session::rngSeed() const {
  std::lock_guard lk(m_);
  return rngSeed_;
}

void Session::replaceConfig(gacha::CampaignConfig cfg) {
  std::lock_guard lk(m_);
  cfg_ = std::move(cfg);
  activePool_ = 0;
  states_.clear();
  history_.clear();
  rng_ = std::make_unique<gacha::Xoshiro256Rng>(rngSeed_); // 新会话新随机流
}

StateSnapshot Session::snapshot() const {
  std::lock_guard lk(m_);
  return snapshotLocked();
}

void Session::fillSnapshot(int poolIndex, StateSnapshot& s) const {
  s.activePool = poolIndex;
  const auto& pool = cfg_.pools[poolIndex];
  s.poolId = pool.id;
  s.poolName = pool.name;
  s.limitedChar = pool.limitedChar;
  auto it = states_.find(poolIndex);
  if (it != states_.end()) {
    const auto& S = it->second;
    s.n5 = S.n5;
    s.n6 = S.n6;
    s.nLim = S.nLim;
    s.poolPulls = S.poolPulls;
    s.freeTenGranted = S.freeTenGranted;
    s.freeTenUsed = S.freeTenUsed;
    s.nextBonusGranted = S.nextBonusGranted;
    s.bonusPullsRemaining = S.bonusPullsRemaining;
    s.limitedOwnedEver = S.limitedOwnedEver;
    s.owned = S.owned;
    s.paidPulls = S.paidPulls;
  }
}

StateSnapshot Session::snapshotLocked() const {
  StateSnapshot s;
  fillSnapshot(activePool_, s);
  return s;
}

std::vector<StateSnapshot> Session::allPoolSnapshots() const {
  std::lock_guard lk(m_);
  std::vector<StateSnapshot> out;
  for (std::size_t i = 0; i < cfg_.pools.size(); ++i) {
    StateSnapshot s;
    fillSnapshot(static_cast<int>(i), s);
    out.push_back(std::move(s));
  }
  return out;
}

void Session::logAction(int poolIndex, const std::vector<gacha::Outcome>& results) {
  for (const auto& o : results) history_.push_back({poolIndex, o});
}

OpResult Session::pull(int count) {
  std::lock_guard lk(m_);
  if (count != 1 && count != 10) {
    return {400, "count 必须为 1 或 10", {}};
  }
  gacha::Engine eng(cfg_, *rng_);
  const auto& pool = cfg_.pools[activePool_];
  auto& S = states_[activePool_];

  ActionResponse r;
  for (int i = 0; i < count; ++i) {
    const auto o = eng.normalPull(pool, S);
    if (starCost(o)) {
      ++S.paidPulls;
      ++r.costThisAction;
    }
    r.results.push_back(o);
  }
  logAction(activePool_, r.results);
  r.state = snapshotLocked();
  return {200, "", std::move(r)};
}

OpResult Session::useFreeTen() {
  std::lock_guard lk(m_);
  auto& S = states_[activePool_];
  if (!S.freeTenGranted || S.freeTenUsed) {
    return {409, "免费十连当前不可用（未发放或已使用）", {}};
  }
  gacha::Engine eng(cfg_, *rng_);
  const auto& pool = cfg_.pools[activePool_];
  ActionResponse r;
  r.results = eng.freeTen(pool, S); // 内部置 freeTenUsed；不推进计数（core 保证）
  logAction(activePool_, r.results);
  r.state = snapshotLocked();
  return {200, "", std::move(r)};
}

OpResult Session::switchPool(int toIndex) {
  std::lock_guard lk(m_);
  if (toIndex < 0 || toIndex >= static_cast<int>(cfg_.pools.size())) {
    return {404, "卡池索引越界（campaign 共 " + std::to_string(cfg_.pools.size()) + " 池）", {}};
  }
  if (toIndex != activePool_ + 1) {
    return {409, "仅允许切换到下一池（当前 " + std::to_string(activePool_) + "，请求 " + std::to_string(toIndex) + "）", {}};
  }
  const auto& prev = states_[activePool_];
  gacha::PoolState S;
  gacha::Engine::enterPool(S, prev.nextBonusGranted); // R6 bonus 带入新池
  states_[toIndex] = std::move(S);
  activePool_ = toIndex;
  ActionResponse r;
  r.state = snapshotLocked();
  return {200, "", std::move(r)};
}

OpResult Session::importState(const StateImport& imp) {
  std::lock_guard lk(m_);
  auto& S = states_[activePool_];
  const auto& pool = cfg_.pools[activePool_];

  const int n5 = imp.n5 ? *imp.n5 : S.n5;
  const int n6 = imp.n6 ? *imp.n6 : S.n6;
  const int nLim = imp.nLim ? *imp.nLim : S.nLim;
  const int poolPulls = imp.poolPulls ? *imp.poolPulls : S.poolPulls;
  const int bonusRem = imp.bonusPullsRemaining ? *imp.bonusPullsRemaining : S.bonusPullsRemaining;
  const bool limitedOwnedEver = imp.limitedOwnedEver ? *imp.limitedOwnedEver : S.limitedOwnedEver;
  std::vector<std::string> owned = imp.owned ? *imp.owned : S.owned;

  auto bad = [](const char* field, const std::string& why) {
    return OpResult{400, std::string(field) + ": " + why, {}};
  };
  if (!inRange(n5, 0, 9)) return bad("n5", "超出合法范围 [0,9]");
  if (!inRange(n6, 0, 79)) return bad("n6", "超出合法范围 [0,79]");
  if (!inRange(nLim, 0, 120)) return bad("nLim", "超出合法范围 [0,120]");
  if (nLim == 120 && !limitedOwnedEver) return bad("nLim", "=120 时 limitedOwnedEver 必须为 true");
  if (poolPulls < 0) return bad("poolPulls", "不能为负");
  if (poolPulls < std::max({n5, n6, nLim})) return bad("poolPulls", "必须 ≥ max(n5,n6,nLim)");
  if (!inRange(bonusRem, 0, gacha::kBonusSize)) return bad("bonusPullsRemaining", "超出合法范围 [0,10]");
  if (limitedOwnedEver && !std::count(owned.begin(), owned.end(), pool.limitedChar)) {
    return bad("owned", "limitedOwnedEver=true 时 owned 必须包含本池限定角色 " + pool.limitedChar);
  }

  S.n5 = n5;
  S.n6 = n6;
  S.nLim = nLim;
  if (imp.poolPulls) {
    S.poolPulls = poolPulls;
    // 付费抽数按"bonus 优先消耗"不变量重算：paid = poolPulls - 已用 bonus。
    S.paidPulls = std::max(0, poolPulls - (gacha::kBonusSize - bonusRem));
  }
  if (imp.freeTenGranted) S.freeTenGranted = *imp.freeTenGranted;
  if (imp.freeTenUsed) S.freeTenUsed = *imp.freeTenUsed;
  if (imp.nextBonusGranted) S.nextBonusGranted = *imp.nextBonusGranted;
  if (imp.bonusPullsRemaining) S.bonusPullsRemaining = bonusRem;
  if (imp.limitedOwnedEver) S.limitedOwnedEver = limitedOwnedEver;
  if (imp.owned) S.owned = std::move(owned);

  ActionResponse r;
  r.state = snapshotLocked();
  return {200, "", std::move(r)};
}

std::vector<Session::LogEntry> Session::history() const {
  std::lock_guard lk(m_);
  return history_;
}

} // namespace gacha::service
