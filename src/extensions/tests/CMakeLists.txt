# The example extension, built exactly as a project's src/ folder is.
genie_add_extension(${CMAKE_SOURCE_DIR}/tests/fixtures/extensions/platformer)
genie_add_test(genie_extension_tests test_extensions.cpp)
target_link_libraries(genie_extension_tests PRIVATE genie_ext_platformer)

add_test(NAME genie_extension_discovery
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/discovery
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_extensions.cmake)
