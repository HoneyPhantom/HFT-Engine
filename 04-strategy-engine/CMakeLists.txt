add_library(hft_strategy STATIC
    src/microprice_strategy.cpp
)
add_library(hft::strategy ALIAS hft_strategy)

target_include_directories(hft_strategy PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_strategy PUBLIC hft::common hft::telemetry)

add_executable(test_strategy tests/test_strategy.cpp)
target_link_libraries(test_strategy PRIVATE hft::strategy hft::feed_book)
add_test(NAME test_strategy COMMAND test_strategy)

add_executable(bench_strategy bench/bench_strategy.cpp)
target_link_libraries(bench_strategy PRIVATE hft::strategy)
