add_executable(genie_math_tests
  test_vec2.cpp
  test_color.cpp
  test_transform2d.cpp
  test_rect.cpp
  test_random.cpp
  test_curve.cpp
  test_view_2d.cpp
  test_facing.cpp
  test_direction_set.cpp
  test_tile_grid.cpp
  test_bone_ik.cpp
  test_letterbox.cpp
)
target_include_directories(genie_math_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_math_tests PRIVATE genie_math gtest gtest_main)
gtest_discover_tests(genie_math_tests)
set_target_properties(genie_math_tests PROPERTIES FOLDER tests)

# Same tests, rebuilt with the SIMD batch path forced off, so CI exercises
# transform2d's scalar fallback (the only path on non-x86-64 targets)
# without needing actual ARM/wasm hardware.
add_executable(genie_math_tests_scalar_fallback
  test_vec2.cpp
  test_color.cpp
  test_transform2d.cpp
  test_rect.cpp
  test_random.cpp
  test_curve.cpp
  test_view_2d.cpp
  test_facing.cpp
  test_direction_set.cpp
  test_tile_grid.cpp
  test_bone_ik.cpp
  test_letterbox.cpp
)
target_include_directories(genie_math_tests_scalar_fallback PRIVATE ${CMAKE_SOURCE_DIR})
target_compile_definitions(genie_math_tests_scalar_fallback PRIVATE GENIE_MATH_FORCE_SCALAR=1)
target_link_libraries(genie_math_tests_scalar_fallback PRIVATE genie_math gtest gtest_main)
gtest_discover_tests(genie_math_tests_scalar_fallback)
set_target_properties(genie_math_tests_scalar_fallback PROPERTIES FOLDER tests)
