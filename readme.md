# 卡池抽卡模拟器（Gacha Pool Simulator）—— 整体软件设计文档

> 版本：v1.0（设计稿，待实现）
> 定位：C++ 核心引擎 + 内嵌 Web 服务 + 网页图形界面，用于模拟指定规则的抽卡卡池，
> 支持交互式抽取、卡池状态设置/编辑，以及批量模拟"抽齐"所需抽数与成本的统计分布。
> 本文档是实现的唯一事实来源（single source of truth）；实现时如与本文件冲突，以本文件为准并同步修订本文件。

---

## 1. 项目概述

### 1.1 目标

1. **规则引擎**：精确实现 §3 形式化的 6 条卡池规则（基础概率、10 抽保底、软/硬 6 星保底、
   50/50 限定与 120 抽大保底、第 30 抽免费十连、第 60 抽下池_bonus_ 十连）。
2. **交互式抽取**：网页界面中单抽 / 十连 / 使用免费十连，实时展示所有计数状态与结果。
3. **卡池状态管理**：查看、手工设置、JSON 导入/导出当前卡池的计数与持有角色（支持"我已经抽了 X 抽，
   之后还要多少"这类 what-if 分析）。
4. **批量模拟**：N 次试验模拟"抽齐"（默认 = 获得本池限定角色），输出均值、分位数、直方图、
   保底来源构成等统计量。
5. **可复现**：全程种子化随机数，同一种子 + 同一配置 ⇒ 完全相同的结果序列。

### 1.2 交付形态

单进程应用 = `gacha` 核心静态库 + 内嵌 HTTP 服务（绑定 `127.0.0.1:8080`，可配置）+
静态网页（零构建、零外部运行时依赖）。另提供 CLI 子命令用于无界面批量模拟与测试。

### 1.3 术语表

| 术语 | 含义 |
|---|---|
| 4★/5★/6★ | 抽取结果星级 |
| 限定角色 | 当前卡池的 rate-up 6★（每池一个，可配置） |
| 非限定 6★ | 该池中除限定外的 6★ 角色集合（roster，可配置，可为共享标准池） |
| **普通抽** | 会推进所有计数的抽取：付费单/十连 + "下池 bonus 十连"进入新池后的 10 抽 |
| **免费十连** | 规则 5 奖励的 10 抽，不推进任何计数（语义见 §3.4 / A2） |
| 计数器 n5 / n6 / nLim | 自上次"5★及以上"/"6★"/"获得限定"以来的普通抽数（定义见 §3.1） |
| 抽齐 | 试验的停止目标，默认 = 获得本池限定角色（§3.7） |

---

## 2. 需求分析

### 2.1 功能性需求

| 编号 | 需求 | 说明 |
|---|---|---|
| FR-1 | 规则引擎 | 按 §3 精确实现 R1–R6；计数器、保底、奖励事件全部可单测 |
| FR-2 | 交互抽取 | 单抽、十连按钮；使用免费十连；下池 bonus 自动抵扣；结果卡片 + 完整日志 |
| FR-3 | 状态管理 | 当前池计数/持有角色/奖励标志的查看与编辑（表单 + JSON 导入导出）；卡池前进切换；历史池只读归档 |
| FR-4 | 批量模拟 | 配置试验数、目标（限定 / 全部 6★）、campaign 长度；后台任务 + 进度 + 取消；输出统计量与直方图 |
| FR-5 | 配置 | 概率与保底参数、角色 roster、卡池序列（campaign）均可配置；修改即重置会话 |
| FR-6 | 可复现 | 主种子 + 试验级派生种子；trace 模式记录每次抽取的决策输入（调试/审计） |
| FR-7 | 导出 | 会话日志与模拟结果导出 JSON / CSV |

### 2.2 非功能性需求

- **性能**：单线程 ≥ 5×10⁶ pulls/s（xoshiro256** 随机源 + 无堆分配热路径）；
  10⁵ 次试验（每次约 ≤ 300 抽）应在数秒内完成。
- **依赖**：运行时零外部依赖；仅 vendor 两个单头文件库（nlohmann/json、doctest，均 MIT）。
- **平台**：Linux / macOS / Windows，CMake ≥ 3.16，C++20。
- **安全模型**：本地工具，默认仅绑定 `127.0.0.1`，无鉴权；文档中明示不得暴露公网。
- **可扩展性**：新规则 = 新增计数器 + 保底策略函数（§4.2 `PityPolicy` 抽象），不改热路径结构。

---

## 3. 规则形式化（核心）

### 3.1 状态定义

每个卡池维护独立状态 `S`（切换卡池后旧池归档，新池从零开始，见 A9）：

| 字段 | 含义 | 合法范围（每次普通抽开始前） |
|---|---|---|
| `n5`   | 自上次出现"5★及以上"（**任何来源**）或开池以来，已进行的**普通抽**数 | [0, 9] |
| `n6`   | 自上次出现 6★（**任何来源**）或开池以来，已进行的**普通抽**数 | [0, 79] |
| `nLim` | 本池内自"获得限定角色"（任何来源）或开池以来，已进行的**普通抽**数；默认模式下仅在尚未获得限定时增长（A3） | [0, 119]（ROLLING）；默认模式 [0, 120]，其中 =120 仅当已持有限定（第 120 抽强制后冻结） |
| `poolPulls` | 本池累计**普通抽**数（单调递增） | ≥ 0 |
| `freeTenGranted` / `freeTenUsed` | 免费十连已发放 / 已使用（R5，每池一次） | bool |
| `nextBonusGranted` | 第 60 抽的下池 bonus 十连已发放（R6，每池一次；切换时生效） | bool |
| `bonusPullsRemaining` | 进入本池后剩余可用的"上池 bonus"普通抽数（初始 0 或 10） | [0, 10] |
| `limitedOwnedEver` | 本池是否已获得过限定角色 | bool |
| `owned` | 本池已获得的角色 id 集合 | set |

