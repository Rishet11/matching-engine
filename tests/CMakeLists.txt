include(${PROJECT_SOURCE_DIR}/cmake/gtest.cmake)
include(GoogleTest)

add_executable(me_tests
  test_types.cpp
  test_engine_semantics.cpp
  test_flat_hash_map.cpp
  test_object_pool.cpp
  test_bitmap.cpp
  test_banded_levels.cpp
  test_synthetic.cpp
  test_shadow_model.cpp
  test_differential.cpp
  test_spsc_ring.cpp
  test_hdr_histogram.cpp
  test_itch.cpp
)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
target_link_libraries(me_tests PRIVATE me GTest::gtest_main Threads::Threads ZLIB::ZLIB)
gtest_discover_tests(me_tests DISCOVERY_MODE PRE_TEST PROPERTIES LABELS unit)

# Standalone differential runner for long runs.
add_executable(me_difftest difftest_main.cpp)
target_link_libraries(me_difftest PRIVATE me)

# 1M-command differential run per default profile is part of me_tests (ctest -L unit).
# The 10M-command run is opt-in: cmake -DME_LONG_TESTS=ON ; ctest -L long
if(ME_LONG_TESTS)
  add_test(NAME differential_10M COMMAND me_difftest --orders 10000000 --seed 1 --progress 2000000)
  set_tests_properties(differential_10M PROPERTIES LABELS long TIMEOUT 3600)
endif()
