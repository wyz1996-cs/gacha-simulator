/* 卡池抽卡模拟器 — M3 Web UI（README §4.6）。原生 JS，零构建、零外部资产。 */
"use strict";

// ---------------- 全局状态 ----------------
const state = {
  campaign: null, // GET /api/campaign：{config, activePool, seed, pools:[StateSnapshot]}
  log: [],        // 会话日志（GET /api/export?format=json）
  lastAction: null, // 最近一次动作响应 {results, events, state, cost}
  viewPool: 0,   // 状态面板当前查看的池索引（默认 = activePool）
  busy: false,
};

const $ = (id) => document.getElementById(id);

const STAR_GLYPH = { 4: "☆", 5: "★", 6: "✦" };
const SOURCE_LABEL = { NORMAL: "普通", FREE_TEN: "免费十连", NEXT_BONUS: "下池bonus" };
const FORCED_LABEL = { NONE: "—", PITY_10: "10抽保底", HARD_6: "硬保底", LIM_120: "大保底" };
const LOG_RENDER_CAP = 500;

class ApiError extends Error {
  constructor(status, message) { super(message); this.status = status; }
}

async function api(path, body) {
  const opt = body !== undefined
    ? { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) }
    : {};
  let r;
  try { r = await fetch(path, opt); } catch { throw new ApiError(0, "无法连接服务器"); }
  let data = null;
  try { data = await r.json(); } catch { /* 非 JSON 响应 */ }
  if (!r.ok) throw new ApiError(r.status, (data && data.error) || `HTTP ${r.status}`);
  return data;
}

function toast(msg, isErr) {
  const el = document.createElement("div");
  el.className = "toast" + (isErr ? " err" : "");
  el.textContent = msg;
  $("toastStack").appendChild(el);
  setTimeout(() => el.remove(), isErr ? 6000 : 4000);
}

function showBanner(text) {
  $("bannerText").textContent = text;
  $("banner").classList.remove("hidden");
}

// ---------------- 数据加载 ----------------
async function loadCampaign() {
  state.campaign = await api("/api/campaign");
  state.viewPool = state.campaign.activePool;
}

async function loadLog() {
  const arr = await api("/api/export?format=json");
  state.log = Array.isArray(arr) ? arr : [];
}

// ---------------- 渲染 ----------------
function renderAll() {
  renderTopBar();
  renderStatusPanel();
  renderCards();
  renderLog();
}

function renderTopBar() {
  const c = state.campaign;
  if (!c) return;
  const sel = $("poolSelect");
  sel.innerHTML = "";
  c.config.pools.forEach((p, i) => {
    const o = document.createElement("option");
    o.value = String(i);
    o.textContent = `${p.name}${i === c.activePool ? "（当前）" : "（归档）"}`;
    sel.appendChild(o);
  });
  sel.value = String(state.viewPool);
  $("poolIndex").textContent = `(${c.activePool + 1}/${c.config.pools.length})`;
  $("seedVal").textContent = c.seed;
  $("btnSwitchPool").disabled = state.busy || c.activePool >= c.config.pools.length - 1;
}

function curSnapshot() {
  const c = state.campaign;
  return c.pools[state.viewPool];
}