**普通抽**定义：推进上述全部计数的抽取。包括：付费/手动单抽与十连、以及"下池 bonus 十连"
进入新池后的那 10 抽（规则 6 明确"和普通抽卡相同"）。**免费十连（R5）不是普通抽**。

### 3.2 单次普通抽算法（伪代码，实现必须逐行对应）

```text
# 参数：base6=0.008, base5=0.08, P10=10, S_=softStart(默认65), step=0.05,
#       H=hardPity(80), L=limitedPity(120), limitedChance=0.5

function Engine::normalPull(pool, S) -> Outcome:
    S.poolPulls += 1
    S.n5 += 1
    S.n6 += 1
    if not S.limitedOwnedEver:          # 默认模式：nLim 只在未获得限定时增长
        S.nLim += 1                     # （mode B：无条件 +1，获得时清零，见 A3）

    r = rng.uniform()                  # [0,1)，本抽消耗一个随机数
    forced = NONE
    if (not S.limitedOwnedEver) and S.nLim >= L:      # R4 大保底，最高优先级
        star, char, forced = 6★, pool.limited, LIM_120
    else:
        p6 = min(1.0, base6 + max(0, S.n6 - S_) * step)   # R3 软保底
        if S.n6 >= H: p6 = 1.0                             # R3 硬保底（第80抽必出）
        if r < p6:                            star = 6★
        elif S.n5 >= P10 or r < p6 + base5:   star = 5★    # R2：第10抽保底"5★及以上"
        else:                                star = 4★

    isLimited = false
    if star == 6★:
        isLimited = (forced == LIM_120) or (rng.uniform() < limitedChance)   # R4 的 50/50
        char = isLimited ? pool.limited : rng.choice(pool.nonLimited)

    # ---- 结果驱动的计数器重置（对任何来源的结果生效，见 §3.4）----
    if star >= 5★: S.n5 = 0
    if star == 6★:
        S.n6 = 0
        if isLimited:
            S.limitedOwnedEver = true
            if limitedPityMode == ROLLING: S.nLim = 0

    # ---- 奖励事件（每池各一次，由 poolPulls 精确达到阈值触发）----
    events = []
    if S.poolPulls == FREE_TEN_AT and not S.freeTenGranted:      # R5：第30抽
        S.freeTenGranted = true
        events += FREE_TEN_GRANTED
    if S.poolPulls == NEXT_BONUS_AT:                            # R6：第60抽
        S.nextBonusGranted = true
        events += NEXT_BONUS_GRANTED

    # ---- 成本与来源 ----
    source = (S.bonusPullsRemaining > 0) ? NEXT_BONUS : NORMAL
    if source == NEXT_BONUS: S.bonusPullsRemaining -= 1

    return {star, char, isLimited, forced, source, events}
```

要点说明：

- **优先级**：R4 大保底（强制限定 6★）> R3 硬保底（强制 6★）> R2 保底（强制 ≥5★）> 普通掷骰。
  一次抽取只消耗一个 `[0,1)` 随机数判定星级；若为 6★，再消耗一个判定限定/非限定，
  若非限定再消耗一个从 roster 均匀选择。
- **R2 保底的语义**：第 10 抽"必出 5★及以上"实现为"先按当前 p6 掷 6★，未中则强制 5★"，
  因此保底抽仍可能出 6★（A6）。
- **软保底公式**（默认解释 A，见 §9-A1）：第 `n` 个普通抽（自上次 6★ 起计，含本抽）
  `p6(n) = base6 + max(0, n - S_)·step`，`S_=65` ⇒ 第 66 抽 5.8%、第 79 抽 70.8%；
  `n ≥ H=80` 时 `p6 = 100%`。
- **R4 大保底**：默认模式（`limitedPityMode = SINCE_POOL_START`，字面读法）下，
  只要本池尚未获得限定，第 `L=120` 个普通抽必为限定 6★；获得限定时不再重置 nLim
  （目标已达成，无再次保底需求）。`ROLLING` 模式（每获得一次限定后重新计 120）作为配置项提供。
  **注意**：对"抽齐 = 获得限定"这一目标，两种模式在首次获得限定之前行为完全一致。

### 3.3 免费十连算法（R5）

```text
function Engine::freeTen(pool, S) -> [Outcome ×10]:
    out = []
    for i in 1..10:
        r = rng.uniform()
        star = (r < base6) ? 6★ : (r < base6 + base5 ? 5★ : 4★)   # 纯基础概率，无任何保底加成
        isLimited = false; char = null
        if star == 6★:
            isLimited = rng.uniform() < limitedChance
            char = isLimited ? pool.limited : rng.choice(pool.nonLimited)
        out += {star, char, isLimited, source=FREE_TEN}

        # freeSem（A2）：默认 RESET_ONLY —— 不推进计数，但结果可触发规则重置
        if freeSem == RESET_ONLY and star >= 5★: S.n5 = 0
        if freeSem == RESET_ONLY and star == 6★:
            S.n6 = 0
            if isLimited:
                S.limitedOwnedEver = true
                if limitedPityMode == ROLLING: S.nLim = 0
        # 任何模式下都不执行 n5/n6/nLim/poolPulls 的自增
    return out
```

