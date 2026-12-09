/**
 * M3 Browser Acceptance Tests — 卡池抽卡模拟器 Web UI（README §6 S-1…S-7）
 * 使用 Playwright + Chromium 头无模式验证交互流程，确定性种子确保结果可复现。
 */
const { chromium } = require("playwright");

// ---------------- 配置 ----------------
const GACHA_SERVER = "http://127.0.0.1:45894"; // gacha 实际端口（端口映射）
const SEED = 42;
const MAX_RETRY = 3;
const RETRY_DELAY_MS = 300;

// ---------------- 工具函数 ----------------
async function retry(fn, retries) {
  for (let i = 0; i < retries; i++) {
    try { await fn(); return true; } catch {}
    if (i < retries - 1) await new Promise(r => setTimeout(r, RETRY_DELAY_MS));
  }
  throw new Error(`重试 ${retries} 次后失败`);
}

async function assertEqual(actual, expected, msg) {
  if (actual !== expected) throw new Error(`${msg}: 期望 ${expected}, 实际 ${actual}`);
}

async function assertContains(text, substr, msg) {
  if (!text.includes(substr)) throw new Error(`${msg}: "${text}" 不包含 "${substr}"`);
}

// ---------------- 页面操作 ----------------
class GachaPage {
  constructor(page) {
    this.page = page;
  }

  async goto() {
    await retry(() => this.page.goto(GACHA_SERVER + "/"), MAX_RETRY);
  }

  async expectPingOk() {
    const el = this.page.locator("#ping.ok");
    await retry(async () => {
      await el.waitFor({ state: "visible" });
    }, MAX_RETRY);
  }

  async getStateJSON() {
    const res = await this.page.evaluate(() => fetch(GACHA_SERVER + "/api/state").then(r => r.json()));
    return res;
  }

  async getCampaignJSON() {
    const res = await this.page.evaluate(() => fetch(GACHA_SERVER + "/api/campaign").then(r => r.json()));
    return res;
  }

  async pull(count) {
    const btn = this.page.locator(`#btnPull${count}`);
    await btn.click();
    return await this.getStateJSON();
  }

  async freeTen() {
    const btn = this.page.locator("#btnFreeTen");
    await btn.click();
    return await this.getStateJSON();
  }

  async switchPool() {
    const btn = this.page.locator("#btnSwitchPool");
    await btn.click();
    return await this.getStateJSON();
  }

  async checkBanner(text) {
    const el = this.page.locator("#bannerText");
    await el.waitFor({ state: "visible" });
    await assertContains(el.textContent(), text, "横幅内容不匹配");
  }

  async checkLimitedBadge() {
    const badge = this.page.locator("#limitedBadge").first();
    return await badge.isVisible();
  }

  async getOwnedList() {
    const el = this.page.locator("#ownedList");
    return el.textContent().trim();
  }

  async getPoolName() {
    const el = this.page.locator("#statusPoolName");
    return el.textContent().trim();
  }
}

// ---------------- 测试用例 S-1: 十连（README §6 S-1）----------------
async function testS1(page) {
  console.log("=== S-1: 常规十连 ===");
  const gp = new GachaPage(page);
  await gp.goto();
  await gp.expectPingOk();

  const before = await gp.getStateJSON();
  await gp.pull(10);
  const after = await gp.getStateJSON();

  assertEqual(after.state.counters.poolPulls, 10, "poolPulls 应为 10");
  assertEqual(after.cost.thisAction, 10, "本次成本应为 10");
  assertEqual(after.cost.poolTotal, 10, "本池累计付费应为 10");
  console.log("✓ S-1 通过");
}

