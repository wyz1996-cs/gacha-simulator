#pragma once
// 随机源（README §4.4）：生产路径 Xoshiro256Rng；测试用 ScriptedRng。
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gacha {

class IRng {
public:
  virtual ~IRng() = default;
  // 返回 [0,1) 上的均匀随机数。
  virtual double uniform() = 0;
};

// SplitMix64 单步（纯函数形式），同时用于试验级种子派生。
inline uint64_t splitmix64(uint64_t x) {
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E2B9ULL;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31);
}

// 试验级种子派生（README §4.4）：试验间独立、可由主种子复现。
inline uint64_t deriveTrialSeed(uint64_t master, uint64_t i) {
  return splitmix64(master ^ (0x9E3779B97F4A7C15ULL * (i + 1)));
}

class Xoshiro256Rng : public IRng {
public:
  explicit Xoshiro256Rng(uint64_t seed) {
    uint64_t sm = seed;
    for (int i = 0; i < 4; ++i) {
      sm += 0x9E3779B97F4A7C15ULL;
      s_[i] = splitmix64(sm);
    }
    if (!s_[0] && !s_[1] && !s_[2] && !s_[3]) s_[0] = 0x853C49E6748FEA9BULL; // xoshiro 禁止全零状态
  }

  double uniform() override {
    const uint64_t r = next();
    // 高 53 位 -> [0,1)
    return static_cast<double>(r >> 11) * (1.0 / 9007199254740992.0);
  }

  uint64_t next() {
    const uint64_t s0 = s_[0], s1 = s_[1], s2 = s_[2], s3 = s_[3];
    const uint64_t result = rotl(s1 * 5, 7) * 9; // xoshiro256**
    const uint64_t t = s1 << 17;
    s_[2] -= s3; s_[3] -= s0; s_[0] -= s1; s_[1] -= s_[2];
    s_[2] ^= t;   s_[3] = rotl(s_[3], 45);
    return result;
  }

private:
  static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
  uint64_t s_[4];
};

// 测试用：按预设 double 序列循环取数。
class ScriptedRng : public IRng {
public:
  explicit ScriptedRng(std::vector<double> pattern) : p_(std::move(pattern)) {
    if (p_.empty()) p_ = {0.5};
  }
  double uniform() override { return p_[i_++ % p_.size()]; }

private:
  std::vector<double> p_;
  std::size_t i_ = 0;
};

} // namespace gacha