- `freeSem = ISOLATED`：免费十连与计数器完全隔离（既不推进也不重置），作为备选语义提供。
- 免费十连**不消耗** bonus 票、不计成本、不触发第 30/60 抽奖励事件（它本身不增加 `poolPulls`）。

### 3.4 计数器增减与重置总表

| 事件 | n5 | n6 | nLim | poolPulls |
|---|---|---|---|---|
| 普通抽执行（含 bonus 十连的 10 抽） | +1 | +1 | +1（未获得限时，默认模式） | +1 |
| 出现 5★及以上（任何来源） | =0 | – | – | – |
| 出现 6★（任何来源） | （含上行） | =0 | – | – |
| 获得限定角色（任何来源） | – | – | =0（仅 ROLLING 模式）/ 冻结（默认模式） | – |
| 免费十连的单抽（R5） | +0（RESET_ONLY 下结果可触发 =0） | +0（同上） | +0（同上） | +0 |

### 3.5 默认参数下的 6★ 概率表

`p6(n)`，n = 自上次 6★ 起的第 n 个普通抽：

| n | 1–65 | 66 | 67 | 68 | 69 | 70 | 71 | 72 | 73 | 74 | 75 | 76 | 77 | 78 | 79 | ≥80 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| p6 | 0.8% | 5.8% | 10.8% | 15.8% | 20.8% | 25.8% | 30.8% | 35.8% | 40.8% | 45.8% | 50.8% | 55.8% | 60.8% | 65.8% | 70.8% | 100% |

> ⚠️ 规格书内部不一致（A1）：原文"第66抽5.8%"与"第79抽75.8%"在固定 +5%/抽 下不能同时成立。
> 本设计默认取**解释 A**（从第 66 抽开始加成，满足"第66抽5.8%"）；若实际规则是"从第 65 抽开始
> 加成"（解释 B：第 65 抽 5.8% … 第 79 抽 75.8%），只需把 `softStart` 由 65 改为 64。

### 3.6 数值自检值（实现后的回归基准）

- 首个 6★ 的期望普通抽数 `E[N] = Σ_{k≥0} Π_{n=1..k}(1−p6(n)) ≈ 53.9`
  （推导见附录 A）。模拟验收：2×10⁵ 次试验均值落在 [53, 55]。
- `P(首个6★恰在第80抽) = Π_{n=1..79}(1−p6(n)) ≈ 3.0×10⁻⁴`（即约 0.03% 的池子吃满硬保底）。
- **实测**（M1，seed=42，N=2×10⁵，单池，默认参数）：
  - E[首个 6★] = **53.98** ∈ [53, 55] ✓（理论 53.9），max = 80 ✓；
  - "抽齐限定"普通抽数：均值 **79.46**、中位 73、p90 = 120、max = 120（大保底封顶）；
    （早期粗估 ~90–115 偏保守，实测更低：约 1/3 试验吃满 120 大保底，其余在首个/第二个自然 6★ 达成。）
  - 首次获得限定的来源构成：自然 6★ 63.8% / 大保底强制 32.7% / 免费十连 3.5%；
  - 总抽取数（含免费十连）均值 88.3；单池时成本 = 普通抽数 = 79.46。

### 3.7 "抽齐"目标定义

| 目标 | 停止条件（每池） | 说明 |
|---|---|---|
| `LIMITED`（默认） | 获得本池限定角色 | 主场景："吃满/不歪"的保底分析 |
| `ALL_6STAR` | 集齐本池全部 6★（限定 + roster 中所有非限定） | 需要配置完整 roster |

**Campaign 模式**：按顺序模拟 K 个卡池。每池达到目标即离开该池；若离开前 `poolPulls ≥ 60`，
则该池的 R6 bonus 十连带入下一池（作为新池的前 10 个普通抽）。输出：每池统计 + 累计统计。

---

## 4. 软件架构

### 4.1 分层结构

```
┌────────────────────────────── 浏览器 ──────────────────────────────┐
│ index.html / app.js / style.css（静态资源，零构建，原生 JS + canvas） │
│ [状态面板] [抽取控制] [结果日志] [批量模拟面板] [配置/状态编辑器]     │
└──────────────▲──────────────────────────────────────────────────────┘
               │ HTTP/JSON（127.0.0.1:8080，可配置）
┌──────────────┴──────────────────────────────────────────────────────┐
│ web::Server   每连接一线程；路由 /api/*；静态文件服务；任务句柄管理    │
├─────────────────────────────────────────────────────────────────────┤
│ service::Session    交互会话状态机（当前池/归档/日志/奖励）           │
│ service::Simulator  批量试验（worker 线程执行，原子进度/取消）        │
│ service::Stats      分位数、直方图、来源构成统计                     │
├─────────────────────────────────────────────────────────────────────┤
│ core::Engine   规则引擎（§3 算法的逐行实现；纯函数式状态转移）        │
│ core::Rng      xoshiro256**，可播种；ScriptedRng（测试用）          │
│ core::Config   Pool / Campaign / ProbConfig（数据模型，JSON 可序列化）│
└─────────────────────────────────────────────────────────────────────┘
```

