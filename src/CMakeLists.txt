# genie_engine — genie's 2D game engine layer on top of wish's client/server.
#
# Split the same way wish itself is split (wish_client / wish_server): the
# client half stays lightweight (no renderer, no UI elements), the server
# half pulls in the full wish_server stack. genie_standalone additionally
# needs wish_server for wish::standalone (src/standalone/standalone.hpp),
# which itself lives in the wish_server target.

add_library(genie_math INTERFACE
  math/vec2.hpp
  math/transform2d.hpp
  math/rect.hpp
)
target_include_directories(genie_math INTERFACE ${CMAKE_SOURCE_DIR})

add_library(genie_client STATIC
  client/genie_client.hpp
  client/genie_client.cpp
)
target_include_directories(genie_client PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_client PUBLIC wish_client)

add_library(genie_server STATIC
  server/genie_server.hpp
  server/genie_server.cpp
  server/genie_registry.hpp
  server/genie_registry.cpp
  assets/asset.hpp
  assets/asset.cpp
  assets/texture_asset.hpp
  assets/texture_asset.cpp
  assets/material_asset.hpp
  assets/material_asset.cpp
)
target_include_directories(genie_server PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_server PUBLIC wish_server genie_math)

add_library(genie_standalone STATIC
  standalone/genie_standalone.hpp
  standalone/genie_standalone.cpp
)
target_include_directories(genie_standalone PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_standalone PUBLIC wish_server)

# ── genie_engine — convenience interface target (client + server + standalone) ──
add_library(genie_engine INTERFACE)
target_link_libraries(genie_engine INTERFACE genie_client genie_server genie_standalone)