function renderStatusPanel() {
  const c = state.campaign;
  if (!c) return;
  const s = curSnapshot();
  const P = c.config.prob;
  const isActive = state.viewPool === c.activePool;

  $("statusPoolName").textContent = `${s.pool.name}${isActive ? "" : "（归档）"}` +
    ` · 限定: ${s.pool.limitedChar}`;
  $("archiveNote").classList.toggle("hidden", isActive);
  if (!isActive) {
    $("archiveActiveName").textContent = c.config.pools[c.activePool].name;
  }

  // n5 / pity10
  setBar("fillN5", s.counters.n5, P.pity10, "");
  $("valN5").textContent = `${s.counters.n5}/${P.pity10}`;

  // n6 / hardPity（软保/硬保变色，刻度随配置）
  const n6cls = s.counters.n6 >= P.hardPity ? "hard" : s.counters.n6 >= P.softStart ? "soft" : "";
  setBar("fillN6", s.counters.n6, P.hardPity, n6cls);
  $("tickSoft").style.left = `${(100 * P.softStart) / P.hardPity}%`;
  $("valN6").textContent = `${s.counters.n6}/${P.hardPity}`;

  // nLim / limitedPity（已达成 → 金色）
  setBar("fillNLim", s.counters.nLim, P.limitedPity, s.limitedOwnedEver ? "limited" : "");
  $("valNLim").textContent = `${s.counters.nLim}/${P.limitedPity}`;

  // poolPulls + 30/60 奖励点
  $("valPoolPulls").textContent = String(s.counters.poolPulls);
  const ftOn = s.flags.freeTenGranted, nbOn = s.flags.nextBonusGranted;
  $("dotFreeTen").innerHTML = dotChip(c.config.freeTenAt, ftOn, "免费十连");
  $("dotBonus").innerHTML = dotChip(c.config.nextBonusAt, nbOn, "下池 bonus 十连");

  // bonus 票 / 限定达成 / 成本 / 持有角色
  $("valBonusRem").textContent = s.bonusPullsRemaining > 0 ? `${s.bonusPullsRemaining} 抽` : "无";
  $("limitedBadge").classList.toggle("hidden", !s.limitedOwnedEver);
  $("valPaidPulls").textContent = String(s.paidPulls ?? 0);

  const owned = $("ownedList");
  owned.innerHTML = "";
  if (!s.owned.length) {
    const m = document.createElement("span");
    m.className = "muted";
    m.textContent = "（无）";
    owned.appendChild(m);
  } else {
    for (const id of s.owned) {
      const chip = document.createElement("span");
      chip.className = "chip" + (id === s.pool.limitedChar ? " limited" : "");
      chip.textContent = id;
      owned.appendChild(chip);
    }
  }

  // 按钮可用性（操作只作用于当前池）
  const pullDisabled = state.busy || !isActive;
  $("btnPull1").disabled = pullDisabled;
  $("btnPull10").disabled = pullDisabled;
  $("btnFreeTen").disabled = pullDisabled || !s.flags.freeTenGranted || s.flags.freeTenUsed;
}

function setBar(fillId, value, max, extraCls) {
  const el = $(fillId);
  el.style.width = `${Math.max(0, Math.min(100, (100 * value) / max))}%`;
  el.className = "fill" + (extraCls ? ` ${extraCls}` : "");
}

function dotChip(n, on, title) {
  const span = document.createElement("span");
  span.className = "dotlbl" + (on ? "" : " off");
  span.title = `${title}（第 ${n} 抽）：${on ? "已发放" : "未发放"}`;
  span.textContent = `${n} ${on ? "✓" : "○"}`;
  return span.outerHTML;
}

function renderCards() {
  const box = $("resultCards");
  box.innerHTML = "";
  const la = state.lastAction;
  if (!la) {
    $("lastActionMeta").textContent = "（尚无动作）";
    return;
  }
  $("lastActionMeta").textContent =
    `${la.results.length} 抽 · 本次成本 ${la.cost.thisAction} · 本池累计付费 ${la.cost.poolTotal}`;
  for (const o of la.results) {
    const card = document.createElement("div");
    card.className = `card s${o.star}` + (o.isLimited ? " limited" : "");
    const glyph = document.createElement("span");
    glyph.className = "glyph";
    glyph.textContent = STAR_GLYPH[o.star] || "?";
    const cid = document.createElement("span");
    cid.className = "charid";
    cid.textContent = o.charId;
    card.appendChild(glyph);
    card.appendChild(cid);
    if (o.forced !== "NONE") {
      const b = document.createElement("span");
      b.className = "badge";
      b.textContent = FORCED_LABEL[o.forced] || o.forced;
      card.appendChild(b);
    }
    box.appendChild(card);
  }
}

