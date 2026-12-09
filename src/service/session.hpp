#pragma once
// 交互会话状态机（README §4.2 service::Session）。
// 单写者模型：所有公开方法内部加锁；HTTP handler 线程直接调用。
#include "core/config.hpp"
#include "core/rng.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace gacha::service {

struct StateSnapshot {
  int activePool = 0;
  std::string poolId, poolName, limitedChar;
  int n5 = 0, n6 = 0, nLim = 0, poolPulls = 0;
  bool freeTenGranted = false, freeTenUsed = false, nextBonusGranted = false;
  int bonusPullsRemaining = 0;
  bool limitedOwnedEver = false;
  std::vector<std::string> owned;
  int paidPulls = 0; // 本池累计付费普通抽数（成本）
};

struct ActionResponse {
  std::vector<gacha::Outcome> results;
  StateSnapshot state;
  int costThisAction = 0;
};

// API 风格操作结果：code 200 = 成功；400/404/409 = 失败（message 含字段级原因）。
struct OpResult {
  int code = 200;
  std::string message;
  ActionResponse resp;
  bool ok() const { return code == 200; }
};

// 状态导入（README §5.2）：仅包含的字段生效，未提供字段保持当前值。
struct StateImport {
  std::optional<int> n5, n6, nLim, poolPulls, bonusPullsRemaining;
  std::optional<bool> freeTenGranted, freeTenUsed, nextBonusGranted, limitedOwnedEver;
  std::optional<std::vector<std::string>> owned;
};

class Session {
public:
  explicit Session(uint64_t rngSeed = 0xC0FFEEULL); // 0 => 随机种子
  ~Session();

  gacha::CampaignConfig config() const; // 按值返回（线程安全）
  uint64_t rngSeed() const;             // 会话主种子（UI 顶栏展示，FR-6 可复现性）
  // 整体替换配置并重置会话（README §4.5 POST /api/campaign）。调用前需自行完成校验。
  void replaceConfig(gacha::CampaignConfig cfg);

  StateSnapshot snapshot() const;
  std::vector<StateSnapshot> allPoolSnapshots() const; // 全部池（未访问过的是初始状态）
  OpResult pull(int count);              // count ∈ {1,10}，否则 400
  OpResult useFreeTen();                 // 未发放/已使用 => 409
  OpResult switchPool(int toIndex);      // 仅允许 active+1；越界 404，非相邻 409
  OpResult importState(const StateImport& imp); // 非法值 => 400（message 含字段名）

  // 历史日志（导出用）。
  struct LogEntry { int poolIndex = 0; gacha::Outcome o; };
  std::vector<LogEntry> history() const;

private:
  void fillSnapshot(int poolIndex, StateSnapshot& s) const; // 调用方需持锁
  StateSnapshot snapshotLocked() const;
  void logAction(int poolIndex, const std::vector<gacha::Outcome>& results);

  mutable std::mutex m_;
  gacha::CampaignConfig cfg_;
  uint64_t rngSeed_ = 0;
  std::unique_ptr<gacha::Xoshiro256Rng> rng_;
  int activePool_ = 0;
  std::map<int, gacha::PoolState> states_; // 每池归档状态
  std::vector<LogEntry> history_;
};

} // namespace gacha::service
