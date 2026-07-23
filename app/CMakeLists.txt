# genie app -- genie's equivalent of the wish app. Standalone mode only for
# now: fuses server and client into one process with no transport, but the
# renderer itself is just a constructor parameter (wish::standalone takes
# any wish::renderer) -- so it builds against either backend, selected at
# runtime via --renderer (see main.cpp's make_renderer()), same as wish's
# own wish-cli (see src/web/DESIGN.md's "Runtime Renderer Selection").
if(WISH_ENABLE_SDL3 OR WISH_ENABLE_WEB)
  add_executable(genie main.cpp)
  target_include_directories(genie PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/extern/wish/src
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison
  )
  target_link_libraries(genie PRIVATE genie_engine gflags)
  set_target_properties(genie PROPERTIES FOLDER app)
  # Keeps resources/ freshly baked from assets/ before genie can be run
  # (DESIGN.md §17) -- see the top-level CMakeLists.txt's genie_assets
  # target.
  add_dependencies(genie genie_assets)
  # Lets the demo scene (main.cpp) locate the checked-in resources/*.png
  # textures at runtime regardless of the process's working directory.
  target_compile_definitions(genie PRIVATE GENIE_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources")
endif()