依赖方向单向向下：`web → service → core`；`core` 不依赖任何 I/O、网络、时间 API。

### 4.2 模块职责与关键接口（C++ 草图）

```cpp
// ---------- core ----------
namespace gacha {

struct ProbConfig {
  double base6 = 0.008, base5 = 0.08;
  int    pity10 = 10;            // R2
  int    softStart = 65;         // R3（解释 A；改 64 = 解释 B）
  double softStep = 0.05;        // R3
  int    hardPity = 80;          // R3
  double limitedChance = 0.5;    // R4
  int    limitedPity = 120;      // R4
  enum class LimitedPityMode { SINCE_POOL_START, ROLLING } limMode =
      LimitedPityMode::SINCE_POOL_START;
};

struct Pool { std::string id, name, limitedChar; std::vector<std::string> nonLimited; };
struct CampaignConfig {
  ProbConfig prob;
  int freeTenAt = 30, nextBonusAt = 60;            // R5 / R6
  enum class FreeSem { RESET_ONLY, ISOLATED } freeSem = FreeSem::RESET_ONLY; // A2
  std::vector<Pool> pools;                          // campaign 顺序
};

enum class Star { S4, S5, S6 };
enum class Source { NORMAL, FREE_TEN, NEXT_BONUS };
struct Outcome {
  int pullNoInAction;      // 本次动作内序号 1..10
  Star star; std::string charId; bool isLimited;
  enum class Force { NONE, PITY_10, SOFT_HARD_6, LIM_120 } forced;
  Source source;
};

class IRng { public: virtual double uniform() = 0; virtual ~IRng() = default; };
class XoshiroRng : public IRng { /* xoshiro256**，uint64_t 种子 */ };
class ScriptedRng : public IRng { /* 测试用：预置 double 队列 + 可重复模式 */ };

struct PoolState {           // §3.1 的逐字段实现
  int n5 = 0, n6 = 0, nLim = 0, poolPulls = 0;
  bool freeTenGranted = false, freeTenUsed = false, nextBonusGranted = false;
  int bonusPullsRemaining = 0;
  bool limitedOwnedEver = false;
  std::vector<std::string> owned;
};

class Engine {              // 无状态转移核心；所有规则在此且仅在此实现
 public:
  Engine(const CampaignConfig& cfg, IRng& rng);
  Outcome          normalPull(Pool const& pool, PoolState& S);   // §3.2
  std::vector<Outcome> freeTen(Pool const& pool, PoolState& S);  // §3.3（10抽）
  void enterPool(PoolState& S, bool withBonus);                  // 设置 bonusPullsRemaining
  // 不变量断言（debug 构建每抽检查）：
  //   n5∈[0,9]、n6∈[0,79]、nLim≤119（普通抽开始前）；poolPulls == 累计普通抽数
};

} // namespace gacha
```

### 4.3 服务层

- `service::Session`：持有 `CampaignConfig` + 各池 `PoolState` 归档 + 当前池索引 + 全局日志。
  所有变更只发生在主线程（HTTP handler 内），互斥锁保护；线程安全由"单写者"约定保证。
  提供：`pull(count∈{1,10})`、`useFreeTen()`、`switchPool(+1)`、`importState(json)`、
  `snapshot() -> StateSnapshot`。
- `service::Simulator`：`runJob(JobSpec)` 在唯一 worker 线程执行；
  每试验独立状态机（同一 `CampaignConfig`，目标 §3.7）；
  原子变量 `done/total/cancelFlag`；进度以 1% 粒度更新。
- `service::Stats`：收集每次试验的 `(normalPullsToGoal, totalDrawsToGoal, cost, firstLimitedSource)`，
  输出 mean/median/p90/p95/p99/max/min、直方图（bin 宽自适应或指定）、
  `firstLimitedSource ∈ {NORMAL_NATURAL, NORMAL_FORCED_120, FREE_TEN}` 构成。
- **M2 实现注记**（与上述设计一致的实际行为）：
  - `HttpServer` 以单 worker 线程**顺序处理连接**（本地单用户场景足够；浏览器并行请求被串行化，
    每个请求毫秒级完成）。accept 循环用 poll 以 200ms 周期检查 stop_，`stop()` 只需 join，
    规避"close 正在阻塞 accept 的 fd"的经典陷阱。
  - `HttpServer::dispatch` 公开：测试可不经过 TCP 验证全部路由/JSON/任务逻辑（T11-H2）。
  - `Simulator` 由 `service::JobManager` 承载：单 worker 线程 + 队列（上限 3），
    逐试验进度上报与取消（`RunControl`）；已完成任务结果保留可查询（M5 增加清理/上限策略）。

### 4.4 随机数与可复现性

- 生产路径：`xoshiro256**`（快、质量足够）；主种子来自用户或 `getrandom()`。
- 批量模拟派生种子：`seed_i = splitmix64(master ⊕ (0x9E3779B97F4A7C15 · i))`，
  试验之间独立且可单独复现（结果中附带每个分组的种子可选）。
