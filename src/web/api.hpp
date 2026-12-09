#pragma once
// REST API 路由装配（README §4.5）。main 与测试共用。
#include "service/jobs.hpp"
#include "service/session.hpp"
#include "web/server.hpp"

namespace gacha::web {

void registerApiRoutes(HttpServer& srv, service::Session& session, service::JobManager& jobs);

} // namespace gacha::web
