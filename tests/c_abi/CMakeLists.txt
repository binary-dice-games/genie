# C ABI smoke test (spec/18_architecture_migration/PLAN.md step 12) --
# compiled as plain C and
# linked only against genie_client_dll (never a genie C++ target), proving
# the published C ABI alone is sufficient to build and drive real scene
# content, not just compile. See src/genie_client_c.cpp and
# include/genie_client_c.h.
if(GENIE_BUILD_SHARED)
  enable_language(C)
  add_executable(genie_c_abi_smoke_test smoke_test.c)
  target_link_libraries(genie_c_abi_smoke_test PRIVATE genie_client_dll)
  # bison_c.h/rmi_c.h are installed alongside genie_client_c.h (see the
  # genie_client_dll install() rule in src/CMakeLists.txt); reference them at
  # their in-tree location here since this target builds before any install.
  target_include_directories(genie_c_abi_smoke_test PRIVATE
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/include)
  set_target_properties(genie_c_abi_smoke_test PROPERTIES FOLDER tests)
  add_test(NAME genie_c_abi_smoke_test COMMAND genie_c_abi_smoke_test)
endif()
