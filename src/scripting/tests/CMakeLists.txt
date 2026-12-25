genie_add_test(genie_scripting_tests
  test_coroutine_manager.cpp
  test_script_vm.cpp
  test_script_manager.cpp
)
target_compile_definitions(genie_scripting_tests PRIVATE
  GENIE_DEMO_SCRIPTS_DIR="${CMAKE_SOURCE_DIR}/projects/demo/assets/scripts")