function renderLog() {
  const tbody = $("logBody");
  const fStar = $("fStar").value, fSource = $("fSource").value, fForced = $("fForced").value;
  const rows = state.log
    .map((o, i) => ({ o, i }))
    .filter(({ o }) =>
      (!fStar || String(o.star) === fStar) &&
      (!fSource || o.source === fSource) &&
      (!fForced || o.forced === fForced))
    .reverse(); // 最新在前
  tbody.innerHTML = "";
  for (const { o, i } of rows.slice(0, LOG_RENDER_CAP)) {
    const tr = document.createElement("tr");
    const poolId = state.campaign ? (state.campaign.config.pools[o.pool]?.id ?? o.pool) : o.pool;
    tr.innerHTML =
      `<td>${i + 1}</td><td>${poolId}</td>` +
      `<td class="star${o.star}">${STAR_GLYPH[o.star] || "?"}${o.star}★</td>` +
      `<td>${o.charId || "—"}</td>` +
      `<td>${o.isLimited ? "✓" : "—"}</td>` +
      `<td>${FORCED_LABEL[o.forced] || o.forced}</td>` +
      `<td>${SOURCE_LABEL[o.source] || o.source}</td>`;
    tbody.appendChild(tr);
  }
  $("logCount").textContent = `共 ${state.log.length} 条` +
    (rows.length > LOG_RENDER_CAP ? `（仅显示最近 ${LOG_RENDER_CAP}）` : "");
}

// ---------------- 动作 ----------------
function setBusy(b) {
  state.busy = b;
  renderTopBar();
  renderStatusPanel();
}

async function doAction(fn, label) {
  if (state.busy) return;
  setBusy(true);
  try {
    const prev = curActiveSnapshot();
    const resp = await fn();
    // 目标达成横幅（限定角色首次获得）
    if (prev && !prev.limitedOwnedEver && resp.state.limitedOwnedEver) {
      let text = `🎉 限定角色 ${resp.state.pool.limitedChar} 达成！本池普通抽 ${resp.state.counters.poolPulls}，付费成本 ${resp.state.paidPulls}`;
      if (state.campaign.activePool < state.campaign.config.pools.length - 1) {
        text += "。可切换到下一池继续。";
        const btn = $("btnSwitchPool");
        btn.classList.remove("pulse");
        void btn.offsetWidth; // 重启动画
        btn.classList.add("pulse");
      }
      showBanner(text);
    }
    for (const ev of resp.events || []) {
      if (ev === "FREE_TEN_GRANTED") toast(`第${state.campaign.config.freeTenAt}抽奖励：免费十连已发放`);
      else if (ev === "NEXT_BONUS_GRANTED") toast(`第${state.campaign.config.nextBonusAt}抽奖励：下池 bonus 十连已发放`);
    }
    applyActionResponse(resp, label);
  } catch (e) {
    toast(e.message || String(e), true);
  } finally {
    setBusy(false);
  }
}

function curActiveSnapshot() {
  return state.campaign.pools[state.campaign.activePool];
}

function applyActionResponse(resp, label) {
  const c = state.campaign;
  c.activePool = resp.state.activePool;
  c.pools[c.activePool] = resp.state;
  state.viewPool = c.activePool;
  for (const o of resp.results) state.log.push({ ...o, pool: c.activePool });
  state.lastAction = { results: resp.results, events: resp.events, cost: resp.cost };
  renderAll();
}

async function doPull(count) {
  await doAction(() => api("/api/pull", { count }), `pull${count}`);
}

async function doFreeTen() {
  await doAction(() => api("/api/free-ten"), "free-ten");
}

async function doSwitchPool() {
  await doAction(() => api("/api/switch-pool", {}), "switch-pool");
}

