genie_add_test(genie_video_tests test_ffmpeg_smoke.cpp test_video_classes.cpp test_video_manager.cpp)

# test_ffmpeg_smoke.cpp includes libav* headers directly to test the vendored
# dependency itself, ahead of video_manager existing to wrap it. FFmpeg is
# linked PRIVATE into genie_core (video_manager.hpp is pimpl'd, so no other
# consumer of genie_core needs the headers) -- this test needs its own
# explicit link to see FFmpeg's include directories, mirroring
# src/audio/tests/CMakeLists.txt's identical miniaudio link for
# test_miniaudio_smoke.cpp.
target_link_libraries(genie_video_tests PRIVATE PkgConfig::FFMPEG)
target_compile_definitions(genie_video_tests PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
