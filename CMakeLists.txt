# FilamentSense v2 — ESP-IDF project (ADR 0001).
cmake_minimum_required(VERSION 3.22)

# Layered components: domain/ and protocol/ live directly in components/,
# drivers/platform/services are grouped one level deeper.
set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/components/drivers
    ${CMAKE_CURRENT_LIST_DIR}/components/platform
    ${CMAKE_CURRENT_LIST_DIR}/components/services)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(filament_sense)