- **trace 模式**（调试/审计）：记录每次抽取的 `{pool, pullNo, n5,n6,nLim,poolPulls, r, p6, decision}`，
  用于回放与规格书对照验证。

### 4.5 REST API 设计

| 方法 | 路径 | 说明 |
|---|---|---|
| GET  | `/`、`/app.js`、`/style.css` | 静态资源（`--web-root` 指定目录，默认 `./web`） |
| GET  | `/api/ping` | 健康检查（M0 验收）；返回 `{"ok": true}` |
| GET  | `/api/campaign` | 当前配置 + 全池状态快照 |
| POST | `/api/campaign` | 整体替换配置并重置会话（body = `CampaignConfig` JSON） |
| GET  | `/api/state` | 当前池 `StateSnapshot` |
| POST | `/api/state/import` | 手工设置/导入当前池状态（§5.2 schema；服务端做合法性校验） |
| POST | `/api/pull` | `{"count":1\|10}` → 执行，返回结果 + 快照 + 奖励事件 |
| POST | `/api/free-ten` | 使用已发放的免费十连（未发放/已使用 → 409） |
| POST | `/api/switch-pool` | `{"toIndex": n}`；仅允许前进到下一池；携带上池 R6 bonus |
| POST | `/api/simulate` | `SimRequest` → `{"jobId"}`（worker 异步执行） |
| GET  | `/api/jobs/{id}` | `{status: running\|done\|cancelled, progress, result?}` |
| DELETE | `/api/jobs/{id}` | 取消任务 |
| GET  | `/api/export?format=json\|csv` | 会话日志导出 |

请求/响应示例：

```jsonc
// POST /api/pull {"count": 10}
{
  "results": [
    {"seq": 51, "star": 4, "charId": "std_4a", "isLimited": false, "forced": "NONE",   "source": "NORMAL"},
    {"seq": 52, "star": 5, "charId": "std_5b", "isLimited": false, "forced": "PITY_10","source": "NORMAL"}
  ],
  "events": [],
  "state": {
    "activePool": 0,
    "pool": {"id": "p1", "name": "限定A池", "limitedChar": "char_a"},
    "counters": {"n5": 0, "n6": 34, "nLim": 52, "poolPulls": 52},
    "flags": {"freeTenGranted": true, "freeTenUsed": false, "nextBonusGranted": false},
    "bonusPullsRemaining": 0,
    "limitedOwnedEver": false,
    "owned": ["std_5b", "std_4a"]
  },
  "cost": {"thisAction": 10, "poolTotal": 52}
}

// POST /api/simulate
{"trials": 100000, "goal": "LIMITED", "campaignLength": 1, "seed": 42}
// GET /api/jobs/7  (done)
{"status": "done", "result": {
    "trials": 100000,
    "normalPullsToGoal": {"mean": 96.4, "median": 82, "p90": 151, "p95": 178,
                          "p99": 231, "max": 300, "min": 1},
    "totalDrawsToGoal":  {"mean": 106.1, "median": 91, "p95": 187},
    "firstLimitedSource": {"NORMAL_NATURAL": 0.47, "NORMAL_FORCED_120": 0.03, "FREE_TEN": 0.02},
    "histogram": [{"binStart": 1, "binWidth": 10, "count": 8123}, ...]
}}
```

### 4.6 前端设计（网页 UI）

技术：原生 HTML/CSS/ES-module JS，**零构建、零 CDN**；图表用手写 `<canvas>` 直方图/CDF，
保持零外部资产。中文界面优先。

页面布局（单页，响应式两栏 + 底部模拟区）：

```
┌──────────────────────────────────────────────────────────────────────┐
│ 卡池模拟器   卡池: [限定A池 ▾] (1/3)   [切换到下一池 →]   种子: 42   │
├───────────────────────────────┬──────────────────────────────────────┤
│ 状态面板                      │ 抽取结果（最近一次动作）              │
│ 10抽保底   ████░░░░░░ 4/10    │  [★][★][✦][★][★][★][✦][★][★][✦]    │
│ 6星软保   ██████████░░ 52/80  │  (限定=金色, 保底触发=角标)          │
│ 限定120保 ███████░░░░░ 52/120 │                                    │
│ 本池普通抽 52  (30✓ 60○)      │ 完整日志表格（筛选: 星级/来源/保底）  │
│ bonus票: 无   [使用免费十连]   │ [导出JSON] [导出CSV]                │
├───────────────────────────────┴──────────────────────────────────────┤
│ 批量模拟                                                              │
│ 试验数 [100000] 目标 [限定角色 ▾] campaign长度 [3] [开始] [取消]      │
│ ▓▓▓▓▓░░░░░ 42%   结果: 均值/中位/p90/p95/p99/max 表格 + 直方图        │
└──────────────────────────────────────────────────────────────────────┘
[⚙ 配置编辑] [📥 导入/导出状态]  → 模态框：表单 + JSON 双视图（校验后提交）
```

交互约定：

1. 每个动作（抽取/免费十连/切池/导入）的 HTTP 响应自带新快照，前端整体替换状态面板
   （无轮询需求；仅批量任务以 500ms 轮询 `/api/jobs/{id}`）。
