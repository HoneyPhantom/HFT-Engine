add_library(hft_feed_book STATIC
    src/feed_arbitrator.cpp
    src/udp_feed_listener.cpp
    src/order_book.cpp
    src/pcap_replay.cpp
)
add_library(hft::feed_book ALIAS hft_feed_book)

target_include_directories(hft_feed_book PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_feed_book PUBLIC hft::common hft::telemetry)

function(hft_add_feed_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE hft::feed_book ${ARGN})
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

hft_add_feed_test(test_arbitrator_and_decoder tests/test_arbitrator_and_decoder.cpp)
hft_add_feed_test(test_order_book tests/test_order_book.cpp)
hft_add_feed_test(test_feed_e2e tests/test_feed_e2e.cpp hft::sim_exchange)

add_executable(bench_feed_book bench/bench_feed_book.cpp)
target_link_libraries(bench_feed_book PRIVATE hft::feed_book)
