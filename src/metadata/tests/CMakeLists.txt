# genie_metadata has no wish/bison dependency: wired in directly.
add_executable(genie_metadata_tests test_tags.cpp test_asset_info.cpp)
target_include_directories(genie_metadata_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_metadata_tests PRIVATE genie_metadata gtest gtest_main)
gtest_discover_tests(genie_metadata_tests)
set_target_properties(genie_metadata_tests PROPERTIES FOLDER tests)
