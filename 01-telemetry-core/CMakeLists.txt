add_library(hft_telemetry STATIC
    src/tsc_clock.cpp
    src/hdr_histogram.cpp
    src/async_logger.cpp
)
add_library(hft::telemetry ALIAS hft_telemetry)

target_include_directories(hft_telemetry PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_telemetry PUBLIC hft::common)

find_package(Threads REQUIRED)
target_link_libraries(hft_telemetry PUBLIC Threads::Threads)

function(hft_add_telemetry_test target_name source_file)
    add_executable(${target_name} ${source_file})
    target_link_libraries(${target_name} PRIVATE hft::telemetry)
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

hft_add_telemetry_test(test_spsc_ring_buffer tests/test_spsc_ring_buffer.cpp)
hft_add_telemetry_test(test_tsc_clock tests/test_tsc_clock.cpp)
hft_add_telemetry_test(test_hdr_histogram tests/test_hdr_histogram.cpp)
hft_add_telemetry_test(test_async_logger tests/test_async_logger.cpp)

add_executable(bench_telemetry bench/bench_telemetry.cpp)
target_link_libraries(bench_telemetry PRIVATE hft::telemetry)
