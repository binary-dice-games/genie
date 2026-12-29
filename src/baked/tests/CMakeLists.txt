# genie_baked depends on bison only: wired in directly, like the toolchains.
add_executable(genie_baked_tests test_baked_file.cpp test_baked_types.cpp test_document_text.cpp test_world_definition.cpp)
target_include_directories(genie_baked_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_baked_tests PRIVATE genie_baked gtest gtest_main)
gtest_discover_tests(genie_baked_tests)
set_target_properties(genie_baked_tests PROPERTIES FOLDER tests)
