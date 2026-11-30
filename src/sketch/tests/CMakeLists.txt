# genie_sketch has no dependency on wish/bison, so its tests are wired in
# directly (not through genie_add_test, which pulls in genie_engine) --
# mirrors src/navigation/tests/CMakeLists.txt.
add_executable(genie_sketch_tests
  test_sketch_cells.cpp
  test_sketch_geometry.cpp
  test_sketch_rough.cpp
  test_sketch_palette.cpp
  test_svg_shapes.cpp
  test_sketch_raster.cpp
  test_sketch_library.cpp)
target_compile_definitions(genie_sketch_tests PRIVATE
  SKETCH_LIBRARY_DIR="${CMAKE_SOURCE_DIR}/resources/sketch/library"
  SKETCH_TEST_FONT="${CMAKE_SOURCE_DIR}/resources/sketch/fonts/Caveat-Regular.ttf")
target_include_directories(genie_sketch_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_sketch_tests PRIVATE genie_sketch gtest gtest_main)
gtest_discover_tests(genie_sketch_tests)
set_target_properties(genie_sketch_tests PROPERTIES FOLDER tests)
