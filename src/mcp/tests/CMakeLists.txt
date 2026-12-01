genie_add_test(genie_mcp_tests test_mcp.cpp)
genie_add_test(genie_mcp_http_tests test_mcp_http.cpp)
# The HTTP test talks to the server with civetweb's own client API.
target_include_directories(genie_mcp_http_tests PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/civetweb/include)
target_link_libraries(genie_mcp_http_tests PRIVATE civetweb-c-library)
genie_add_test(genie_mcp_sketch_tests test_mcp_sketch.cpp)
genie_add_test(genie_mcp_metadata_tests test_mcp_metadata.cpp)
target_compile_definitions(genie_mcp_metadata_tests PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
