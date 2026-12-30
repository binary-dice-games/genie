# genie_toolchains has no dependency on wish/SDL3/box2d/miniaudio (only
# bison), so its tests are wired in directly against genie_toolchains
# rather than through tests/CMakeLists.txt's genie_add_test macro (which
# links genie_engine) -- mirrors src/math/tests/CMakeLists.txt's identical
# reasoning for genie_math_tests.
add_executable(genie_toolchains_tests
  test_asset_meta.cpp
  test_import_lock.cpp
  test_import_merge.cpp
  test_import_pipeline.cpp
  test_thread_pool.cpp
  test_toolchain_registry.cpp
  test_asset_processor.cpp
  test_shader_toolchain.cpp
  test_sprite_shader_prelude.cpp
  test_postfx_toolchain.cpp
  test_font_toolchain.cpp
  test_script_toolchain.cpp
  test_copy_toolchain.cpp
  test_cursor_toolchain.cpp
  test_strings_toolchain.cpp
  test_world_toolchain.cpp
  test_atlas_naming.cpp
  test_texture_atlas_toolchain.cpp
  test_tileset_toolchain.cpp
  test_thumbnail.cpp
  test_support.hpp
)
# A real TTF for the "Abc" thumbnail test (imgui's bundled demo font).
target_compile_definitions(genie_toolchains_tests PRIVATE
  GENIE_TEST_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf")
target_include_directories(genie_toolchains_tests PRIVATE
  ${CMAKE_SOURCE_DIR}
  # test_texture_atlas_toolchain.cpp writes tiny synthetic PNG fixtures via
  # stbi_write_png()/reads pages back via stbi_load() -- declarations only
  # (the implementation is already compiled once into genie_toolchains via
  # stb_impl.cpp; see src/CMakeLists.txt's comment on that target's stb
  # include path).
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb
  # test_postfx_toolchain.cpp reads baked manifests with nlohmann_json.
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include
)
target_link_libraries(genie_toolchains_tests PRIVATE genie_toolchains gtest gmock gtest_main)
gtest_discover_tests(genie_toolchains_tests)
set_target_properties(genie_toolchains_tests PROPERTIES FOLDER tests)
