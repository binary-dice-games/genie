# Validation of the committed demo asset pack (spec/26_genie_app_and_demos
# DESIGN.md section 7). Needs only genie_toolchains (no wish/SDL), like
# src/toolchains/tests.
add_executable(test_demo_content test_demo_content.cpp)
target_include_directories(test_demo_content PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/single_include)
target_link_libraries(test_demo_content PRIVATE genie_toolchains gtest gtest_main)
target_compile_definitions(test_demo_content PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
gtest_discover_tests(test_demo_content DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 300)
set_target_properties(test_demo_content PROPERTIES FOLDER tests)

# Generator determinism (generate.py --check): optional, needs Python with
# Pillow, numpy and fontTools; exits 77 (skipped) without them.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME demo_content_generators_are_deterministic
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/demo_content/generate.py --check)
  set_tests_properties(demo_content_generators_are_deterministic PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()
