# MIT License © 2026 Binary Dice Games
#
# Header-only C++ binding for genie's C ABI -- built entirely on the C ABI
# (genie_client_c.h / bison_c.h / rmi_c.h) plus the prebuilt genie_client_dll
# shared library, never on genie/wish/bison's compiled C++ sources. Only
# present when GENIE_BUILD_SHARED provides genie_client_dll to link against.
# Mirrors wish's own bindings/cpp/CMakeLists.txt.

add_library(genie_cpp INTERFACE)
target_include_directories(genie_cpp INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include                          # genie_client_c.h
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/include # bison_c.h / rmi_c.h
)
target_link_libraries(genie_cpp INTERFACE genie_client_dll)
target_compile_features(genie_cpp INTERFACE cxx_std_17)

add_executable(genie_cpp_binding_example examples/scene_smoke.cpp)
target_link_libraries(genie_cpp_binding_example PRIVATE genie_cpp)
set_target_properties(genie_cpp_binding_example PROPERTIES FOLDER "bindings/cpp/examples")

if(WIN32 OR MSYS OR CYGWIN)
  add_custom_command(TARGET genie_cpp_binding_example POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              $<TARGET_FILE:genie_client_dll>
              $<TARGET_FILE_DIR:genie_cpp_binding_example>
  )
endif()

if(GENIE_BUILD_TESTS)
  # Unlike wish_cpp's own binding tests (which spin up a real wish::server as
  # a counterpart process), a genie_cpp::session boots a full in-process
  # genie::standalone synchronously -- so this target only needs genie_cpp
  # (the C ABI) + gtest, never genie_engine.
  add_executable(genie_cpp_binding_tests tests/test_session.cpp)
  target_link_libraries(genie_cpp_binding_tests PRIVATE genie_cpp gtest gtest_main)
  set_target_properties(genie_cpp_binding_tests PROPERTIES FOLDER "bindings/cpp/tests")
  if(WIN32 OR MSYS OR CYGWIN)
    add_custom_command(TARGET genie_cpp_binding_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:genie_client_dll>
                $<TARGET_FILE_DIR:genie_cpp_binding_tests>
    )
  endif()
  gtest_discover_tests(genie_cpp_binding_tests)
endif()
