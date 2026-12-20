add_library(hft_oms STATIC
    src/order_state_machine.cpp
    src/tcp_client.cpp
    src/drop_copy_reconciler.cpp
    src/oms_gateway.cpp
)
add_library(hft::oms ALIAS hft_oms)

target_include_directories(hft_oms PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_oms PUBLIC hft::common hft::telemetry)

function(hft_add_oms_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE hft::oms ${ARGN})
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

hft_add_oms_test(test_oms_unit tests/test_oms_unit.cpp)
hft_add_oms_test(test_oms_e2e tests/test_oms_e2e.cpp hft::sim_exchange hft::risk)

add_executable(bench_oms bench/bench_oms.cpp)
target_link_libraries(bench_oms PRIVATE hft::oms)
