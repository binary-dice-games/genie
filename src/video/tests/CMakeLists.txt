genie_add_test(genie_video_tests test_ogg_video_decoder.cpp test_video_classes.cpp test_video_manager.cpp)

# ogv_test_clip.hpp encodes the test clips with libtheoraenc/libvorbisenc.
# genie_core links the codecs PRIVATE (only ogg_video_decoder.cpp includes
# their headers), so the tests link them explicitly; genie_theora holds the
# Theora encoder too.
target_link_libraries(genie_video_tests PRIVATE genie_theora Vorbis::vorbisenc Vorbis::vorbis Ogg::ogg)
target_compile_definitions(genie_video_tests PRIVATE GENIE_DEMO_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo")