// ---------------- 状态导入校验（README §5.2 / §3.1，本地先行） ----------------
function validateStateImport(imp, cur) {
  const errors = [];
  if (typeof imp !== "object" || imp === null || Array.isArray(imp)) {
    return { ok: false, errors: ["body 必须为 JSON 对象"] };
  }
  if (imp.counters !== undefined) {
    if (typeof imp.counters !== "object" || imp.counters === null || Array.isArray(imp.counters)) {
      errors.push("counters: 必须为对象");
    } else {
      for (const k of ["n5", "n6", "nLim", "poolPulls"]) {
        if (imp.counters[k] !== undefined && (!Number.isInteger(imp.counters[k]) || imp.counters[k] < -1e9)) {
          errors.push(`counters.${k}: 必须为整数`);
        }
      }
    }
  }
  if (imp.flags !== undefined) {
    if (typeof imp.flags !== "object" || imp.flags === null || Array.isArray(imp.flags)) {
      errors.push("flags: 必须为对象");
    } else {
      for (const k of ["freeTenGranted", "freeTenUsed", "nextBonusGranted"]) {
        if (imp.flags[k] !== undefined && typeof imp.flags[k] !== "boolean") {
          errors.push(`flags.${k}: 必须为布尔值`);
        }
      }
    }
  }
  if (imp.bonusPullsRemaining !== undefined && !Number.isInteger(imp.bonusPullsRemaining)) {
    errors.push("bonusPullsRemaining: 必须为整数");
  }
  if (imp.limitedOwnedEver !== undefined && typeof imp.limitedOwnedEver !== "boolean") {
    errors.push("limitedOwnedEver: 必须为布尔值");
  }
  if (imp.owned !== undefined && (!Array.isArray(imp.owned) || imp.owned.some((x) => typeof x !== "string"))) {
    errors.push("owned: 必须为字符串数组");
  }
  if (errors.length) return { ok: false, errors };

  // 合并当前值后做范围校验（与服务端一致）
  const eff = {
    n5: imp.counters?.n5 ?? cur.counters.n5,
    n6: imp.counters?.n6 ?? cur.counters.n6,
    nLim: imp.counters?.nLim ?? cur.counters.nLim,
    poolPulls: imp.counters?.poolPulls ?? cur.counters.poolPulls,
    bonusRem: imp.bonusPullsRemaining ?? cur.bonusPullsRemaining,
    limitedOwnedEver: imp.limitedOwnedEver ?? cur.limitedOwnedEver,
    owned: imp.owned ? [...imp.owned] : [...cur.owned],
  };
  if (eff.n5 < 0 || eff.n5 > 9) errors.push("n5: 超出合法范围 [0,9]");
  if (eff.n6 < 0 || eff.n6 > 79) errors.push("n6: 超出合法范围 [0,79]");
  if (eff.nLim < 0 || eff.nLim > 120) errors.push("nLim: 超出合法范围 [0,120]");
  if (eff.nLim === 120 && !eff.limitedOwnedEver) errors.push("nLim: =120 时 limitedOwnedEver 必须为 true");
  if (eff.poolPulls < 0) errors.push("poolPulls: 不能为负");
  if (eff.poolPulls < Math.max(eff.n5, eff.n6, eff.nLim)) {
    errors.push(`poolPulls: 必须 ≥ max(n5,n6,nLim) = ${Math.max(eff.n5, eff.n6, eff.nLim)}`);
  }
  if (eff.bonusRem < 0 || eff.bonusRem > 10) errors.push("bonusPullsRemaining: 超出合法范围 [0,10]");
  if (eff.limitedOwnedEver && !eff.owned.includes(cur.pool.limitedChar)) {
    errors.push(`owned: limitedOwnedEver=true 时必须包含本池限定角色 ${cur.pool.limitedChar}`);
  }
  return { ok: errors.length === 0, errors };
}

