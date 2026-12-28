# genie_source_tree has no wish/bison dependency: wired in directly.
add_executable(genie_source_tree_tests test_source_tree.cpp)
target_include_directories(genie_source_tree_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_source_tree_tests PRIVATE genie_source_tree gtest gtest_main)
gtest_discover_tests(genie_source_tree_tests)
set_target_properties(genie_source_tree_tests PROPERTIES FOLDER tests)
