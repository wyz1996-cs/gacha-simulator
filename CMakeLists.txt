cmake_minimum_required(VERSION 3.16)
project(gacha CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# vendor 头文件（nlohmann/json，MIT）
include_directories(${CMAKE_SOURCE_DIR}/third_party)

# ---------- core：规则引擎（纯逻辑，无 I/O） ----------
add_library(gacha_core STATIC src/core/engine.cpp)
target_include_directories(gacha_core PUBLIC ${CMAKE_SOURCE_DIR}/src)

# ---------- service：交互会话 + 批量模拟 + 任务管理 ----------
add_library(gacha_service STATIC src/service/sim.cpp src/service/session.cpp src/service/jobs.cpp)
target_link_libraries(gacha_service PUBLIC gacha_core)

# ---------- web：HTTP 服务器 + API 路由 ----------
add_library(gacha_web STATIC src/web/server.cpp src/web/api.cpp)
target_include_directories(gacha_web PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(gacha_web PUBLIC gacha_service)

add_executable(gacha src/web/main.cpp)
target_link_libraries(gacha PRIVATE gacha_web)

# ---------- 测试 ----------
enable_testing()
add_executable(gacha_tests
  tests/test_engine.cpp
  tests/test_sim.cpp
  tests/test_session.cpp
  tests/test_http.cpp)
target_link_libraries(gacha_tests PRIVATE gacha_web)
target_include_directories(gacha_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
target_compile_definitions(gacha_tests PRIVATE GACHA_WEB_ROOT="${CMAKE_SOURCE_DIR}/web")
add_test(NAME gacha_tests COMMAND gacha_tests)
