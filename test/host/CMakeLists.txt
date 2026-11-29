# Host unit tests for pure components (ADR 0003): domain, protocol.
#   cmake -S test/host -B build-host && cmake --build build-host && ctest --test-dir build-host
cmake_minimum_required(VERSION 3.20)
project(filament_sense_host_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
# cJSON: same library the firmware gets as espressif/cjson; only cJSON.c is built.
FetchContent_Declare(
  cjson
  URL https://github.com/DaveGamble/cJSON/archive/refs/tags/v1.7.19.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR do-not-add)
# TF-PSA-Crypto: the PSA crypto of mbedTLS 4 that ESP-IDF v6.1 ships (components/bluetti).
FetchContent_Declare(
  tfpsacrypto
  URL https://github.com/Mbed-TLS/TF-PSA-Crypto/releases/download/tf-psa-crypto-1.1.0/tf-psa-crypto-1.1.0.tar.bz2
  URL_HASH SHA256=a0b011b7f2c427cc8ee70116bb2d859543014534ae4d7020a69613aec10dc1b4
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(TF_PSA_CRYPTO_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest cjson tfpsacrypto)
add_library(cjson STATIC ${cjson_SOURCE_DIR}/cJSON.c)
target_include_directories(cjson PUBLIC ${cjson_SOURCE_DIR})

option(FS_COVERAGE "Build with gcov instrumentation" OFF)
if(FS_COVERAGE)
  add_compile_options(--coverage -O0)
  add_link_options(--coverage)
endif()

set(FS_COMPONENTS ${CMAKE_CURRENT_SOURCE_DIR}/../../components)
add_subdirectory(${FS_COMPONENTS}/domain ${CMAKE_BINARY_DIR}/domain)
add_subdirectory(${FS_COMPONENTS}/protocol ${CMAKE_BINARY_DIR}/protocol)
add_subdirectory(${FS_COMPONENTS}/bambu_codec ${CMAKE_BINARY_DIR}/bambu_codec)
add_subdirectory(${FS_COMPONENTS}/config_json ${CMAKE_BINARY_DIR}/config_json)
add_subdirectory(${FS_COMPONENTS}/history_ring ${CMAKE_BINARY_DIR}/history_ring)
add_subdirectory(${FS_COMPONENTS}/bluetti ${CMAKE_BINARY_DIR}/bluetti)

# Hardware-independent parts of driver components (their IDF CMakeLists are not used here).
set(FS_DRIVERS ${FS_COMPONENTS}/drivers)
add_library(drivers_pure STATIC
  ${FS_DRIVERS}/bme280/src/bme280_compensation.cpp
  ${FS_DRIVERS}/buttons/src/button_logic.cpp
  ${FS_DRIVERS}/status_led/src/led_pattern.cpp)
target_include_directories(drivers_pure PUBLIC
  ${FS_DRIVERS}/bme280/include
  ${FS_DRIVERS}/buttons/include
  ${FS_DRIVERS}/status_led/include)

foreach(lib domain protocol bambu_codec config_json history_ring bluetti drivers_pure)
  target_compile_options(${lib} PRIVATE -Wall -Wextra -Wpedantic -Werror)
endforeach()

enable_testing()
add_executable(host_tests
  test_alert_policy.cpp
  test_bambu_codec.cpp
  test_bluetti.cpp
  test_power_policy.cpp
  test_printer_monitor.cpp
  test_recent_files.cpp
  test_report_text.cpp
  test_bme280_compensation.cpp
  test_button_logic.cpp
  test_led_pattern.cpp
  test_calibration.cpp
  test_config_json.cpp
  test_config_keys.cpp
  test_evt_frame.cpp
  test_config_model.cpp
  test_heat_plan.cpp
  test_history.cpp
  test_print_tracker.cpp
  test_scale_filter.cpp
  test_spool_ledger.cpp
  test_spool_math.cpp
  test_state_codec.cpp)
target_compile_options(host_tests PRIVATE -Wall -Wextra -Werror)
target_link_libraries(host_tests PRIVATE domain protocol bambu_codec config_json history_ring bluetti drivers_pure cjson GTest::gtest_main)
target_compile_definitions(host_tests PRIVATE FS_REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../..")

include(GoogleTest)
gtest_discover_tests(host_tests)
