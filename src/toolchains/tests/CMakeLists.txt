# genie_toolchains has no dependency on wish/SDL3/box2d/miniaudio (only
# bison), so its tests are wired in directly against genie_toolchains
# rather than through tests/CMakeLists.txt's genie_add_test macro (which
# links genie_engine) -- mirrors src/math/tests/CMakeLists.txt's identical
# reasoning for genie_math_tests.
add_executable(genie_toolchains_tests
  test_asset_meta.cpp
  test_thread_pool.cpp
  test_toolchain_registry.cpp
  test_asset_processor.cpp
  test_shader_toolchain.cpp
  test_support.hpp
)
target_include_directories(genie_toolchains_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_toolchains_tests PRIVATE genie_toolchains gtest gmock gtest_main)
gtest_discover_tests(genie_toolchains_tests)
set_target_properties(genie_toolchains_tests PROPERTIES FOLDER tests)
