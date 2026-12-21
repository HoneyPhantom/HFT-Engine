add_library(hft_integrated STATIC
    src/tick_to_trade_node.cpp
)
add_library(hft::integrated ALIAS hft_integrated)

target_include_directories(hft_integrated PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_integrated PUBLIC
    hft::common
    hft::telemetry
    hft::feed_book
    hft::strategy
    hft::risk
    hft::oms
)

add_executable(hft_trader app/hft_trader_main.cpp)
target_link_libraries(hft_trader PRIVATE hft::integrated hft::sim_exchange)

add_executable(test_integrated_e2e tests/test_integrated_e2e.cpp)
target_link_libraries(test_integrated_e2e PRIVATE hft::integrated hft::sim_exchange)
add_test(NAME test_integrated_e2e COMMAND test_integrated_e2e)
