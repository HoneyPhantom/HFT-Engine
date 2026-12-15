add_library(hft_common INTERFACE)
add_library(hft::common ALIAS hft_common)

target_include_directories(hft_common INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(hft_common INTERFACE hft_strict_options)
