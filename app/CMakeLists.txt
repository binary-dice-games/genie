# genie app -- genie's equivalent of the wish app. Standalone mode only for
# now: fuses server and client into one process with no transport, so it
# always needs the SDL3 renderer (mirrors wish-cli's standalone subcommand,
# which is SDL3-only for the same reason -- see wish_standalone_app.cpp).
if(WISH_ENABLE_SDL3)
  add_executable(genie main.cpp)
  target_include_directories(genie PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/extern/wish/src
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison
  )
  target_link_libraries(genie PRIVATE genie_engine gflags)
  set_target_properties(genie PROPERTIES FOLDER app)
  # Lets the demo scene (main.cpp) locate the checked-in resources/*.png
  # textures at runtime regardless of the process's working directory.
  target_compile_definitions(genie PRIVATE GENIE_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources")
endif()
