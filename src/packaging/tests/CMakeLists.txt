genie_add_test(genie_packaging_tests test_vfs.cpp test_package_archive.cpp test_package_declaration.cpp
  test_package_builder.cpp test_package_manager.cpp
  test_package_scenes.cpp)
target_link_libraries(genie_packaging_tests PRIVATE miniz)
# The native downloader, against wish's HTTP server library.
if(TARGET libcurl AND TARGET civetweb-c-library AND NOT EMSCRIPTEN)
  target_sources(genie_packaging_tests PRIVATE test_curl_package_fetcher.cpp)
  target_link_libraries(genie_packaging_tests PRIVATE civetweb-c-library)
endif()
