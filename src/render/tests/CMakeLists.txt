# Only meaningful with the WebGL2 MRT deferred web backend compiled in (see
# the top-level CMakeLists.txt's GENIE_ENABLE_WEB_DEFERRED option): without
# it, neither web_gbuffer_protocol nor web_deferred_renderer are compiled.
if(GENIE_ENABLE_WEB_DEFERRED)
  genie_add_test(genie_web_gbuffer_protocol_tests test_web_gbuffer_protocol.cpp)
  genie_add_test(genie_web_deferred_renderer_tests test_web_deferred_renderer.cpp)
endif()
