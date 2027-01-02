# Browser build (spec/20_webassembly/DESIGN.md "Testing"): test
# executables run under Node through Emscripten's CMAKE_CROSSCOMPILING_EMULATOR.
# main() runs on a pthread (PROXY_TO_PTHREAD) so tests may block freely, the
# pool covers threads started before Node's event loop turns, NODERAWFS
# gives tests the real filesystem (temp dirs, resources/), and tests are
# enumerated at ctest time rather than by running them at build time.
if(EMSCRIPTEN)
  add_link_options(
      -sPROXY_TO_PTHREAD=1
      -sPTHREAD_POOL_SIZE=24
      -sEXIT_RUNTIME=1
      -sALLOW_MEMORY_GROWTH=1
      -sINITIAL_MEMORY=268435456
      -sSTACK_SIZE=1048576
      -sDEFAULT_PTHREAD_STACK_SIZE=1048576
      -sNODERAWFS=1
      -sENVIRONMENT=node
      -sFULL_ES3=1
      -sGL_ENABLE_GET_PROC_ADDRESS=1)
  set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
endif()

# GoogleTest lives inside wish's bison submodule; add it directly since
# wish's own test suite (which would otherwise add it) is disabled for genie
# (see the top-level CMakeLists.txt's WISH_BUILD_TESTS override).
add_subdirectory(
    "${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/googletest"
    "${CMAKE_BINARY_DIR}/googletest"
)

set_target_properties(gtest      PROPERTIES FOLDER extern)
set_target_properties(gtest_main PROPERTIES FOLDER extern)
set_target_properties(gmock      PROPERTIES FOLDER extern)
set_target_properties(gmock_main PROPERTIES FOLDER extern)

