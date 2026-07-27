# genie_navigation has no dependency on wish/bison, so its tests are wired
# in directly (not through genie_add_test, which pulls in genie_engine) --
# mirrors src/math/tests/CMakeLists.txt and src/toolchains/tests/CMakeLists.txt.
add_executable(genie_navigation_tests
  test_nav_grid.cpp
)
target_include_directories(genie_navigation_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_navigation_tests PRIVATE genie_navigation gtest gtest_main)
gtest_discover_tests(genie_navigation_tests)
set_target_properties(genie_navigation_tests PROPERTIES FOLDER tests)
