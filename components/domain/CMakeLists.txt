# Pure C++17, no ESP-IDF dependencies (ADR 0003). Builds as an IDF component
# and as a plain static library for host tests (test/host).
set(domain_srcs
    src/alert_policy.cpp
    src/calibration.cpp
    src/config_keys.cpp
    src/config_model.cpp
    src/heat_plan.cpp
    src/power_policy.cpp
    src/print_tracker.cpp
    src/printer_monitor.cpp
    src/recent_files.cpp
    src/report_text.cpp
    src/scale_filter.cpp
    src/spool_ledger.cpp
    src/spool_math.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${domain_srcs} INCLUDE_DIRS include)
else()
  add_library(domain STATIC ${domain_srcs})
  target_include_directories(domain PUBLIC include)
  target_compile_features(domain PUBLIC cxx_std_17)
endif()
