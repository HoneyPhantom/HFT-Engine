add_library(hft_sim_exchange STATIC
    src/matching_engine.cpp
    src/udp_multicast_pub.cpp
    src/tcp_server.cpp
    src/sim_exchange.cpp
)
add_library(hft::sim_exchange ALIAS hft_sim_exchange)

target_include_directories(hft_sim_exchange PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_sim_exchange PUBLIC hft::common hft::telemetry)

add_executable(sim_exchange app/sim_exchange_main.cpp)
target_link_libraries(sim_exchange PRIVATE hft::sim_exchange)

function(hft_add_exchange_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE hft::sim_exchange)
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

hft_add_exchange_test(test_matching_engine tests/test_matching_engine.cpp)
hft_add_exchange_test(test_exchange_e2e tests/test_exchange_e2e.cpp)

add_executable(bench_matching_engine bench/bench_matching_engine.cpp)
target_link_libraries(bench_matching_engine PRIVATE hft::sim_exchange)
