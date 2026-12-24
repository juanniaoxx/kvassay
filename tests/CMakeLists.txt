include(FetchContent)

# 第三方依赖不进 src/：测试框架按需拉取，配置期不联网可以 -DKVCORE_BUILD_TESTS=OFF。
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.15.2
  GIT_SHALLOW TRUE
)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(kvcore_unit_tests
  unit/test_base.cpp
  unit/test_dict.cpp
  unit/test_decoder.cpp
  unit/test_expire.cpp
  unit/test_metrics.cpp
  unit/test_net.cpp
  unit/test_wal.cpp
)
target_link_libraries(kvcore_unit_tests PRIVATE kvcore_core GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(kvcore_unit_tests)

add_test(NAME integration_e2e
         COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/test_e2e.sh $<TARGET_FILE:kvcore-server>)
add_test(NAME integration_crash_recovery
         COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/crash_recovery.sh $<TARGET_FILE:kvcore-server>)
set_tests_properties(integration_e2e integration_crash_recovery PROPERTIES SKIP_RETURN_CODE 77)
