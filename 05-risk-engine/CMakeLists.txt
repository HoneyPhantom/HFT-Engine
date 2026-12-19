add_library(hft_risk STATIC
    src/risk_engine.cpp
)
add_library(hft::risk ALIAS hft_risk)

target_include_directories(hft_risk PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_risk PUBLIC hft::common hft::telemetry)

add_executable(test_risk_engine tests/test_risk_engine.cpp)
target_link_libraries(test_risk_engine PRIVATE hft::risk)
add_test(NAME test_risk_engine COMMAND test_risk_engine)

add_executable(bench_risk_engine bench/bench_risk_engine.cpp)
target_link_libraries(bench_risk_engine PRIVATE hft::risk)
