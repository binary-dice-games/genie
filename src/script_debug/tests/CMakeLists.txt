# Script debugger (spec/58_script_debugger): the DAP transport and the debug
# engine over a bare script VM. No engine dependency, so wired in directly.
add_executable(genie_script_debugger_tests
  test_dap_transport.cpp
  test_script_debugger.cpp
  test_script_paths.cpp
)
target_include_directories(genie_script_debugger_tests PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_script_debugger_tests PRIVATE genie_script_debugger gtest gtest_main)
gtest_discover_tests(genie_script_debugger_tests)
set_target_properties(genie_script_debugger_tests PROPERTIES FOLDER tests)
