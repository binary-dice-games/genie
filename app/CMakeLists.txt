# genie app -- genie's equivalent of a single-binary wish app: a
# genie::server (renderer + engine state) and a genie::client (the demo's
# application logic, app/demo_client.cpp) in one process, connected through
# an in-memory bison RMI transport. The renderer is chosen at runtime via
# --renderer (see main.cpp's make_renderer()).
if(WISH_ENABLE_SDL3 OR WISH_ENABLE_WEB)
  # The client half as its own library, so tests/ can drive the demo against
  # a headless server without the executable's flags/main().
  add_library(genie_demo_client STATIC
      demo_client.hpp
      demo_client.cpp
  )
  target_include_directories(genie_demo_client PUBLIC ${CMAKE_SOURCE_DIR})
  # genie_core only for the scene classes the client authors the demo scene
  # with (serialized locally, then uploaded); no engine state lives here.
  target_link_libraries(genie_demo_client PUBLIC genie_client genie_core)
  set_target_properties(genie_demo_client PROPERTIES FOLDER app)

  add_executable(genie main.cpp)
  target_include_directories(genie PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/extern/wish/src
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison
  )
  target_link_libraries(genie PRIVATE genie_server genie_demo_client gflags)
  set_target_properties(genie PROPERTIES FOLDER app)
  # Keeps resources/ freshly baked from assets/ before genie can be run
  # (DESIGN.md §17) -- see the top-level CMakeLists.txt's genie_assets
  # target.
  add_dependencies(genie genie_assets)
  # Where the demo client finds the baked resources/ it uploads to the
  # session, regardless of the process's working directory.
  target_compile_definitions(genie PRIVATE GENIE_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources")
endif()