// ---------------- 配置校验（README §5.1，与服务端 parseProb/parsePools 一致） ----------------
function validateConfig(cfg) {
  const e = [];
  if (typeof cfg !== "object" || cfg === null) return ["body 必须为 JSON 对象"];
  const P = cfg.prob;
  if (typeof P !== "object" || P === null) return ["prob: 必须为对象"];
  if (!(P.base6 > 0 && P.base6 < 1)) e.push("prob.base6: 必须在 (0,1)");
  if (!(P.base5 > 0 && P.base5 < 1 - P.base6)) e.push("prob.base5: 必须在 (0, 1-base6)");
  if (!Number.isInteger(P.pity10) || P.pity10 < 2) e.push("prob.pity10: 必须为 ≥2 的整数");
  if (!(P.softStep > 0)) e.push("prob.softStep: 必须 > 0");
  if (!Number.isInteger(P.hardPity) || P.hardPity < 2) e.push("prob.hardPity: 必须为 ≥2 的整数");
  if (!Number.isInteger(P.softStart) || P.softStart < 0 || P.softStart >= P.hardPity) {
    e.push("prob.softStart: 必须在 [0, hardPity)");
  }
  if (!(P.limitedChance >= 0 && P.limitedChance <= 1)) e.push("prob.limitedChance: 必须在 [0,1]");
  if (!Number.isInteger(P.limitedPity) || P.limitedPity < 2) e.push("prob.limitedPity: 必须为 ≥2 的整数");
  if (P.limMode !== "SINCE_POOL_START" && P.limMode !== "ROLLING") {
    e.push("prob.limMode: 必须为 SINCE_POOL_START 或 ROLLING");
  }
  if (!Number.isInteger(cfg.freeTenAt) || cfg.freeTenAt < 1) e.push("freeTenAt: 必须为 ≥1 的整数");
  if (!Number.isInteger(cfg.nextBonusAt) || cfg.nextBonusAt < 1) e.push("nextBonusAt: 必须为 ≥1 的整数");
  if (cfg.freeSem !== "RESET_ONLY" && cfg.freeSem !== "ISOLATED") {
    e.push("freeSem: 必须为 RESET_ONLY 或 ISOLATED");
  }
  if (!Array.isArray(cfg.pools) || cfg.pools.length === 0) {
    e.push("pools: 必须为非空数组");
  } else {
    cfg.pools.forEach((p, i) => {
      if (typeof p.id !== "string" || p.id === "") e.push(`pools[${i}].id: 不能为空`);
      if (typeof p.name !== "string") e.push(`pools[${i}].name: 必须为字符串`);
      if (typeof p.limitedChar !== "string" || p.limitedChar === "") {
        e.push(`pools[${i}].limitedChar: 不能为空`);
      }
      if (!Array.isArray(p.nonLimited) || p.nonLimited.some((x) => typeof x !== "string")) {
        e.push(`pools[${i}].nonLimited: 必须为字符串数组`);
      }
    });
  }
  return e;
}

// ---------------- 模态框：通用 ----------------
function openModal(id) { $(id).classList.remove("hidden"); }
function closeModal(id) { $(id).classList.add("hidden"); }

function switchTab(which, tab) {
  const isForm = tab === "form";
  $(which === "cfg" ? "cfgPaneForm" : "stPaneForm").classList.toggle("hidden", !isForm);
  $(which === "cfg" ? "cfgPaneJson" : "stPaneJson").classList.toggle("hidden", isForm);
  document.querySelectorAll(`.tab[data-modal="${which === "cfg" ? "config" : "state"}"]`).forEach((b) => {
    b.classList.toggle("active", b.dataset.tab === tab);
  });
}

function showModalErr(id, errors) {
  const el = $(id);
  if (errors && errors.length) {
    el.textContent = errors.join("\n");
    el.classList.remove("hidden");
  } else {
    el.classList.add("hidden");
  }
}

// ---------------- 模态框：配置编辑 ----------------
function openConfigModal() {
  const cfg = state.campaign.config;
  // prob 数值字段
  for (const k of ["base6", "base5", "pity10", "softStart", "softStep", "hardPity", "limitedChance", "limitedPity"]) {
    const el = document.querySelector(`#cfgForm [data-field="${k}"]`);
    if (el) el.value = String(cfg.prob[k]);
  }
  const limMode = document.querySelector('#cfgForm [data-field="limMode"]');
  limMode.value = cfg.prob.limMode;
  for (const k of ["freeTenAt", "nextBonusAt"]) {
    document.querySelector(`#cfgForm [data-field="${k}"]`).value = String(cfg[k]);
  }
  document.querySelector('#cfgForm [data-field="freeSem"]').value = cfg.freeSem;

  const box = $("cfgPools");
  box.innerHTML = "";
  for (const p of cfg.pools) addPoolRow(p.id, p.name, p.limitedChar, p.nonLimited.join(","));
  $("cfgJson").value = JSON.stringify(cfg, null, 2);
  showModalErr("cfgErr", null);
  switchTab("cfg", "form");
  openModal("modalConfig");
}

function addPoolRow(id, name, lim, non) {
  const box = $("cfgPools");
  const row = document.createElement("div");
  row.className = "pool-row";
  row.innerHTML =
    `<input type="text" data-pid placeholder="id" value="">` +
    `<input type="text" data-pname placeholder="名称" value="">` +
    `<input type="text" data-plim placeholder="限定角色" value="">` +
    `<input type="text" data-pnon placeholder="非限定6★，逗号分隔" value="">` +
    `<button type="button" class="del">删</button>`;
  row.querySelector("[data-pid]").value = id ?? "";
  row.querySelector("[data-pname]").value = name ?? "";
  row.querySelector("[data-plim]").value = lim ?? "";
  row.querySelector("[data-pnon]").value = non ?? "";
  row.querySelector(".del").addEventListener("click", () => row.remove());
  box.appendChild(row);
}

