genie_add_test(genie_mcp_tests
  test_mcp.cpp
  test_mcp_http.cpp
  test_mcp_sketch.cpp
  test_mcp_metadata.cpp
  test_mcp_postfx.cpp
  test_mcp_packages.cpp
  test_mcp_strings.cpp
  test_mcp_world.cpp
)
# The HTTP test talks to the server with civetweb's own client API.
target_include_directories(genie_mcp_tests PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/civetweb/include)
target_link_libraries(genie_mcp_tests PRIVATE civetweb-c-library)
target_compile_definitions(genie_mcp_tests PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
add_dependencies(genie_mcp_tests genie_demo_assets)
target_compile_definitions(genie_mcp_tests PRIVATE GENIE_DEMO_RESOURCES="${CMAKE_SOURCE_DIR}/projects/demo/resources")
