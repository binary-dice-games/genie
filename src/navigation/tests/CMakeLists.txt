# genie_navigation (nav_grid.hpp) has no dependency on wish/bison, so its
# tests are wired in directly (not through genie_add_test, which pulls in
# genie_engine) -- mirrors src/math/tests/CMakeLists.txt and
# src/toolchains/tests/CMakeLists.txt.
add_executable(genie_navigation_tests
  test_nav_grid.cpp
  test_nav_hierarchy.cpp
)
target_include_directories(genie_navigation_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_navigation_tests PRIVATE genie_navigation gtest gtest_main)
gtest_discover_tests(genie_navigation_tests)
set_target_properties(genie_navigation_tests PROPERTIES FOLDER tests)

# nav_manager.hpp/.cpp, unlike nav_grid.hpp, is bison/scene-graph-facing (it
# lives directly in genie_core, not the header-only genie_navigation
# target above) -- its tests need the full engine, so they use
# genie_add_test (defined in the top-level tests/CMakeLists.txt) like
# src/physics/tests/CMakeLists.txt's genie_physics_tests.
genie_add_test(genie_nav_manager_tests test_nav_manager.cpp)
