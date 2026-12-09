#include "service/jobs.hpp"
#include <chrono>

namespace gacha::service {

JobManager::JobManager() {
  worker_ = std::thread([this] { workerLoop(); });
}

JobManager::~JobManager() {
  {
    std::lock_guard lk(m_);
    stop_ = true;
  }
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

int JobManager::submit(gacha::CampaignConfig cfg, gacha::sim::SimRequest req) {
  std::lock_guard lk(m_);
  if (jobs_.size() >= kMaxJobs) return -1;
  auto job = std::make_unique<Job>();
  job->id = nextId_++;
  job->cfg = std::move(cfg);
  job->req = std::move(req);
  const int id = job->id;
  jobs_[id] = std::move(job);
  pending_.push_back(id);
  cv_.notify_one();
  return id;
}

JobManager::View JobManager::makeView(const Job& j) const {
  View v;
  v.id = j.id;
  v.status = j.status;
  const uint64_t total = j.req.trials ? j.req.trials : 1;
  v.progress = static_cast<double>(j.done.load()) / static_cast<double>(total);
  if (v.progress > 1.0) v.progress = 1.0;
  v.result = j.result;
  return v;
}

std::optional<JobManager::View> JobManager::get(int id) const {
  std::lock_guard lk(m_);
  auto it = jobs_.find(id);
  if (it == jobs_.end()) return std::nullopt;
  return makeView(*it->second);
}

bool JobManager::cancel(int id) {
  std::lock_guard lk(m_);
  auto it = jobs_.find(id);
  if (it == jobs_.end()) return false;
  auto& j = *it->second;
  if (j.status != "queued" && j.status != "running") return false;
  j.cancelled.store(true);
  return true;
}

void JobManager::workerLoop() {
  while (true) {
    int id = -1;
    {
      std::unique_lock lk(m_);
      cv_.wait(lk, [this] { return stop_ || !pending_.empty(); });
      if (stop_) return;
      id = pending_.front();
      pending_.pop_front();
      jobs_[id]->status = "running";
    }
    Job& j = *jobs_.at(id);
    gacha::sim::RunControl ctl{&j.done, &j.cancelled};
    const auto res = gacha::sim::run(j.cfg, j.req, &ctl);
    {
      std::lock_guard lk(m_);
      j.result = simResultToJson(res);
      j.status = res.cancelled ? "cancelled" : "done";
    }
  }
}

nlohmann::json JobManager::simResultToJson(const gacha::sim::SimResult& r) {
  auto distJson = [](const gacha::sim::Dist& d) {
    return nlohmann::json{{"mean", d.mean}, {"min", d.min}, {"p50", d.p50},
                          {"p90", d.p90}, {"p95", d.p95}, {"p99", d.p99}, {"max", d.max}};
  };
  const double n = r.trials ? static_cast<double>(r.trials) : 1.0;
  nlohmann::json hist = nlohmann::json::array();
  for (const auto& b : r.histogram) {
    hist.push_back({{"binStart", b.start}, {"binWidth", b.width}, {"count", b.count}});
  }
  return {
      {"goal", gacha::sim::goalName(r.goal)},
      {"trials", r.trials},
      {"campaignLength", r.campaignLength},
      {"cancelled", r.cancelled},
      {"normalPullsToGoal", distJson(r.normalPulls)},
      {"totalDrawsToGoal", distJson(r.totalDraws)},
      {"costToGoal", distJson(r.cost)},
      {"firstLimitedSource",
       {{"NORMAL_NATURAL", r.limitedSourceCounts[0] / n},
        {"NORMAL_FORCED_120", r.limitedSourceCounts[1] / n},
        {"FREE_TEN", r.limitedSourceCounts[2] / n}}},
      {"histogram", std::move(hist)},
      {"elapsedMs", r.elapsedMs}};
}

} // namespace gacha::service
