#pragma once
// Gacha 核心数据模型（README §3.1 / §4.2）。
#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

namespace gacha {

enum class Star { S4, S5, S6 };
enum class Source { NORMAL, FREE_TEN, NEXT_BONUS };
// Force：结果由哪条保底规则强制产生。
enum class Force { NONE, PITY_10, HARD_6, LIM_120 };

inline std::ostream& operator<<(std::ostream& os, Star s) {
  return os << (s == Star::S4 ? "S4" : s == Star::S5 ? "S5" : "S6");
}
inline std::ostream& operator<<(std::ostream& os, Source s) {
  return os << (s == Source::NORMAL ? "NORMAL" : s == Source::FREE_TEN ? "FREE_TEN" : "NEXT_BONUS");
}
inline std::ostream& operator<<(std::ostream& os, Force f) {
  switch (f) {
    case Force::PITY_10: return os << "PITY_10";
    case Force::HARD_6: return os << "HARD_6";
    case Force::LIM_120: return os << "LIM_120";
    default: return os << "NONE";
  }
}

struct ProbConfig {
  double base6 = 0.008;      // R1：基础 6★ 概率
  double base5 = 0.08;       // R1：基础 5★ 概率（4★ = 1 - base6 - base5）
  int pity10 = 10;           // R2：每 N 个普通抽必出 5★及以上
  int softStart = 65;        // R3（解释 A，README §9-A1）：无 6★ 普通抽达到该数后，下一抽开始 +softStep
  double softStep = 0.05;    // R3
  int hardPity = 80;         // R3：第 N 个无 6★ 普通抽必出 6★
  double limitedChance = 0.5;// R4：每个 6★ 为限定的概率
  int limitedPity = 120;     // R4：未获得限定时，第 N 个普通抽必为限定 6★
  enum class LimMode { SINCE_POOL_START, ROLLING } limMode = LimMode::SINCE_POOL_START; // A3
};

struct Pool {
  std::string id;
  std::string name;
  std::string limitedChar;            // 本池限定 6★
  std::vector<std::string> nonLimited;// 非限定 6★ roster（A5；空 = 单个占位角色）
};

struct CampaignConfig {
  ProbConfig prob;
  int freeTenAt = 30;                 // R5：第 N 个普通抽发放免费十连（每池一次）
  int nextBonusAt = 60;               // R6：第 N 个普通抽发放下池 bonus 十连（每池一次）
  enum class FreeSem { RESET_ONLY, ISOLATED } freeSem = FreeSem::RESET_ONLY; // A2
  std::vector<Pool> pools;            // campaign 顺序
};

struct PoolState {
  int n5 = 0;          // 自上次"5★及以上"（任何来源）以来的普通抽数
  int n6 = 0;          // 自上次 6★（任何来源）以来的普通抽数
  int nLim = 0;        // 本池未获得限定期间的普通抽数（默认模式：获得后冻结；ROLLING：获得后清零）
  int poolPulls = 0;   // 本池累计普通抽数
  bool freeTenGranted = false;
  bool freeTenUsed = false;
  bool nextBonusGranted = false;
  int bonusPullsRemaining = 0;        // 上池 R6 bonus 剩余（按普通抽处理）
  bool limitedOwnedEver = false;
  std::vector<std::string> owned;     // 去重
  int paidPulls = 0;                  // 本池累计付费普通抽数（source==NORMAL；由 service 层维护，成本统计用）

  void reset() { *this = PoolState{}; }
  bool owns(const std::string& id) const {
    for (const auto& c : owned)
      if (c == id) return true;
    return false;
  }
};

// 一次抽取结果。seqInPool：该抽在本池普通抽中的序号（免费十连为 0）。
struct Outcome {
  int seqInPool = 0;
  Star star = Star::S4;
  std::string charId;
  bool isLimited = false;
  Force forced = Force::NONE;
  Source source = Source::NORMAL;
  bool eventFreeTen = false;    // 本抽触发 R5 发放（poolPulls == freeTenAt）
  bool eventNextBonus = false;  // 本抽触发 R6 发放（poolPulls == nextBonusAt）
};

// trace 记录：单个普通抽的决策输入（README §4.4）。计数器为"自增后、结果重置前"的值。
struct Decision {
  int poolPulls = 0, n5 = 0, n6 = 0, nLim = 0;
  double r = 0.0;      // 星级判定随机数
  double p6 = 0.0;     // 本抽使用的 6★ 概率
  bool forcedLim120 = false;
  bool forcedPity10 = false;
  bool hard6 = false;
};

} // namespace gacha
