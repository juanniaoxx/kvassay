cmake_minimum_required(VERSION 3.24)
project(kvcore VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(KVCORE_BUILD_TESTS "Build unit and integration tests" ON)
option(KVCORE_BUILD_BENCH "Build the load generator" ON)
option(KVCORE_WITH_JEMALLOC "Link jemalloc when it is available" ON)

find_package(Threads REQUIRED)

# ---- core library: no sockets required except in net/ ----
add_library(kvcore_core STATIC
  src/core/base/status.cpp
  src/core/base/clock.cpp
  src/core/net/event_loop.cpp
  src/core/net/acceptor.cpp
  src/core/net/connection.cpp
  src/core/net/buffer.cpp
  src/core/protocol/command.cpp
  src/core/protocol/decoder.cpp
  src/core/storage/dict.cpp
  src/core/storage/expire.cpp
  src/core/storage/evict.cpp
  src/core/persistence/wal.cpp
  src/core/persistence/record.cpp
  src/core/persistence/segment.cpp
  src/core/metrics/metrics.cpp
)
target_include_directories(kvcore_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(kvcore_core PRIVATE
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wnon-virtual-dtor
)
target_link_libraries(kvcore_core PUBLIC Threads::Threads)

if(KVCORE_WITH_JEMALLOC)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(JEMALLOC QUIET jemalloc)
  endif()
  if(JEMALLOC_FOUND)
    target_compile_definitions(kvcore_core PUBLIC KVCORE_HAVE_JEMALLOC=1)
    target_link_libraries(kvcore_core PUBLIC ${JEMALLOC_LIBRARIES})
    target_include_directories(kvcore_core PUBLIC ${JEMALLOC_INCLUDE_DIRS})
  else()
    message(STATUS "jemalloc not found; falling back to the default allocator")
  endif()
endif()

# ---- business layer: command dispatch and wiring ----
add_library(kvcore_server STATIC src/server/server.cpp)
target_link_libraries(kvcore_server PUBLIC kvcore_core)

add_executable(kvcore-server src/server/main.cpp)
target_link_libraries(kvcore-server PRIVATE kvcore_server)

if(KVCORE_BUILD_BENCH)
  add_executable(kvcore-loadgen tests/bench/loadgen.cpp)
  target_link_libraries(kvcore-loadgen PRIVATE kvcore_server)
endif()

if(KVCORE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