# Every test executable links gtest_main, and so compiles this in: a temporary
# directory per process, so tests can run in parallel (ctest -j).
target_sources(gtest_main INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/test_temp_dir.cpp>")

# One precompiled header (engine + GoogleTest) shared by every genie_add_test
# executable.
if(GENIE_ENABLE_PCH AND COMMAND target_precompile_headers)
  add_library(genie_test_pch STATIC test_pch.cpp)
  target_include_directories(genie_test_pch PRIVATE ${CMAKE_SOURCE_DIR})
  target_link_libraries(genie_test_pch PRIVATE genie_engine gtest gmock)
  target_precompile_headers(genie_test_pch PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/test_pch.hpp)
  set_target_properties(genie_test_pch PROPERTIES FOLDER tests)
endif()

# Test executables are many and each links the whole engine: a full PDB costs
# gigabytes of linker memory apiece. FASTLINK leaves the debug information in
# the object files, which is enough to debug them in the build tree.
if(MSVC)
  add_link_options($<$<CONFIG:Debug,RelWithDebInfo>:/DEBUG:FASTLINK>)
endif()

# One executable per module's test directory: every executable links the whole
# engine, so fewer of them means much less linking. Add new test files to the
# directory's existing executable.
macro(genie_add_test TESTNAME)
    add_executable(${TESTNAME} ${ARGN})
    target_include_directories(${TESTNAME} PRIVATE ${CMAKE_SOURCE_DIR})
    target_link_libraries(${TESTNAME} PRIVATE genie_engine gtest gmock gtest_main)
    # Drawing checks the sprites a layer keeps against their fields (spec/66 REN-3).
    gtest_discover_tests(${TESTNAME} PROPERTIES ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
    set_target_properties(${TESTNAME} PROPERTIES FOLDER tests)
    if(TARGET genie_test_pch)
      target_precompile_headers(${TESTNAME} REUSE_FROM genie_test_pch)
    endif()
endmacro()


# Counts of an idle frame (spec/66): needs the deferred renderer path.
if(GENIE_ENABLE_SDL3_GPU OR GENIE_ENABLE_SDL3_GL)
  genie_add_test(genie_frame_count_tests bench/test_frame_counts.cpp)
endif()

# The scripts that pack projects and build the site for the WebAssembly player.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND AND NOT EMSCRIPTEN)
  add_test(NAME genie_pack_project
      COMMAND ${Python3_EXECUTABLE} -m unittest test_pack_project test_build_site
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/tools/wasm)
endif()

# A player-only build (spec/20_webassembly) has no editor or tools, so only
# the tests of what it keeps, plus its own.
if(GENIE_PLAYER_ONLY)
  foreach(dir src/math/tests src/navigation/tests src/sketch/tests src/metadata/tests)
    add_subdirectory("${CMAKE_SOURCE_DIR}/${dir}" "${CMAKE_BINARY_DIR}/${dir}")
  endforeach()
  if(TARGET genie_app_client)
    genie_add_test(test_player player/test_player.cpp)
    target_link_libraries(test_player PRIVATE genie_app_options genie_app_client)
  endif()
  if(TARGET genie AND NOT EMSCRIPTEN)
    add_test(NAME genie_player_rejects_editor_mode
        COMMAND ${CMAKE_COMMAND} -DEXPECTED=2 "-DCMD=$<TARGET_FILE:genie>;--mode=editor"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
    # Plays the built demo, when there is one, in an offscreen window; exit
    # code 4 (no renderer in this environment) skips instead of failing.
    if(EXISTS "${CMAKE_SOURCE_DIR}/projects/demo/build/genie.project")
      add_test(NAME genie_player_runs_built_demo
          COMMAND $<TARGET_FILE:genie> --project=${CMAKE_SOURCE_DIR}/projects/demo/build
                  --exit_after_frames=30)
      set_tests_properties(genie_player_runs_built_demo PROPERTIES
          ENVIRONMENT "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy"
          SKIP_RETURN_CODE 4 TIMEOUT 120)
    endif()
  endif()
  return()
endif()

# genie_math has no dependency on wish/bison, so its tests are wired in
# directly (not through genie_add_test, which pulls in genie_engine).
add_subdirectory("${CMAKE_SOURCE_DIR}/src/math/tests" "${CMAKE_BINARY_DIR}/src/math/tests")

# genie_toolchains (spec/13_asset_toolchains/DESIGN.md) has no
# wish/SDL3/box2d/miniaudio dependency either, so its tests are wired in
# directly too, like src/math/tests above (see
# src/toolchains/tests/CMakeLists.txt).
add_subdirectory("${CMAKE_SOURCE_DIR}/src/toolchains/tests" "${CMAKE_BINARY_DIR}/src/toolchains/tests")

# genie_navigation (nav_grid.hpp) has no wish/bison dependency either, so
# its tests are wired in directly too, like src/math/tests above (see
# src/navigation/tests/CMakeLists.txt).
add_subdirectory("${CMAKE_SOURCE_DIR}/src/navigation/tests" "${CMAKE_BINARY_DIR}/src/navigation/tests")

# genie_sketch (cell masks, geometry, palette) has no wish/bison dependency
# either: wired in directly (see src/sketch/tests/CMakeLists.txt).
add_subdirectory("${CMAKE_SOURCE_DIR}/src/sketch/tests" "${CMAKE_BINARY_DIR}/src/sketch/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/metadata/tests" "${CMAKE_BINARY_DIR}/src/metadata/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/source_tree/tests" "${CMAKE_BINARY_DIR}/src/source_tree/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/baked/tests" "${CMAKE_BINARY_DIR}/src/baked/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/i18n/tests" "${CMAKE_BINARY_DIR}/src/i18n/tests")
# The script debugger (spec/58_script_debugger) needs only the script VM:
# wired in directly too.
if(GENIE_ENABLE_SCRIPT_DEBUGGER)
  add_subdirectory("${CMAKE_SOURCE_DIR}/src/script_debug/tests" "${CMAKE_BINARY_DIR}/src/script_debug/tests")
endif()

# Colocated with their source, like src/math/tests -- but these do need
# genie_engine (bison classes), so they use genie_add_test (defined above).
add_subdirectory("${CMAKE_SOURCE_DIR}/src/config/tests" "${CMAKE_BINARY_DIR}/src/config/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/platform/tests" "${CMAKE_BINARY_DIR}/src/platform/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/assets/tests" "${CMAKE_BINARY_DIR}/src/assets/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/audio/tests" "${CMAKE_BINARY_DIR}/src/audio/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/physics/tests" "${CMAKE_BINARY_DIR}/src/physics/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/vision/tests" "${CMAKE_BINARY_DIR}/src/vision/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/animation/tests" "${CMAKE_BINARY_DIR}/src/animation/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/particle/tests" "${CMAKE_BINARY_DIR}/src/particle/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/scripting/tests" "${CMAKE_BINARY_DIR}/src/scripting/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/input/tests" "${CMAKE_BINARY_DIR}/src/input/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/scene/tests" "${CMAKE_BINARY_DIR}/src/scene/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/game_ui/tests" "${CMAKE_BINARY_DIR}/src/game_ui/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/events/tests" "${CMAKE_BINARY_DIR}/src/events/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/logging/tests" "${CMAKE_BINARY_DIR}/src/logging/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/editor/tests" "${CMAKE_BINARY_DIR}/src/editor/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/mcp/tests" "${CMAKE_BINARY_DIR}/src/mcp/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/net/tests" "${CMAKE_BINARY_DIR}/src/net/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/server/tests" "${CMAKE_BINARY_DIR}/src/server/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/persistence/tests" "${CMAKE_BINARY_DIR}/src/persistence/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/ui/tests" "${CMAKE_BINARY_DIR}/src/ui/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/imgui/tests" "${CMAKE_BINARY_DIR}/src/imgui/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/render/tests" "${CMAKE_BINARY_DIR}/src/render/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/packaging/tests" "${CMAKE_BINARY_DIR}/src/packaging/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/perf/tests" "${CMAKE_BINARY_DIR}/src/perf/tests")
add_subdirectory("${CMAKE_SOURCE_DIR}/src/extensions/tests" "${CMAKE_BINARY_DIR}/src/extensions/tests")

# Each project extension's own tests/ (spec/41_project_extensions).
foreach(dir IN LISTS GENIE_EXTENSION_DIRS)
  file(GLOB_RECURSE extension_tests CONFIGURE_DEPENDS "${dir}/tests/*.cpp")
  if(extension_tests)
    get_filename_component(name "${dir}" NAME)
    genie_extension_id("${name}" id)
    genie_add_test(genie_ext_${id}_tests ${extension_tests})
    target_link_libraries(genie_ext_${id}_tests PRIVATE genie_ext_${id})
    target_compile_definitions(genie_ext_${id}_tests PRIVATE GENIE_DEMO_ASSETS_DIR="${dir}/assets")
  endif()
endforeach()

add_subdirectory("${CMAKE_SOURCE_DIR}/src/video/tests" "${CMAKE_BINARY_DIR}/src/video/tests")

# field_array_view.hpp bridges genie_math to bison::dynamic, so (unlike
# src/math/tests above) it needs bison and is wired in via genie_add_test.
add_subdirectory("${CMAKE_SOURCE_DIR}/src/math/tests_dynamic" "${CMAKE_BINARY_DIR}/src/math/tests_dynamic")

# The genie application (spec/26_genie_app_and_demos): its options, its
# client half against a headless server on a project, and the real binary.
if(TARGET genie_app_options)
  genie_add_test(test_app_options test_app_options.cpp)
  target_link_libraries(test_app_options PRIVATE genie_app_options)
  genie_add_test(test_app_client test_app_client.cpp)
  target_link_libraries(test_app_client PRIVATE genie_app_client)
endif()
if(TARGET genie AND NOT EMSCRIPTEN)
  # Exit codes need no window: they are checked before the renderer starts.
  add_test(NAME genie_app_exit_code_bad_option
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=2 "-DCMD=$<TARGET_FILE:genie>;--mode=bogus"
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
endif()
# These open the demo or bake, finding both through the build tree: a
# relocatable build (GENIE_RELOCATABLE) looks beside the executable instead,
# which .github/scripts/release-smoke.sh checks on the installed archive.
if(TARGET genie AND NOT EMSCRIPTEN AND NOT GENIE_RELOCATABLE)
  add_test(NAME genie_app_exit_code_missing_scene
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=3
              "-DCMD=$<TARGET_FILE:genie>;--mode=game;--scene=scenes/none.scene"
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  add_test(NAME genie_app_list_scenes
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=0 "-DCMD=$<TARGET_FILE:genie>;--list_scenes" -DOUTPUT_MATCH=scenes/hub.scene
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  # --build fails (exit 1) on a project that declares no startup package.
  add_test(NAME genie_app_build_needs_startup_package
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=1
              "-DCMD=$<TARGET_FILE:genie>;--project=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/no_startup_package;--build"
              "-DOUTPUT_MATCH=startup_package"
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  # An asset that fails to bake while the project opens is an engine log error,
  # which the Log panel and MCP show.
  set(genie_broken_asset_dir ${CMAKE_CURRENT_BINARY_DIR}/broken_asset)
  file(WRITE ${genie_broken_asset_dir}/genie.project [[{"name": "Broken", "format": 1, "startup_scene": "scenes/none.scene"}]])
  file(WRITE ${genie_broken_asset_dir}/assets/scenes/none.scene
      [[{"genie_scene": 1, "fields": {}, "layers": []}]])
  file(WRITE ${genie_broken_asset_dir}/assets/scenes/none.meta
      [[{"toolchain": "scene", "sources": [{"role": "scene", "path": "none.scene"}]}]])
  file(WRITE ${genie_broken_asset_dir}/assets/bad.meta
      [[{"toolchain": "script", "sources": [{"role": "script", "path": "missing.py"}]}]])
  add_test(NAME genie_app_logs_bake_failures
      COMMAND $<TARGET_FILE:genie> --project=${genie_broken_asset_dir} --exit_after_frames=2)
  set_tests_properties(genie_app_logs_bake_failures PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy"
      PASS_REGULAR_EXPRESSION "error \\[assets\\][^\n]*FAILED" SKIP_RETURN_CODE 4 TIMEOUT 120)
  # --new_project creates a project that the baker bakes and --build packs
  # (docs/releases.md); it cannot be combined with --project.
  set(genie_new_project_dir ${CMAKE_CURRENT_BINARY_DIR}/new_project/my_game)
  add_test(NAME genie_app_new_project_clean
      COMMAND ${CMAKE_COMMAND} -E rm -rf ${CMAKE_CURRENT_BINARY_DIR}/new_project)
  set_tests_properties(genie_app_new_project_clean PROPERTIES FIXTURES_SETUP genie_new_project)
  add_test(NAME genie_app_new_project_builds
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=0
              "-DCMD=$<TARGET_FILE:genie>;--new_project=${genie_new_project_dir};--build"
              "-DOUTPUT_MATCH=created project"
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  set_tests_properties(genie_app_new_project_builds PROPERTIES FIXTURES_REQUIRED genie_new_project)
  add_test(NAME genie_app_new_project_conflicts_with_project
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=2
              "-DCMD=$<TARGET_FILE:genie>;--new_project=${genie_new_project_dir}_2;--project=."
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  # A backend that cannot start is exit code 4, not a crash: what the tests
  # below skip on.
  add_test(NAME genie_app_exits_4_without_a_renderer
      COMMAND ${CMAKE_COMMAND} -DEXPECTED=4
              "-DCMD=$<TARGET_FILE:genie>;--mode=game;--exit_after_frames=1"
              -P ${CMAKE_CURRENT_SOURCE_DIR}/check_exit_code.cmake)
  set_tests_properties(genie_app_exits_4_without_a_renderer PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=no_such_driver;SDL_AUDIODRIVER=dummy" TIMEOUT 120)
  # Plays the demo hub for 30 frames in an offscreen window; exit code 4
  # (no renderer in this environment) skips instead of failing.
  add_test(NAME genie_app_runs_demo_hub_in_game_mode
      COMMAND $<TARGET_FILE:genie> --mode=game --exit_after_frames=30)
  set_tests_properties(genie_app_runs_demo_hub_in_game_mode PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;SDL_AUDIODRIVER=dummy"
      SKIP_RETURN_CODE 4 TIMEOUT 120)
endif()

# Session-content readers go through vfs (spec/36_asset_packages step 1).
add_test(NAME genie_no_direct_file_reads
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/check_direct_file_reads.cmake)

# Asset importers (tools/import, docs/importing.md): optional, needs Python
# with Pillow; exits 77 (skipped) without it.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME tmx_import
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/import/test_tmx_import.py)
  set_tests_properties(tmx_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  add_test(NAME aseprite_import
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/import/test_aseprite_import.py)
  set_tests_properties(aseprite_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  add_test(NAME sheet_import
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/import/test_sheet_import.py)
  set_tests_properties(sheet_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Its render tests also need Blender's bpy module and skip without it.
  add_test(NAME glb_import
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/import/test_glb_import.py)
  set_tests_properties(glb_import PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  if(TARGET genie_asset_processor)
    set_tests_properties(tmx_import aseprite_import sheet_import glb_import PROPERTIES
        ENVIRONMENT "GENIE_ASSET_PROCESSOR=$<TARGET_FILE:genie_asset_processor>")
  endif()
endif()

add_subdirectory("${CMAKE_SOURCE_DIR}/tests/demo_content" "${CMAKE_BINARY_DIR}/tests/demo_content")
if(TARGET genie AND NOT EMSCRIPTEN)
  add_subdirectory("${CMAKE_SOURCE_DIR}/tests/demo_scenes" "${CMAKE_BINARY_DIR}/tests/demo_scenes")
endif()

# Screenshot regression tests of the demo project (spec/26_genie_app_and_demos
# DESIGN.md section 7): run the real genie app per native backend; a backend
# this environment cannot open is skipped.
if(TARGET genie AND NOT EMSCRIPTEN)
  add_executable(test_demo_lighting test_demo_lighting.cpp)
  target_include_directories(test_demo_lighting PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_lighting PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_lighting PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_lighting genie)
  gtest_discover_tests(test_demo_lighting PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_lighting PROPERTIES FOLDER tests)

  add_executable(test_isometric_pixels test_isometric_pixels.cpp)
  target_include_directories(test_isometric_pixels PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_isometric_pixels PRIVATE gtest gtest_main)
  target_compile_definitions(test_isometric_pixels PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_isometric_pixels genie genie_asset_processor)
  gtest_discover_tests(test_isometric_pixels PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window)
  set_target_properties(test_isometric_pixels PROPERTIES FOLDER tests)

  add_executable(test_demo_visibility test_demo_visibility.cpp)
  target_include_directories(test_demo_visibility PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_visibility PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_visibility PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_visibility genie)
  gtest_discover_tests(test_demo_visibility PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_visibility PROPERTIES FOLDER tests)

  add_executable(test_demo_cull_volumes test_demo_cull_volumes.cpp)
  target_include_directories(test_demo_cull_volumes PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_cull_volumes PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_cull_volumes PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_cull_volumes genie)
  gtest_discover_tests(test_demo_cull_volumes PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_cull_volumes PROPERTIES FOLDER tests)

  add_executable(test_demo_ui test_demo_ui.cpp)
  target_include_directories(test_demo_ui PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_ui PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_ui PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_ui genie)
  gtest_discover_tests(test_demo_ui PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_ui PROPERTIES FOLDER tests)
endif()

# The demo's saving & loading scene played in-process with its scripts
# (spec/43_persistence PLAN.md step 8).
if(TARGET genie AND NOT EMSCRIPTEN)
  genie_add_test(test_demo_persistence test_demo_persistence.cpp)
  target_compile_definitions(test_demo_persistence PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_persistence genie_demo_assets)
endif()

# The demo's triggers scene played in-process with its scripts.
if(TARGET genie AND NOT EMSCRIPTEN)
  genie_add_test(test_demo_triggers test_demo_triggers.cpp)
  target_compile_definitions(test_demo_triggers PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_triggers genie_demo_assets)
endif()

# The demo's worlds scenes: walking from one into the next.
if(TARGET genie AND NOT EMSCRIPTEN)
  genie_add_test(test_demo_worlds test_demo_worlds.cpp)
  target_compile_definitions(test_demo_worlds PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_worlds genie_demo_assets)
endif()

# The chess example's rules and chess engine, in the engine's script VM.
genie_add_test(test_example_chess test_example_chess.cpp)
target_compile_definitions(test_example_chess PRIVATE GENIE_CHESS_PROJECT_DIR="${CMAKE_SOURCE_DIR}/examples/chess")

if(Python3_FOUND)
  add_test(NAME example_chess_engine_rules
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/chess/tests/test_computer.py)
endif()

# The chess example played with real clicks through the MCP server's
# `send_input`: a checkmate, a stalemate, a game against the
# computer, settings that survive a restart, a phone, and a network game of two apps.
if(TARGET genie AND NOT EMSCRIPTEN AND Python3_FOUND)
  # Baked once, before the games run side by side with --rebake=false.
  add_custom_target(genie_chess_assets ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/examples/chess/resources
      COMMAND genie_asset_processor --assets_dir=${CMAKE_SOURCE_DIR}/examples/chess/assets
          --output_dir=${CMAKE_SOURCE_DIR}/examples/chess/resources
      VERBATIM)
  add_dependencies(genie_chess_assets genie_asset_processor)
  set(chess_games local draw computer settings touch)
  if(GENIE_ENABLE_NET)
    list(APPEND chess_games network)
  endif()
  foreach(game ${chess_games})
    add_test(NAME example_chess_${game}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/chess/tests/play.py $<TARGET_FILE:genie>
            ${CMAKE_SOURCE_DIR}/examples/chess ${game})
    set_tests_properties(example_chess_${game} PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window SKIP_RETURN_CODE 77)
  endforeach()
endif()

# The billiards example's rules and spin, in the engine's script VM.
genie_add_test(test_example_billiards test_example_billiards.cpp)
target_compile_definitions(test_example_billiards PRIVATE
    GENIE_BILLIARDS_PROJECT_DIR="${CMAKE_SOURCE_DIR}/examples/billiards")

# The billiards example played with real clicks: a match, the 8 won and lost,
# fouls, settings that survive a restart, a phone; and its physics: the preview against
# the shot, and full breaks.
if(TARGET genie AND NOT EMSCRIPTEN AND Python3_FOUND)
  # Baked once, before the tests start games with --rebake=false.
  add_custom_target(genie_billiards_assets ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/examples/billiards/resources
      COMMAND genie_asset_processor --assets_dir=${CMAKE_SOURCE_DIR}/examples/billiards/assets
          --output_dir=${CMAKE_SOURCE_DIR}/examples/billiards/resources
      VERBATIM)
  add_dependencies(genie_billiards_assets genie_asset_processor)
  foreach(game match win lose fouls settings touch preview breaks)
    add_test(NAME example_billiards_${game}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/billiards/tests/play.py $<TARGET_FILE:genie>
            ${CMAKE_SOURCE_DIR}/examples/billiards ${game})
    set_tests_properties(example_billiards_${game} PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                         SKIP_RETURN_CODE 77)
  endforeach()
endif()

# The platformer example: all nine levels start from the menu; the hero runs,
# jumps and collects, and the pause stops the game; the level buttons show the
# results of a save; fingers play on the touch controls; a wide screen shows
# nothing beside a level.
if(TARGET genie AND NOT EMSCRIPTEN AND Python3_FOUND)
  add_custom_target(genie_platformer_assets ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/examples/platformer/resources
      COMMAND genie_asset_processor --assets_dir=${CMAKE_SOURCE_DIR}/examples/platformer/assets
          --output_dir=${CMAKE_SOURCE_DIR}/examples/platformer/resources
      VERBATIM)
  add_dependencies(genie_platformer_assets genie_asset_processor)
  foreach(game levels hero moves patrol traps results touch wide)
    add_test(NAME example_platformer_${game}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/platformer/tests/play.py $<TARGET_FILE:genie>
            ${CMAKE_SOURCE_DIR}/examples/platformer ${game})
    set_tests_properties(example_platformer_${game} PROPERTIES TIMEOUT 120 RESOURCE_LOCK genie_window
                         SKIP_RETURN_CODE 77)
  endforeach()
endif()

# The arcade example: four devices join, and each moves its own hero; one explores the dark room, takes
# its stairs, fights, and is hunted; a party opens doors, loses a hero and goes on below;
# and all kinds of monsters, 80 at once;
# and what they drop gives points until the torch is dead; and one finds powers, chests, gates and spikes;
# and two go through the menus, and one with fingers on a phone; and one runs through each level from its start to its stairs.
if(TARGET genie AND NOT EMSCRIPTEN AND Python3_FOUND)
  add_test(NAME example_arcade_plans
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/arcade/tests/check_levels.py)
  add_custom_target(genie_arcade_assets ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_SOURCE_DIR}/examples/arcade/resources
      COMMAND genie_asset_processor --assets_dir=${CMAKE_SOURCE_DIR}/examples/arcade/assets
          --output_dir=${CMAKE_SOURCE_DIR}/examples/arcade/resources
      VERBATIM)
  add_dependencies(genie_arcade_assets genie_asset_processor)
  foreach(game join dark stairs fight hunt party below strains horde torch traps menu touch level_1 level_2
          level_3 level_4 level_5 level_6 level_7 level_8 level_9)
    add_test(NAME example_arcade_${game}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/examples/arcade/tests/play.py $<TARGET_FILE:genie>
            ${CMAKE_SOURCE_DIR}/examples/arcade ${game})
    set_tests_properties(example_arcade_${game} PROPERTIES TIMEOUT 240 RESOURCE_LOCK genie_window
                         SKIP_RETURN_CODE 77)
  endforeach()
endif()

# Two genie processes play the demo's multiplayer scene over UDP on
# localhost (spec/39_networking PLAN.md step 12).
if(TARGET genie AND NOT EMSCRIPTEN AND GENIE_ENABLE_NET)
  add_executable(test_demo_multiplayer test_demo_multiplayer.cpp)
  target_include_directories(test_demo_multiplayer PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_multiplayer PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_multiplayer PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_multiplayer genie)
  gtest_discover_tests(test_demo_multiplayer PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_multiplayer PROPERTIES FOLDER tests)
endif()

# The demo project's packages (spec/36_asset_packages PLAN.md step 13): build a
# copy with --build, then compare the packaged player with the loose project.
if(TARGET genie AND NOT EMSCRIPTEN)
  add_executable(test_demo_packages test_demo_packages.cpp)
  target_include_directories(test_demo_packages PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
  target_link_libraries(test_demo_packages PRIVATE gtest gtest_main stb_image)
  target_compile_definitions(test_demo_packages PRIVATE GENIE_APP="$<TARGET_FILE:genie>"
      GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
  add_dependencies(test_demo_packages genie)
  gtest_discover_tests(test_demo_packages PROPERTIES TIMEOUT 300 RESOURCE_LOCK genie_window
                       ENVIRONMENT "GENIE_CHECK_SPRITE_ITEMS=1")
  set_target_properties(test_demo_packages PROPERTIES FOLDER tests)
endif()