function configFromForm() {
  const num = (k) => {
    const el = document.querySelector(`#cfgForm [data-field="${k}"]`);
    const v = el.value.trim();
    if (v === "") throw new Error(`${k}: 必填`);
    const n = Number(v);
    if (!Number.isFinite(n)) throw new Error(`${k}: 非法数字`);
    return n;
  };
  const cfg = {
    prob: {
      base6: num("base6"), base5: num("base5"), pity10: num("pity10"),
      softStart: num("softStart"), softStep: num("softStep"), hardPity: num("hardPity"),
      limitedChance: num("limitedChance"), limitedPity: num("limitedPity"),
      limMode: document.querySelector('#cfgForm [data-field="limMode"]').value,
    },
    freeTenAt: num("freeTenAt"),
    nextBonusAt: num("nextBonusAt"),
    freeSem: document.querySelector('#cfgForm [data-field="freeSem"]').value,
    pools: [],
  };
  for (const row of document.querySelectorAll("#cfgPools .pool-row")) {
    const g = (sel) => row.querySelector(sel).value.trim();
    cfg.pools.push({
      id: g("[data-pid]"),
      name: g("[data-pname]") || g("[data-pid]"),
      limitedChar: g("[data-plim]"),
      nonLimited: g("[data-pnon]").split(/[,，\s]+/).map((s) => s.trim()).filter(Boolean),
    });
  }
  return cfg;
}

async function submitConfig() {
  let cfg;
  try {
    if (!$("cfgPaneJson").classList.contains("hidden")) {
      cfg = JSON.parse($("cfgJson").value);
    } else {
      cfg = configFromForm();
    }
  } catch (e) {
    showModalErr("cfgErr", [`解析失败: ${e.message}`]);
    return;
  }
  const errs = validateConfig(cfg);
  if (errs.length) { showModalErr("cfgErr", errs); return; }
  showModalErr("cfgErr", null);
  if (!confirm("提交将整体替换配置并重置当前会话（所有池状态与日志清空）。继续？")) return;
  try {
    await api("/api/campaign", cfg);
    state.log = [];
    state.lastAction = null;
    $("banner").classList.add("hidden");
    await loadCampaign();
    closeModal("modalConfig");
    renderAll();
    toast("配置已更新，会话已重置");
  } catch (e) {
    showModalErr("cfgErr", [e.message]);
  }
}

// ---------------- 模态框：状态导入/导出 ----------------
function currentStateImportJson() {
  const s = curActiveSnapshot();
  return {
    counters: { n5: s.counters.n5, n6: s.counters.n6, nLim: s.counters.nLim, poolPulls: s.counters.poolPulls },
    flags: { freeTenGranted: s.flags.freeTenGranted, freeTenUsed: s.flags.freeTenUsed, nextBonusGranted: s.flags.nextBonusGranted },
    bonusPullsRemaining: s.bonusPullsRemaining,
    limitedOwnedEver: s.limitedOwnedEver,
    owned: [...s.owned],
  };
}

function openStateModal() {
  const s = curActiveSnapshot();
  for (const el of document.querySelectorAll("#stForm [data-field]")) {
    if (el.dataset.field === "owned") {
      el.value = "";
      el.placeholder = s.owned.join(", ");
    } else {
      el.value = "";
      el.placeholder = String(s.counters[el.dataset.field] ?? s[el.dataset.field] ?? "当前值");
    }
  }
  for (const el of document.querySelectorAll("#stForm [data-flag]")) el.value = "";
  $("stJson").value = JSON.stringify(currentStateImportJson(), null, 2);
  showModalErr("stErr", null);
  switchTab("st", "form");
  openModal("modalState");
}

