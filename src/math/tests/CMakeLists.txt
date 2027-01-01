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
  test_scene_grid.cpp
  test_bone_ik.cpp
  test_letterbox.cpp
  test_polygon.cpp
  test_shape2d.cpp
)
target_include_directories(genie_math_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_math_tests PRIVATE genie_math genie_shape gtest gtest_main)
gtest_discover_tests(genie_math_tests)
set_target_properties(genie_math_tests PROPERTIES FOLDER tests)