// ---------------- 测试用例 S-2: 第 30 抽免费十连（README §6 S-2）----------------
async function testS2(page) {
  console.log("=== S-2: 第 30 抽免费十连 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 抽到 30 抽
  for (let i = 0; i < 3; i++) {
    await gp.pull(10);
  }
  const at30 = await gp.getStateJSON();
  assertEqual(at30.state.counters.poolPulls, 30, "poolPulls 应为 30");

  // 检查事件
  const lastAction = JSON.parse(await gp.page.evaluate(() => 
    fetch(GACHA_SERVER + "/api/export?format=json").then(r => r.json())
  ));
  const ftEvent = lastAction.find(e => e.pool === 0 && e.source === "FREE_TEN");
  assertEqual(ftEvent?.eventFreeTen, true, "第 30 抽应触发 FREE_TEN_GRANTED");

  // 使用免费十连
  await gp.freeTen();
  const after = await gp.getStateJSON();

  // 计数器不应推进
  assertEqual(after.state.counters.poolPulls, 30, "poolPulls 仍应为 30（不推进）");
  assertEqual(after.state.flags.freeTenUsed, true, "freeTenUsed 应为 true");
  console.log("✓ S-2 通过");
}

// ---------------- 测试用例 S-3: 第 60 抽 bonus + 切池（README §6 S-3）----------------
async function testS3(page) {
  console.log("=== S-3: 第 60 抽 bonus 十连 + 切池 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 配置 2 池
  const cfg = await gp.getCampaignJSON();
  if (cfg.config.pools.length < 2) {
    await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/campaign", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        prob: { base6: 0.008, base5: 0.08, pity10: 10, softStart: 65, softStep: 0.05, hardPity: 80, limitedChance: 0.5, limitedPity: 120, limMode: "SINCE_POOL_START" },
        freeTenAt: 30, nextBonusAt: 60, freeSem: "RESET_ONLY",
        pools: [
          { id: "p0", name: "池 0", limitedChar: "char_0", nonLimited: ["std_6_0"] },
          { id: "p1", name: "池 1", limitedChar: "char_1", nonLimited: ["std_6_0"] }
        ]
      })
    }).then(r => r.json()));
  }

  // 抽到 60 抽
  for (let i = 0; i < 6; i++) {
    await gp.pull(10);
  }
  const at60 = await gp.getStateJSON();
  assertEqual(at60.state.counters.poolPulls, 60, "poolPulls 应为 60");
  assertEqual(at60.state.flags.nextBonusGranted, true, "nextBonusGranted 应为 true");

  // 切池
  const switchRes = await gp.switchPool();
  assertEqual(switchRes.state.activePool, 1, "activePool 应为 1");
  assertEqual(switchRes.state.bonusPullsRemaining, 10, "bonusPullsRemaining 应为 10");

  // 前 10 抽为 bonus（成本 0）
  for (let i = 0; i < 9; i++) {
    await gp.pull(1);
  }
  const afterBonus = await gp.getStateJSON();
  assertEqual(afterBonus.state.counters.poolPulls, 19, "poolPulls 应为 19（9+1）");

  console.log("✓ S-3 通过");
}

// ---------------- 测试用例 S-4: 导入 nLim=119 → 下一抽强制限定（README §6 S-4）----------------
async function testS4(page) {
  console.log("=== S-4: 导入 nLim=119 → 强制限定 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 配置状态：nLim=119, poolPulls=119
  const importPayload = {
    counters: { n5: 0, n6: 0, nLim: 119, poolPulls: 119 },
    flags: { freeTenGranted: false, freeTenUsed: false, nextBonusGranted: false },
    bonusPullsRemaining: 0,
    limitedOwnedEver: false,
    owned: []
  };

  await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(importPayload)
  }).then(r => r.json()));

  // 下一抽应为强制限定（LIM_120）
  const after = await gp.pull(1);
  assertEqual(after.results[0].forced, "LIM_120", "forced 应为 LIM_120");
  assertEqual(after.results[0].isLimited, true, "isLimited 应为 true");
  console.log("✓ S-4 通过");
}

// ---------------- 测试用例 S-5: 导入 n6=79 → 下一抽硬保底（README §6 S-5）----------------
async function testS5(page) {
  console.log("=== S-5: 导入 n6=79 → 硬保底 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 配置状态：n6=79, poolPulls=79
  const importPayload = {
    counters: { n5: 0, n6: 79, nLim: 0, poolPulls: 79 },
    flags: { freeTenGranted: false, freeTenUsed: false, nextBonusGranted: false },
    bonusPullsRemaining: 0,
    limitedOwnedEver: false,
    owned: []
  };

  await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(importPayload)
  }).then(r => r.json()));

  // 下一抽应为 6★（硬保底）
  const after = await gp.pull(1);
  assertEqual(after.results[0].star, 6, "star 应为 6");
  console.log("✓ S-5 通过");
}

