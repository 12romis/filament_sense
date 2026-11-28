# Append-only history ring on raw flash (contract v2 §7, ADR 0007). Flash access goes through
# FlashIO, so the ring is pure C++ and host-tested with an in-memory flash.
set(history_ring_srcs src/history_ring.cpp)

if(ESP_PLATFORM)
  idf_component_register(SRCS ${history_ring_srcs} INCLUDE_DIRS include REQUIRES protocol)
else()
  add_library(history_ring STATIC ${history_ring_srcs})
  target_include_directories(history_ring PUBLIC include)
  target_link_libraries(history_ring PUBLIC protocol)
  target_compile_features(history_ring PUBLIC cxx_std_17)
endif()
