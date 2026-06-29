cmake_minimum_required(VERSION 3.20)
project(lsm_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(lsm_engine
  src/bloom_filter.cpp
  src/cache.cpp
  src/comparator.cpp
  src/compaction.cpp
  src/db.cpp
  src/memtable.cpp
  src/sstable.cpp
  src/sstable_builder.cpp
  src/util.cpp
  src/version_set.cpp
  src/wal.cpp
)

target_include_directories(lsm_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if (MSVC)
  target_compile_options(lsm_engine PRIVATE /W4)
else()
  target_compile_options(lsm_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(lsm_engine_tests
  test/db_test.cpp
)
target_link_libraries(lsm_engine_tests PRIVATE lsm_engine)

add_executable(db_bench
  bench/db_bench.cpp
)
target_link_libraries(db_bench PRIVATE lsm_engine)

enable_testing()
add_test(NAME lsm_engine_tests COMMAND lsm_engine_tests)