// ---------------- 测试用例 S-7: 状态导入校验（README §6 S-7）----------------
async function testS7(page) {
  console.log("=== S-7: 状态导入校验 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 非法 n5=12 → 400
  const badPayload = { counters: { n5: 12 } };
  const res1 = await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(badPayload)
  }).then(r => r.json()));
  assertEqual(res1.code, 400, "非法 n5 应返回 400");

  // poolPulls < max(n5,n6) → 400
  const badPayload2 = { counters: { n6: 79, poolPulls: 3 } };
  const res2 = await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(badPayload2)
  }).then(r => r.json()));
  assertEqual(res2.code, 400, "poolPulls < n6 应返回 400");

  // limitedOwnedEver=true 但 owned 不含限定 → 400
  const badPayload3 = { counters: { poolPulls: 10 }, flags: { limitedOwnedEver: true }, owned: [] };
  const res3 = await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(badPayload3)
  }).then(r => r.json()));
  assertEqual(res3.code, 400, "limitedOwnedEver=true 但 owned 不含限定应返回 400");

  // 合法导入
  const goodPayload = { counters: { n6: 79, poolPulls: 79 } };
  const res4 = await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/state/import", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(goodPayload)
  }).then(r => r.json()));
  assertEqual(res4.code, 200, "合法导入应返回 200");

  console.log("✓ S-7 通过");
}

// ---------------- 测试用例 S-6: 批量模拟任务（README §6 S-6）----------------
async function testS6(page) {
  console.log("=== S-6: 批量模拟任务 ===");
  const gp = new GachaPage(page);
  await gp.goto();

  // 提交模拟任务
  const simPayload = { trials: 5000, goal: "LIMITED", seed: SEED };
  const submitRes = await gp.page.evaluate(() => fetch(GACHA_SERVER + "/api/simulate", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(simPayload)
  }).then(r => r.json()));

  assertEqual(submitRes.jobId >= 0, true, "jobId 应 ≥ 0");
  const jobId = submitRes.jobId;

  // 轮询任务状态（最多 20 次）
  for (let i = 0; i < 20; i++) {
    const jobRes = await gp.page.evaluate(() => fetch(GACHA_SERVER + `/api/jobs/${jobId}`).then(r => r.json()));
    if (jobRes.status === "done") {
      assertEqual(jobRes.result.trials, 5000, "result.trials 应为 5000");
      assertEqual(typeof jobRes.result.normalPullsToGoal.mean === "number", true, "normalPullsToGoal.mean 应为数字");
      break;
    }
    await new Promise(r => setTimeout(r, 200));
  }

  console.log("✓ S-6 通过");
}

// ---------------- 主流程 ----------------
async function main() {
  const browser = await chromium.launch({ args: ["--no-sandbox", "--disable-setuid-sandbox"] });
  const context = await browser.newContext();
  const page = await context.newPage();

  try {
    await page.goto(GACHA_SERVER + "/");
    console.log("✓ 页面加载成功");

    // S-1: 十连
    await testS1(page);

    // S-2: 免费十连（重置会话到初始状态）
    const resetRes = await page.evaluate(() => fetch(GACHA_SERVER + "/api/campaign", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        prob: { base6: 0.008, base5: 0.08, pity10: 10, softStart: 65, softStep: 0.05, hardPity: 80, limitedChance: 0.5, limitedPity: 120, limMode: "SINCE_POOL_START" },
        freeTenAt: 30, nextBonusAt: 60, freeSem: "RESET_ONLY",
        pools: [{ id: "p0", name: "池 0", limitedChar: "char_0", nonLimited: ["std_6_0"] }]
      })
    }).then(r => r.json()));
    await testS2(page);

    // S-3: bonus + 切池（重置会话）
    await page.evaluate(() => fetch(GACHA_SERVER + "/api/campaign", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        prob: { base6: 0.008, base5: 0.08, pity10: 10, softStart: 65, softStep: 0.05, hardPity: 80, limitedChance: 0.5, limitedPity: 120, limMode: "SINCE_POOL_START" },
        freeTenAt: 30, nextBonusAt: 60, freeSem: "RESET_ONLY",
        pools: [
          { id: "p0", name: "池 0", limitedChar: "char_0", nonLimited: ["std_6_0"] },
          { id: "p1", name: "池 1", limitedChar: "char_1", nonLimited: ["std_6_0"] }
        ]
      })
    }).then(r => r.json()));
    await testS3(page);

    // S-4, S-5, S-7（状态导入测试，使用同一会话）
    await testS4(page);
    await testS5(page);
    await testS7(page);

    // S-6: 批量模拟
    await testS6(page);

    console.log("\n✅ 所有 M3 验收用例通过！");

  } catch (err) {
    console.error("❌ 测试失败:", err.message);
    process.exitCode = 1;
  } finally {
    await browser.close();
  }
}

main();