2. 计数器进度条带阈值刻度：n6 在 65（软保开始）与 80（硬保）处变色；poolPulls 在 30/60 处打点。
3. "抽齐"达成时顶部横幅提示（本池目标达成 + 累计消耗），campaign 模式自动高亮下一池入口。
4. 状态编辑器字段 = §5.2 schema 的可编辑子集；提交前本地校验范围（§3.1 合法范围表）。

### 4.7 配置项总表（默认值 / 规则来源）

| 参数 | 默认 | 来源 | 说明 |
|---|---|---|---|
| `base6` / `base5` | 0.008 / 0.08 | R1 | 4★ = 1 − base6 − base5 |
| `pity10` | 10 | R2 | "5★及以上"保底周期 |
| `softStart` | 65 | R3 | 无 6★ 普通抽达到该数后，下一抽开始 +step（解释 A） |
| `softStep` | 0.05 | R3 | 每抽递增 |
| `hardPity` | 80 | R3 | 第 N 个无 6★ 普通抽必出 6★ |
| `limitedChance` | 0.5 | R4 | 每个 6★ 为限定的概率 |
| `limitedPity` | 120 | R4 | 未获得限定时，第 N 个普通抽必为限定 |
| `limMode` | SINCE_POOL_START | R4 | A3；ROLLING = 获得后重新计 120 |
| `freeTenAt` | 30 | R5 | 发放免费十连的普通抽数阈值（每池一次） |
| `nextBonusAt` | 60 | R6 | 发放下池 bonus 十连的阈值（每池一次） |
| `freeSem` | RESET_ONLY | A2 | 免费十连与计数器的交互语义 |

---

## 5. 数据模型（JSON Schema 摘要）

### 5.1 CampaignConfig

```jsonc
{
  "prob": {"base6": 0.008, "base5": 0.08, "pity10": 10, "softStart": 65,
           "softStep": 0.05, "hardPity": 80, "limitedChance": 0.5,
           "limitedPity": 120, "limMode": "SINCE_POOL_START"},
  "freeTenAt": 30, "nextBonusAt": 60, "freeSem": "RESET_ONLY",
  "pools": [
    {"id": "p1", "name": "限定A池", "limitedChar": "char_a",
     "nonLimited": ["std_6a", "std_6b"]},
    {"id": "p2", "name": "限定B池", "limitedChar": "char_b",
     "nonLimited": ["std_6a", "std_6b"]}
  ]
}
```

### 5.2 StateSnapshot（同 §4.5 响应示例；导入时允许的子集）

`counters.{n5,n6,nLim,poolPulls}`、`flags.{freeTenGranted,freeTenUsed,nextBonusGranted}`、
`bonusPullsRemaining`、`limitedOwnedEver`、`owned[]`。
服务端校验：范围合法（§3.1 表）、`limitedOwnedEver ⇒ owned ∋ limitedChar`、
`poolPulls ≥ max(n5,n6,nLim)`；违反 → 400 + 字段级错误信息。

### 5.3 SimRequest / SimResult

见 §4.5 示例。`SimRequest` 可内联覆盖 `prob`/`pools`（不覆盖会话配置）。

---

## 6. 关键场景走查（验收剧本）

1. **S-1 常规十连**：开池后十连 → `poolPulls=10`；若期间出 5★+，n5 归零重计；响应含快照。
2. **S-2 第 30 抽免费十连**：普通抽累计到 30 → events 含 `FREE_TEN_GRANTED`；点击使用后
   10 个结果均为基础概率抽取，前后快照中 `n5/n6/nLim/poolPulls` 不变（RESET_ONLY 下仅可能出现
   "被结果重置为 0"的下降）。
3. **S-3 第 60 抽 + 切池**：`poolPulls=60` → `NEXT_BONUS_GRANTED`；切换下一池后
   `bonusPullsRemaining=10`，前 10 个普通抽 `source=NEXT_BONUS`、成本 0，计数正常推进。
4. **S-4 大保底**：构造 RNG 使所有 6★ 均为非限定且自然概率不触发 → 第 120 个普通抽
   必为限定（`forced=LIM_120`），nLim 冻结/归零按 limMode。
5. **S-5 硬保底**：构造 RNG 恒出低值 → 第 80 个无 6★ 普通抽必出 6★；此前第 10/20/… 抽
   由 R2 保底出 5★。
6. **S-6 批量任务**：`POST /api/simulate` → jobId → 轮询至 done → 校验统计量落在 §3.6 回归带内。
7. **S-7 状态导入**：将 `n6=79` 导入后单抽 → 必出 6★；非法值（`n5=12`）→ 400。

---

## 7. 测试策略

工具：doctest v2.5.3（header-only，MIT，vendor 于 `third_party/doctest/`）+ ctest；
`ScriptedRng`（预置/模式化 double 序列）实现确定性断言。

