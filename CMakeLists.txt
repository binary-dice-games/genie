# https://cliutils.gitlab.io/modern-cmake/

cmake_minimum_required(VERSION 3.10...3.27)

project(
  Genie
  VERSION 0.1
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

option(GENIE_BUILD_TESTS "Build the genie tests" ON)

# genie only needs wish's SDL3-backed standalone mode for now (no transport,
# no web renderer, no bundled desktop apps/modules) -- keep wish's own test
# suite out of genie's default build.
set(WISH_BUILD_TESTS OFF CACHE BOOL "Build the wish tests" FORCE)

add_subdirectory(extern/wish)

# genie registers no out-of-tree wish modules of its own yet, but wish
# requires every add_subdirectory(wish) consumer to finalize app module
# registration itself (see wish/CMakeLists.txt's wish_finalize_app_modules()
# comment) -- wish-cli/wish-client/wish-standalone/wish_client_dll only
# exist once add_subdirectory(extern/wish) has run.
wish_finalize_app_modules()

add_subdirectory(src)
add_subdirectory(app)

if(GENIE_BUILD_TESTS)
  enable_testing()
  include(GoogleTest)
  add_subdirectory(tests)
endif()