function stateImportFromForm() {
  const imp = {};
  const counters = {}, flags = {};
  for (const el of document.querySelectorAll("#stForm [data-field]")) {
    const k = el.dataset.field;
    const v = el.value.trim();
    if (v === "") continue;
    if (k === "owned") {
      imp.owned = v.split(/[,，\s]+/).map((s) => s.trim()).filter(Boolean);
      continue;
    }
    const n = Number(v);
    if (!Number.isInteger(n)) throw new Error(`${k}: 必须为整数`);
    if (k === "bonusPullsRemaining") imp.bonusPullsRemaining = n; // 顶层字段，非 counters
    else counters[k] = n;
  }
  for (const el of document.querySelectorAll("#stForm [data-flag]")) {
    const v = el.value;
    if (v === "") continue;
    flags[el.dataset.flag] = v === "true";
  }
  if (Object.keys(counters).length) imp.counters = counters;
  if (Object.keys(flags).length) imp.flags = flags;
  return imp;
}

async function submitStateImport() {
  let imp;
  try {
    if (!$("stPaneJson").classList.contains("hidden")) {
      imp = JSON.parse($("stJson").value);
    } else {
      imp = stateImportFromForm();
    }
  } catch (e) {
    showModalErr("stErr", [`解析失败: ${e.message}`]);
    return;
  }
  const cur = curActiveSnapshot();
  const v = validateStateImport(imp, cur);
  if (!v.ok) { showModalErr("stErr", v.errors); return; }
  showModalErr("stErr", null);
  try {
    const resp = await api("/api/state/import", imp);
    state.campaign.pools[state.campaign.activePool] = resp;
    state.viewPool = state.campaign.activePool;
    closeModal("modalState");
    renderAll();
    toast("状态已导入");
  } catch (e) {
    showModalErr("stErr", [e.message]);
  }
}

// ---------------- 导出下载 ----------------
async function download(path, filename) {
  const r = await fetch(path);
  if (!r.ok) throw new Error(`导出失败（HTTP ${r.status}）`);
  const blob = await r.blob();
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 5000);
}

// ---------------- 事件绑定 ----------------
function wireEvents() {
  $("btnPull1").addEventListener("click", () => doPull(1));
  $("btnPull10").addEventListener("click", () => doPull(10));
  $("btnFreeTen").addEventListener("click", doFreeTen);
  $("btnSwitchPool").addEventListener("click", doSwitchPool);
  $("bannerClose").addEventListener("click", () => $("banner").classList.add("hidden"));

  $("poolSelect").addEventListener("change", (e) => {
    state.viewPool = Number(e.target.value);
    renderStatusPanel();
  });

  for (const id of ["fStar", "fSource", "fForced"]) {
    $(id).addEventListener("change", renderLog);
  }

  $("btnExportJson").addEventListener("click", async () => {
    try { await download("/api/export?format=json", "gacha_log.json"); } catch (e) { toast(e.message, true); }
  });
  $("btnExportCsv").addEventListener("click", async () => {
    try { await download("/api/export?format=csv", "gacha_log.csv"); } catch (e) { toast(e.message, true); }
  });

  $("btnEditConfig").addEventListener("click", openConfigModal);
  $("btnEditState").addEventListener("click", openStateModal);
  $("btnAddPool").addEventListener("click", () => addPoolRow("", "", "", ""));
  $("btnSubmitConfig").addEventListener("click", submitConfig);
  $("btnSubmitState").addEventListener("click", submitStateImport);
  $("btnStateJsonFill").addEventListener("click", () => {
    $("stJson").value = JSON.stringify(currentStateImportJson(), null, 2);
  });

  for (const id of ["modalConfig", "modalState"]) {
    $(id).addEventListener("click", (e) => {
      if (e.target === $(id)) closeModal(id); // 点遮罩关闭
    });
  }
  document.querySelectorAll(".tab").forEach((b) => {
    b.addEventListener("click", () => switchTab(b.dataset.modal === "config" ? "cfg" : "st", b.dataset.tab));
  });
  document.addEventListener("keydown", (e) => {
    if (e.key === "Escape") { closeModal("modalConfig"); closeModal("modalState"); }
  });
}

// ---------------- 启动 ----------------
(async function boot() {
  wireEvents();
  try {
    await loadCampaign();
    await loadLog();
  } catch (e) {
    showBanner(`无法连接服务器：${e.message}。请确认 gacha --serve 已启动。`);
    $("banner").classList.remove("hidden");
    return;
  }
  renderAll();
})();