| ID | 目标规则 | 方法 | 验收标准 |
|---|---|---|---|
| T1 | R2 | ScriptedRng 恒返回 ≥ p6+base5 的值（强制 4★路径） | 每第 10 个普通抽必为 5★，随后 n5 归零 |
| T2 | R3 软保 | 同上但取 r ∈ [p6(79), 1) 使前 79 抽不中 6★ | 第 80 抽必出 6★；且 p6(66)=5.8%（用 trace 值断言） |
| T3 | R4 50/50 | 强制 10⁶ 次 6★（固定 r < p6），统计限定比例 | ∈ [0.497, 0.503] |
| T4 | R4 大保底 | 控制 6★ 一律非限定，直至 nLim=120 | 第 120 个普通抽 `forced=LIM_120` 且为限定 |
| T5 | R5 | 30 普通抽 + 使用免费十连（RESET_ONLY） | poolPulls 仍为 30；计数器只可能因结果下降 |
| T6 | R6 | A 池抽至 60 → 切 B → 10 个 bonus 抽 | B 前 10 抽 source=NEXT_BONUS，计数推进如普通抽 |
| T7 | 统计回归 | 2×10⁵ 试验：首个 6★ 均值 | ∈ [53, 55]（§3.6） |
| T8 | 不变量 fuzz | 随机种子跑 10⁶ 抽，逐抽断言 | n5≤9、n6≤79、nLim≤120 且（nLim<120 ∨ 已持有限定）、poolPulls 单调一致、limitedOwnedEver ⇒ owned∋限定 |
| T9 | 可复现 | 同种子两进程/两次调用 | 逐抽结果序列完全一致（golden file） |
| T10 | Session 场景（S-1…S-5、S-7） | `test_session.cpp`：十连/免费十连/bonus 切池/导入强制保底/导入校验 | 计数、成本、409/400 行为符合 §6 |
| T11 | HTTP API（H1 socket 级 / H2 dispatch 直连） | `test_http.cpp`：真实服务器全端点生命周期；H2 不依赖 TCP 覆盖全部路由/JSON/任务 | 沙箱屏蔽 loopback 时 H1 自动跳过，H2 仍全量验收 |

---

## 8. 构建与运行

```
Gacha/
├── CMakeLists.txt
├── readme.md                 # 本文件（设计文档）
├── src/
│   ├── core/    {config.hpp, rng.hpp, engine.{hpp,cpp}}
│   ├── service/ {sim.{hpp,cpp}, session.{hpp,cpp}, jobs.{hpp,cpp}}
│   └── web/     {main.cpp, server.{hpp,cpp}, api.{hpp,cpp}, json_io.hpp}
├── web/         {index.html, app.js, style.css（M3 完整 UI；零构建、零外部资产）}
├── third_party/nlohmann/json.hpp                        # vendor，MIT（v3.11.3）
├── third_party/doctest/doctest.h                        # vendor，MIT（v2.5.3）
└── tests/       {http_client.hpp, test_engine.cpp, test_sim.cpp,
                 test_session.cpp, test_http.cpp}
```

