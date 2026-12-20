cmake_minimum_required(VERSION 3.16)
project(cpp-trading-agent CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Optimization and security compiler hardening flags
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -Wall -Wextra -pthread -fstack-protector-strong -D_FORTIFY_SOURCE=2")

include_directories(src include)
link_directories(lib)

# Inject the exact build revision so every decision row can be traced to the code that produced
# it. Previously all three call sites carried the literal "f8c24c3", so every one of 245,350
# journal rows was stamped with the same stale SHA and the field identified nothing.
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE HERMES_GIT_SHA
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT HERMES_GIT_SHA)
    set(HERMES_GIT_SHA "unknown")
endif()
# A dirty tree means the binary does not correspond to any commit - say so rather than
# claiming a revision that was not what got built.
execute_process(
    COMMAND git status --porcelain --untracked-files=no
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE HERMES_GIT_DIRTY
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(HERMES_GIT_DIRTY)
    set(HERMES_GIT_SHA "${HERMES_GIT_SHA}-dirty")
endif()
message(STATUS "Build revision (HERMES_BUILD_GIT_SHA): ${HERMES_GIT_SHA}")
add_compile_definitions(HERMES_BUILD_GIT_SHA="${HERMES_GIT_SHA}")

file(GLOB_RECURSE ENGINE_SOURCES "src/engine/*.cpp" "src/roadmap/*.cpp" "src/common/*.cpp" "src/market_data/*.cpp" "src/analytics/*.cpp")

# The shared engine sources are compiled ONCE, here, and linked into every target below. They used
# to be listed in each add_executable(), so the same ~50 translation units were compiled once per
# target (5 times, and every compiler warning in them was printed 5 times with them). One object
# library gives each source one compilation, one set of warnings, and an unambiguous answer to
# "which object code do the tests exercise": the same objects the binary links.
add_library(engine_objs OBJECT ${ENGINE_SOURCES})

# Main Executable Target
add_executable(cpp-trading-agent src/main.cpp $<TARGET_OBJECTS:engine_objs>)
target_link_libraries(cpp-trading-agent PRIVATE pthread mysqlclient curl ssl crypto)

# Test Suite Executable Target
enable_testing()
add_executable(unit_and_integration_tests tests/unit_and_integration_tests.cpp $<TARGET_OBJECTS:engine_objs>)
target_link_libraries(unit_and_integration_tests PRIVATE pthread mysqlclient curl ssl crypto)

add_executable(visitor_analytics_tests tests/visitor_analytics_tests.cpp $<TARGET_OBJECTS:engine_objs>)
target_link_libraries(visitor_analytics_tests PRIVATE pthread mysqlclient curl ssl crypto)

add_test(NAME SOLID_ACID_TestSuite COMMAND unit_and_integration_tests)
add_test(NAME Visitor_Analytics_TestSuite COMMAND visitor_analytics_tests)

message(STATUS "C++ Trading Agent & SOLID/ACID Test Suite Built Successfully")

# Roadmap portal authentication regression tests. No database, no network: the auth decision is a
# pure function of the request text plus an injected session lookup.
add_executable(auth_tests tests/auth_tests.cpp)
target_include_directories(auth_tests PRIVATE src)
target_link_libraries(auth_tests PRIVATE pthread ssl crypto)
add_test(NAME Roadmap_Auth_TestSuite COMMAND auth_tests)

# Differential dispatcher harness. Not a ctest test: it takes a port and an output path, starts the
# real RoadmapServer (no trading engine, no feed, no single-instance lock) and replays a fixed
# request set over a TCP socket, so the same source can be built against two revisions and the
# results diffed. Driven by tests/run_dispatcher_differential.sh.
add_executable(differential_harness tests/differential_harness.cpp $<TARGET_OBJECTS:engine_objs>)
target_link_libraries(differential_harness PRIVATE pthread mysqlclient curl ssl crypto)

# Native adaptive policy & paper engine regression tests (DB-free, network-free).
add_executable(adaptive_policy_tests tests/adaptive_policy_tests.cpp src/engine/adaptive_policy.cpp src/engine/position_path.cpp)
target_include_directories(adaptive_policy_tests PRIVATE src include)
add_test(NAME Native_Adaptive_Policy COMMAND adaptive_policy_tests)

add_executable(native_paper_engine_tests
    tests/native_paper_engine_tests.cpp
    src/engine/native_paper_engine.cpp
    src/engine/adaptive_policy.cpp
    src/engine/position_path.cpp
    src/engine/decision_context.cpp
    src/engine/paper_order.cpp
    src/market_data/contract_catalog.cpp)
target_include_directories(native_paper_engine_tests PRIVATE src include)
add_test(NAME Native_Paper_Engine COMMAND native_paper_engine_tests)

add_test(NAME Native_Demo_Replay COMMAND cpp-trading-agent --demo-replay)
