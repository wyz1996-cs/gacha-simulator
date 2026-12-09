#pragma once
// API JSON 序列化与配置解析/校验（README §4.5 / §5）。header-only。
#include "core/config.hpp"
#include "service/session.hpp"
#include <nlohmann/json.hpp>
#include <optional>

namespace gacha::web {

using nlohmann::json;

inline int starInt(gacha::Star s) { return s == gacha::Star::S4 ? 4 : s == gacha::Star::S5 ? 5 : 6; }
inline const char* forceStr(gacha::Force f) {
  switch (f) {
    case gacha::Force::PITY_10: return "PITY_10";
    case gacha::Force::HARD_6: return "HARD_6";
    case gacha::Force::LIM_120: return "LIM_120";
    default: return "NONE";
  }
}
inline const char* sourceStr(gacha::Source s) {
  switch (s) {
    case gacha::Source::FREE_TEN: return "FREE_TEN";
    case gacha::Source::NEXT_BONUS: return "NEXT_BONUS";
    default: return "NORMAL";
  }
}

inline json outcomeToJson(const gacha::Outcome& o) {
  return {{"seqInPool", o.seqInPool}, {"star", starInt(o.star)}, {"charId", o.charId},
          {"isLimited", o.isLimited}, {"forced", forceStr(o.forced)}, {"source", sourceStr(o.source)}};
}

inline json eventsFromResults(const std::vector<gacha::Outcome>& rs) {
  json ev = json::array();
  for (const auto& o : rs) {
    if (o.eventFreeTen) ev.push_back("FREE_TEN_GRANTED");
    if (o.eventNextBonus) ev.push_back("NEXT_BONUS_GRANTED");
  }
  return ev;
}

inline json snapshotToJson(const gacha::service::StateSnapshot& s) {
  return {
      {"activePool", s.activePool},
      {"pool", {{"id", s.poolId}, {"name", s.poolName}, {"limitedChar", s.limitedChar}}},
      {"counters", {{"n5", s.n5}, {"n6", s.n6}, {"nLim", s.nLim}, {"poolPulls", s.poolPulls}}},
      {"flags", {{"freeTenGranted", s.freeTenGranted}, {"freeTenUsed", s.freeTenUsed},
                 {"nextBonusGranted", s.nextBonusGranted}}},
      {"bonusPullsRemaining", s.bonusPullsRemaining},
      {"limitedOwnedEver", s.limitedOwnedEver},
      {"paidPulls", s.paidPulls},
      {"owned", s.owned},
  };
}

inline json actionToJson(const gacha::service::ActionResponse& r) {
  json results = json::array();
  for (const auto& o : r.results) results.push_back(outcomeToJson(o));
  json j;
  j["results"] = std::move(results);
  j["events"] = eventsFromResults(r.results);
  j["state"] = snapshotToJson(r.state);
  j["cost"] = {{"thisAction", r.costThisAction}, {"poolTotal", r.state.paidPulls}};
  return j;
}

inline json campaignToJson(const gacha::CampaignConfig& cfg) {
  json pools = json::array();
  for (const auto& p : cfg.pools) {
    pools.push_back({{"id", p.id}, {"name", p.name}, {"limitedChar", p.limitedChar},
                     {"nonLimited", p.nonLimited}});
  }
  const auto& P = cfg.prob;
  return {
      {"prob",
       {{"base6", P.base6}, {"base5", P.base5}, {"pity10", P.pity10},
        {"softStart", P.softStart}, {"softStep", P.softStep}, {"hardPity", P.hardPity},
        {"limitedChance", P.limitedChance}, {"limitedPity", P.limitedPity},
        {"limMode", P.limMode == gacha::ProbConfig::LimMode::ROLLING ? "ROLLING" : "SINCE_POOL_START"}}},
      {"freeTenAt", cfg.freeTenAt},
      {"nextBonusAt", cfg.nextBonusAt},
      {"freeSem", cfg.freeSem == gacha::CampaignConfig::FreeSem::ISOLATED ? "ISOLATED" : "RESET_ONLY"},
      {"pools", std::move(pools)},
  };
}

// ---------------- 解析与校验（README §5.1 / §5.2） ----------------

namespace detail {
inline bool getDouble(const json& j, const char* k, double& out) {
  if (!j.contains(k)) return true;
  if (!j[k].is_number()) return false;
  out = j[k].get<double>();
  return true;
}
inline bool getInt(const json& j, const char* k, int& out) {
  if (!j.contains(k)) return true;
  if (!j[k].is_number_integer()) return false;
  out = j[k].get<int>();
  return true;
}
inline bool getBool(const json& j, const char* k, bool& out) {
  if (!j.contains(k)) return true;
  if (!j[k].is_boolean()) return false;
  out = j[k].get<bool>();
  return true;
}
// optional 重载（状态导入：字段缺省保持原值）
inline bool getInt(const json& j, const char* k, std::optional<int>& out) {
  if (!j.contains(k)) return true;
  int v{};
  if (!getInt(j, k, v)) return false;
  out = v;
  return true;
}
inline bool getBool(const json& j, const char* k, std::optional<bool>& out) {
  if (!j.contains(k)) return true;
  bool v{};
  if (!getBool(j, k, v)) return false;
  out = v;
  return true;
}
inline bool getStr(const json& j, const char* k, std::string& out) {
  if (!j.contains(k)) return true;
  if (!j[k].is_string()) return false;
  out = j[k].get<std::string>();
  return true;
}

inline bool parseProb(const json& P, gacha::ProbConfig& p, std::string& err) {
  double base6 = p.base6, base5 = p.base5, softStep = p.softStep, limitedChance = p.limitedChance;
  int pity10 = p.pity10, softStart = p.softStart, hardPity = p.hardPity, limitedPity = p.limitedPity;
  std::string limMode;
  if (!getDouble(P, "base6", base6)) { err = "prob.base6"; return false; }
  if (!getDouble(P, "base5", base5)) { err = "prob.base5"; return false; }
  if (!getInt(P, "pity10", pity10)) { err = "prob.pity10"; return false; }
  if (!getInt(P, "softStart", softStart)) { err = "prob.softStart"; return false; }
  if (!getDouble(P, "softStep", softStep)) { err = "prob.softStep"; return false; }
  if (!getInt(P, "hardPity", hardPity)) { err = "prob.hardPity"; return false; }
  if (!getDouble(P, "limitedChance", limitedChance)) { err = "prob.limitedChance"; return false; }
  if (!getInt(P, "limitedPity", limitedPity)) { err = "prob.limitedPity"; return false; }
  if (P.contains("limMode")) {
    if (!getStr(P, "limMode", limMode)) { err = "prob.limMode"; return false; }
  } else {
    limMode = p.limMode == gacha::ProbConfig::LimMode::ROLLING ? "ROLLING" : "SINCE_POOL_START";
  }
  if (!(base6 > 0 && base6 < 1)) { err = "prob.base6: 必须在 (0,1)"; return false; }
  if (!(base5 > 0 && base5 < 1 - base6)) { err = "prob.base5: 必须在 (0, 1-base6)"; return false; }
  if (pity10 < 2) { err = "prob.pity10: 必须 ≥ 2"; return false; }
  if (softStep <= 0) { err = "prob.softStep: 必须 > 0"; return false; }
  if (hardPity < 2) { err = "prob.hardPity: 必须 ≥ 2"; return false; }
  if (softStart < 0 || softStart >= hardPity) { err = "prob.softStart: 必须在 [0, hardPity)"; return false; }
  if (!(limitedChance >= 0 && limitedChance <= 1)) { err = "prob.limitedChance: 必须在 [0,1]"; return false; }
  if (limitedPity < 2) { err = "prob.limitedPity: 必须 ≥ 2"; return false; }
  p.base6 = base6; p.base5 = base5; p.pity10 = pity10; p.softStart = softStart;
  p.softStep = softStep; p.hardPity = hardPity; p.limitedChance = limitedChance;
  p.limitedPity = limitedPity;
  if (limMode == "ROLLING") p.limMode = gacha::ProbConfig::LimMode::ROLLING;
  else if (limMode == "SINCE_POOL_START") p.limMode = gacha::ProbConfig::LimMode::SINCE_POOL_START;
  else { err = "prob.limMode: 必须为 SINCE_POOL_START 或 ROLLING"; return false; }
  return true;
}

inline bool parsePools(const json& arr, std::vector<gacha::Pool>& pools, std::string& err) {
  if (!arr.is_array() || arr.empty()) { err = "pools: 必须为非空数组"; return false; }
  pools.clear();
  for (std::size_t i = 0; i < arr.size(); ++i) {
    const auto& e = arr[i];
    if (!e.is_object()) { err = "pools[" + std::to_string(i) + "]"; return false; }
    gacha::Pool p;
    std::string id, name, limitedChar;
    if (!getStr(e, "id", id)) { err = "pools[" + std::to_string(i) + "].id"; return false; }
    if (!getStr(e, "name", name)) { err = "pools[" + std::to_string(i) + "].name"; return false; }
    if (!getStr(e, "limitedChar", limitedChar)) { err = "pools[" + std::to_string(i) + "].limitedChar"; return false; }
    if (id.empty() || limitedChar.empty()) { err = "pools[" + std::to_string(i) + "]: id/limitedChar 不能为空"; return false; }
    p.id = id;
    p.name = name;
    p.limitedChar = limitedChar;
    if (e.contains("nonLimited")) {
      if (!e["nonLimited"].is_array()) { err = "pools[" + std::to_string(i) + "].nonLimited"; return false; }
      for (const auto& c : e["nonLimited"]) {
        if (!c.is_string()) { err = "pools[" + std::to_string(i) + "].nonLimited: 必须为字符串数组"; return false; }
        p.nonLimited.push_back(c.get<std::string>());
      }
    }
    pools.push_back(std::move(p));
  }
  return true;
}

} // namespace detail

// 解析并校验完整 CampaignConfig（POST /api/campaign）。
inline bool campaignFromJson(const json& j, gacha::CampaignConfig& out, std::string& err) {
  if (!j.is_object()) { err = "body 必须为 JSON 对象"; return false; }
  gacha::CampaignConfig cfg;
  const auto P = j.contains("prob") ? j["prob"] : json::object();
  if (P.is_object()) {
    if (!detail::parseProb(P, cfg.prob, err)) return false;
  } else {
    err = "prob: 必须为对象";
    return false;
  }
  int freeTenAt = cfg.freeTenAt, nextBonusAt = cfg.nextBonusAt;
  std::string freeSem;
  if (!detail::getInt(j, "freeTenAt", freeTenAt)) { err = "freeTenAt"; return false; }
  if (!detail::getInt(j, "nextBonusAt", nextBonusAt)) { err = "nextBonusAt"; return false; }
  if (j.contains("freeSem")) {
    if (!detail::getStr(j, "freeSem", freeSem)) { err = "freeSem"; return false; }
  } else {
    freeSem = "RESET_ONLY";
  }
  if (freeTenAt < 1) { err = "freeTenAt: 必须 ≥ 1"; return false; }
  if (nextBonusAt < 1) { err = "nextBonusAt: 必须 ≥ 1"; return false; }
  if (freeSem == "ISOLATED") cfg.freeSem = gacha::CampaignConfig::FreeSem::ISOLATED;
  else if (freeSem == "RESET_ONLY") cfg.freeSem = gacha::CampaignConfig::FreeSem::RESET_ONLY;
  else { err = "freeSem: 必须为 RESET_ONLY 或 ISOLATED"; return false; }
  cfg.freeTenAt = freeTenAt;
  cfg.nextBonusAt = nextBonusAt;
  if (!j.contains("pools")) { err = "pools: 缺失"; return false; }
  if (!detail::parsePools(j["pools"], cfg.pools, err)) return false;
  out = std::move(cfg);
  return true;
}

// 解析状态导入（POST /api/state/import）；仅类型检查，范围校验在 Session。
inline bool stateImportFromJson(const json& j, gacha::service::StateImport& imp, std::string& err) {
  if (!j.is_object()) { err = "body 必须为 JSON 对象"; return false; }
  auto fail = [&](const std::string& f) { err = f + ": 类型错误"; return false; };
  if (j.contains("counters")) {
    const auto& c = j["counters"];
    if (!c.is_object()) return fail("counters");
    if (!detail::getInt(c, "n5", imp.n5)) return fail("counters.n5");
    if (!detail::getInt(c, "n6", imp.n6)) return fail("counters.n6");
    if (!detail::getInt(c, "nLim", imp.nLim)) return fail("counters.nLim");
    if (!detail::getInt(c, "poolPulls", imp.poolPulls)) return fail("counters.poolPulls");
  }
  if (j.contains("flags")) {
    const auto& f = j["flags"];
    if (!f.is_object()) return fail("flags");
    if (!detail::getBool(f, "freeTenGranted", imp.freeTenGranted)) return fail("flags.freeTenGranted");
    if (!detail::getBool(f, "freeTenUsed", imp.freeTenUsed)) return fail("flags.freeTenUsed");
    if (!detail::getBool(f, "nextBonusGranted", imp.nextBonusGranted)) return fail("flags.nextBonusGranted");
  }
  if (!detail::getInt(j, "bonusPullsRemaining", imp.bonusPullsRemaining)) return fail("bonusPullsRemaining");
  if (!detail::getBool(j, "limitedOwnedEver", imp.limitedOwnedEver)) return fail("limitedOwnedEver");
  if (j.contains("owned")) {
    if (!j["owned"].is_array()) return fail("owned");
    std::vector<std::string> owned;
    for (const auto& c : j["owned"]) {
      if (!c.is_string()) return fail("owned");
      owned.push_back(c.get<std::string>());
    }
    imp.owned = std::move(owned);
  }
  return true;
}

} // namespace gacha::web