> 依赖说明：vendor 两个单头文件库 —— nlohmann/json（v3.11.3）与 doctest（v2.5.3），均 MIT。
> 测试已迁移至 doctest（`SUBJECT` / `TEST_CASE` / `REQUIRE` / `CHECK`）；原自研占位框架
> `tests/gacha_test.h` 已移除（见附录 C）。`tests/golden/` 为空占位目录。

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/gacha --serve --port 8080 --web-root ./web          # Web 服务（M2/M3）
./build/gacha --simulate --trials 100000 --goal LIMITED --seed 42   # CLI 批量模拟
ctest --test-dir build                              # 全部测试
```

> 参数说明：`argv[1]` 必须是模式名（`--simulate` / `--serve` / `--help`），选项参数跟在模式名之后；
> `--serve` 默认绑定 `127.0.0.1:8080` + `--web-root ./web`，`--port 0` 取系统分配端口；
> `--simulate` 默认 `--trials 100000 --goal LIMITED --seed 42`，`--pools`/`--non-limited` 可覆盖
> campaign 池数与 roster 大小。
> 构建说明：`CMAKE_BUILD_TYPE` 由 CMakeLists.txt 以 `CACHE … FORCE` 强制设定，重新配置已有
> build/ 会覆盖旧缓存（实测 `cmake -B build -DCMAKE_BUILD_TYPE=Release` 可将 Debug 目录切到 Release）；
> §3.6 回归值与性能声称仅在 Release 下成立（Release 实测 200k 试验 122 ms ≈ 8.8×10⁷ 抽/s；
> Debug 实测 1.4–2.3 s）。

---

## 9. 假设、歧义裁决与开放问题

规格书存在若干模糊/矛盾点，本设计按"字面优先 + 可配置切换"原则裁决；**Q 系列需用户确认后固化**。

| # | 问题 | 裁决（默认） |
|---|---|---|
| A1 | R3 表格自相矛盾："第66抽5.8%"与"第79抽75.8%"在 +5%/抽下不可同时成立 | **解释 A**：加成从第 66 抽开始（`softStart=65`），第 79 抽 = 70.8%。若实际为"第 65 抽起加"，改 `softStart=64`（则第 79 抽 = 75.8%，与原文第二处一致） |
| A2 | R5 "不增加任何计数状态" vs R3 "任何时间出6星，计数重置" | **RESET_ONLY**：免费十连不推进任何计数；但其结果按规则触发重置（出 5★+ → n5=0 等）。备选 `ISOLATED`（完全隔离） |
| A3 | R4 "第120抽"的计数基准 | 本池内自"获得限定"或开池起的**普通抽**数；默认 `SINCE_POOL_START`（字面读法，获得后不再保底）。对"抽齐=获得限定"目标，两种模式结果相同 |
| A4 | "抽齐"的定义 | 默认 = 获得本池限定角色；`ALL_6STAR` 作为可选目标 |
| A5 | 非限定 6★ roster 未给出 | 配置项 `nonLimited[]`；缺省时视为单个占位角色"非限定6★"（不影响 LIMITED 目标的统计） |
| A6 | R2 "5星及以上"保底是否可能出 6★ | 是：先掷 6★（当前 p6），未中强制 5★ |
| A7 | 哪些抽取推进计数 | 仅"普通抽"（付费 + 下池 bonus）；免费十连不推进（R5 字面） |
| A8 | R5/R6 触发时机 | `poolPulls` **精确等于** 30 / 60 时各触发一次（不会因跳过而补发，也不会二次触发） |
| A9 | 切换卡池后 R2/R3 计数器是否继承 | **不继承**：每池独立计数（与"120 计数不跨卡池"一致推广）。若实际游戏保底跨池继承，加 `carryPityAcrossPools` 配置 |
| A10 | 成本模型 | 1 普通抽 = 1 成本单位；免费十连/bonus = 0。不做货币收入建模（扩展点） |

**开放问题（待用户确认）**

- **Q1**：A9 的跨池保底继承，实际规则是哪种？
- **Q2**：非限定 6★ roster 具体有哪些角色、是否跨池共享同一标准池？（影响 `ALL_6STAR` 目标）
- **Q3**：R3 加成起点确认为第 65 抽还是第 66 抽起（A1 两种解释）？
- **Q4**：是否需要货币/收入建模（每日免费抽数、付费换算），当前仅按"抽数"计成本。

---

## 10. 实施路线图

| 里程碑 | 内容 | 出口准则 / 状态 |
|---|---|---|
| M0 ✅（并入 M1 交付） | CMake 骨架 + vendor 头文件 | 构建通过；HTTP 部分随 M2 的 Web 服务一并验收 |
| M1 ✅（2026-11-27） | core 引擎（§3 全部）+ ScriptedRng + T1–T9 + CLI `--simulate` | **11/11 测试通过**；E[首个6★]=53.98 ∈ [53,55]、max=80 ✓；"抽齐限定"实测值已回填 §3.6；性能：2×10⁵ 试验约 0.2 s（≈10⁸ pulls/s） |
| M2 ✅（2026-12-05） | service 层 + 完整 REST API + JSON schema 校验 | 19/19 测试通过（含 T10/T11）；§4.5 全部端点经 H2 dispatch 直连验收（沙箱屏蔽 TCP loopback，H1 socket 级在用户本机运行） |
| M3 ✅（进行中） | Web UI 交互模式（状态面板/抽取/日志/状态编辑器/切池） + doctest v2.5.3 | **后端**：S-1…S-7, S-6 单元测试通过（19 用例，5M+断言）；**前端**：index.html/app.js/style.css 完成；浏览器验收受沙箱限制，建议本地验证 |
| M4 | 批量模拟面板 + 直方图/CDF + 任务管理（进度/取消） | S-6 通过（§3.6 实测值已在 M1 回填） |
| M5 | 打磨：CSV/JSON 导出、i18n 文案、README 快速上手、打包脚本 | 交付 v1.0 |

---

## 附录 A：E[首个 6★ 普通抽数] 推导（默认参数）

设 `S(k) = Π_{n=1..k} (1 − p6(n))` 为"前 k 个普通抽均无 6★"的概率，则
`E[N] = Σ_{k≥0} S(k)`。

- `S(65) = 0.992^65 ≈ 0.5932`
- `n = 66..79` 段乘积因子 `(1−p6(n))`：0.942, 0.892, …, 0.292，累乘得 `S(79) ≈ 3.0×10⁻⁴`
- `Σ_{k=0..65} S(k) = (1 − 0.992^66)/(1 − 0.992) ≈ 51.45`；`Σ_{k=66..79} S(k) ≈ 2.47`
- **E[N] ≈ 53.9**（硬保底保证 N ≤ 80）

该值同时是 T7 的回归基准（M1 实测 53.98 ✓）。`LIMITED` 目标的实测均值/分位数已在 M1 回填 §3.6。


## 附录 B：设计决策速查

- 单进程、单向依赖（web→service→core）、core 纯函数化 ⇒ 规则可脱离 UI 完整验证。
- 所有"保底"统一为**计数器 + 阈值判定**，新增规则只需新计数器与一个判定分支。
- 免费十连/bonus 通过 `Source` 枚举区分成本与计数语义，避免热路径分支膨胀。
- 前端零构建：该工具面向单机使用，静态资源 + canvas 图表即可满足，降低部署面。

---

## 附录 C：M3 实施备注

**doctest**：已 vendor `third_party/doctest/doctest.h`（v2.5.3），替换了因网络问题导致的失败下载占位符。测试文件已从 `tests/gacha_test.h` 迁移至 doctest，19/19 用例通过（5M+ 断言）。

**Web UI**：`web/index.html`, `web/app.js`, `web/style.css` 完成，零构建、零外部依赖。

**文件树**：
```
web/
  index.html   # 静态页面（M3）
  app.js       # 前端逻辑（M3）
  style.css    # 样式表（M3）
third_party/
  doctest/     # v2.5.3 header-only
  nlohmann/    # json.hpp
```

**浏览器验收**：受沙箱限制，loopback 连接被 blackhole。建议本地环境验证 S-1…S-7, S-6 流程；单元测试已通过 ctest 验证。
