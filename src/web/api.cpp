#include "web/api.hpp"
#include "web/json_io.hpp"

namespace gacha::web {

using nlohmann::json;
using service::JobManager;
using service::Session;

void registerApiRoutes(HttpServer& srv, Session& session, JobManager& jobs) {
  auto errResp = [](int code, const std::string& msg) {
    return HttpResponse{code, "application/json; charset=utf-8", json{{"error", msg}}.dump()};
  };
  auto okResp = [](json j) { return HttpResponse{200, "application/json; charset=utf-8", j.dump()}; };
  auto parseBody = [](const HttpRequest& r, std::string& err) -> json {
    try { return json::parse(r.body.empty() ? "{}" : r.body); }
    catch (const std::exception& e) { err = std::string("JSON 解析失败: ") + e.what(); return json(); }
  };

  srv.addRoute("GET", "/api/ping", [](const HttpRequest&) {
    return HttpResponse{200, "application/json", json{{"ok", true}}.dump()};
  });

  srv.addRoute("GET", "/api/campaign", [&](const HttpRequest&) {
    json pools = json::array();
    for (const auto& s : session.allPoolSnapshots()) pools.push_back(snapshotToJson(s));
    return okResp({{"config", campaignToJson(session.config())},
                   {"activePool", session.snapshot().activePool},
                   {"seed", session.rngSeed()},
                   {"pools", std::move(pools)}});
  });

  srv.addRoute("POST", "/api/campaign", [&](const HttpRequest& r) {
    std::string err;
    const auto j = parseBody(r, err);
    if (err.empty() == false) return errResp(400, err);
    CampaignConfig cfg;
    if (!campaignFromJson(j, cfg, err)) return errResp(400, err);
    session.replaceConfig(std::move(cfg));
    return okResp({{"ok", true}});
  });

  srv.addRoute("GET", "/api/state", [&](const HttpRequest&) {
    return okResp(snapshotToJson(session.snapshot()));
  });

  srv.addRoute("POST", "/api/state/import", [&](const HttpRequest& r) {
    std::string err;
    const auto j = parseBody(r, err);
    if (err.empty() == false) return errResp(400, err);
    service::StateImport imp;
    if (!stateImportFromJson(j, imp, err)) return errResp(400, err);
    const auto op = session.importState(imp);
    if (!op.ok()) return errResp(op.code, op.message);
    return okResp(snapshotToJson(op.resp.state));
  });

  srv.addRoute("POST", "/api/pull", [&](const HttpRequest& r) {
    std::string err;
    const auto j = parseBody(r, err);
    if (err.empty() == false) return errResp(400, err);
    int count = 1;
    if (j.contains("count")) {
      if (!j["count"].is_number_integer()) return errResp(400, "count: 必须为整数");
      count = j["count"].get<int>();
    }
    const auto op = session.pull(count);
    if (!op.ok()) return errResp(op.code, op.message);
    return okResp(actionToJson(op.resp));
  });

  srv.addRoute("POST", "/api/free-ten", [&](const HttpRequest&) {
    const auto op = session.useFreeTen();
    if (!op.ok()) return errResp(op.code, op.message);
    return okResp(actionToJson(op.resp));
  });

  srv.addRoute("POST", "/api/switch-pool", [&](const HttpRequest& r) {
    std::string err;
    const auto j = parseBody(r, err);
    if (err.empty() == false) return errResp(400, err);
    int toIndex = session.snapshot().activePool + 1; // 缺省：下一池
    if (j.contains("toIndex")) {
      if (!j["toIndex"].is_number_integer()) return errResp(400, "toIndex: 必须为整数");
      toIndex = j["toIndex"].get<int>();
    }
    const auto op = session.switchPool(toIndex);
    if (!op.ok()) return errResp(op.code, op.message);
    return okResp(actionToJson(op.resp));
  });

  srv.addRoute("POST", "/api/simulate", [&](const HttpRequest& r) {
    std::string err;
    const auto j = parseBody(r, err);
    if (err.empty() == false) return errResp(400, err);
    sim::SimRequest req;
    int histBins = 0, campaignLength = 1;
    std::string goalStr = "LIMITED";
    if (!j.contains("trials") || !j["trials"].is_number_integer() || j["trials"].get<uint64_t>() < 1) {
      return errResp(400, "trials: 必须为正整数");
    }
    req.trials = j["trials"].get<uint64_t>();
    if (j.contains("goal")) {
      if (!detail::getStr(j, "goal", goalStr)) return errResp(400, "goal: 必须为字符串");
      if (goalStr == "LIMITED") req.goal = sim::Goal::LIMITED;
      else if (goalStr == "ALL_6STAR") req.goal = sim::Goal::ALL_6STAR;
      else if (goalStr == "FIRST_6STAR") req.goal = sim::Goal::FIRST_6STAR;
      else return errResp(400, "goal: 必须为 LIMITED | ALL_6STAR | FIRST_6STAR");
    }
    if (!detail::getInt(j, "campaignLength", campaignLength)) return errResp(400, "campaignLength");
    if (campaignLength < 1) return errResp(400, "campaignLength: 必须 ≥ 1");
    req.campaignLength = campaignLength;
    uint64_t seed = 42;
    if (j.contains("seed")) {
      if (!j["seed"].is_number_integer()) return errResp(400, "seed: 必须为整数");
      seed = j["seed"].get<uint64_t>();
    }
    req.seed = seed;
    if (!detail::getInt(j, "histBins", histBins)) return errResp(400, "histBins");
    req.histBins = histBins;

    // 可选内联覆盖（README §5.3）：基于当前会话配置做副本。
    auto cfg = session.config();
    if (j.contains("prob")) {
      std::string perr;
      if (!detail::parseProb(j["prob"], cfg.prob, perr)) return errResp(400, perr);
    }
    if (j.contains("pools")) {
      std::string perr;
      if (!detail::parsePools(j["pools"], cfg.pools, perr)) return errResp(400, perr);
    }

    const int id = jobs.submit(std::move(cfg), req);
    if (id < 0) return errResp(409, "任务队列已满，请稍后重试");
    return okResp({{"jobId", id}});
  });

  srv.addRoute("GET", "/api/jobs/{id}", [&](const HttpRequest& r) {
    int id = 0;
    try { id = std::stoi(r.params.at("id")); } catch (...) { return errResp(400, "jobId 非法"); }
    auto v = jobs.get(id);
    if (!v) return errResp(404, "任务不存在");
    json j{{"id", v->id}, {"status", v->status}, {"progress", v->progress}};
    if (v->status == "done" || v->status == "cancelled") j["result"] = v->result;
    return okResp(std::move(j));
  });

  srv.addRoute("DELETE", "/api/jobs/{id}", [&](const HttpRequest& r) {
    int id = 0;
    try { id = std::stoi(r.params.at("id")); } catch (...) { return errResp(400, "jobId 非法"); }
    if (!jobs.cancel(id)) return errResp(409, "任务不存在或已结束");
    return okResp({{"ok", true}});
  });

  srv.addRoute("GET", "/api/export", [&](const HttpRequest& r) {
    const std::string format = r.query.count("format") ? r.query.at("format") : "json";
    const auto h = session.history();
    if (format == "csv") {
      std::string out = "pool,seqInPool,star,charId,isLimited,forced,source\n";
      for (const auto& e : h) {
        out += std::to_string(e.poolIndex) + "," + std::to_string(e.o.seqInPool) + "," +
               std::to_string(starInt(e.o.star)) + "," + e.o.charId + "," +
               (e.o.isLimited ? "true" : "false") + "," + forceStr(e.o.forced) + "," +
               sourceStr(e.o.source) + "\n";
      }
      return HttpResponse{200, "text/csv; charset=utf-8", std::move(out)};
    }
    json arr = json::array();
    for (const auto& e : h) {
      json o = outcomeToJson(e.o);
      o["pool"] = e.poolIndex;
      arr.push_back(std::move(o));
    }
    return okResp(std::move(arr));
  });
}

} // namespace gacha::web
