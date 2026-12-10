include(${PROJECT_SOURCE_DIR}/cmake/gtest.cmake)
include(GoogleTest)

add_executable(me_tests
  test_types.cpp
  test_engine_semantics.cpp
  test_flat_hash_map.cpp
  test_object_pool.cpp
  test_bitmap.cpp
  test_synthetic.cpp
  test_shadow_model.cpp
  test_differential.cpp
)
target_link_libraries(me_tests PRIVATE me GTest::gtest_main)
gtest_discover_tests(me_tests DISCOVERY_MODE PRE_TEST PROPERTIES LABELS unit)
