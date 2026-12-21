cmake_minimum_required(VERSION 3.20)
project(hft_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(HFT_ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)
option(HFT_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(HFT_BUILD_PHASE_01 "Build 01-telemetry-core" ON)
option(HFT_BUILD_PHASE_02 "Build 02-sim-exchange" ON)
option(HFT_BUILD_PHASE_03 "Build 03-market-feed-book" ON)
option(HFT_BUILD_PHASE_04 "Build 04-strategy-engine" ON)
option(HFT_BUILD_PHASE_05 "Build 05-risk-engine" ON)
option(HFT_BUILD_PHASE_06 "Build 06-oms-gateway" ON)
option(HFT_BUILD_PHASE_07 "Build 07-integrated-app" ON)

add_library(hft_strict_options INTERFACE)
target_compile_options(hft_strict_options INTERFACE
    -fno-exceptions
    -fno-rtti
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wshadow
    -Werror
)

if(HFT_ENABLE_SANITIZERS)
    target_compile_options(hft_strict_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(hft_strict_options INTERFACE -fsanitize=address,undefined)
elseif(HFT_ENABLE_TSAN)
    target_compile_options(hft_strict_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(hft_strict_options INTERFACE -fsanitize=thread)
endif()

include(CTest)

add_subdirectory(common)

if(HFT_BUILD_PHASE_01)
    add_subdirectory(01-telemetry-core)
endif()

if(HFT_BUILD_PHASE_02)
    add_subdirectory(02-sim-exchange)
endif()

if(HFT_BUILD_PHASE_03)
    add_subdirectory(03-market-feed-book)
endif()

if(HFT_BUILD_PHASE_04)
    add_subdirectory(04-strategy-engine)
endif()

if(HFT_BUILD_PHASE_05)
    add_subdirectory(05-risk-engine)
endif()

if(HFT_BUILD_PHASE_06)
    add_subdirectory(06-oms-gateway)
endif()

if(HFT_BUILD_PHASE_07)
    add_subdirectory(07-integrated-app)
endif()
