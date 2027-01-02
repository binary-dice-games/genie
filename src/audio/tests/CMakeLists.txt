genie_add_test(genie_audio_tests test_miniaudio_smoke.cpp test_audio_classes.cpp test_audio_manager.cpp
  test_browser_output.cpp)

# test_miniaudio_smoke.cpp includes <miniaudio.h> directly to test the
# vendored dependency itself, ahead of audio_manager existing to wrap it.
# miniaudio is linked PRIVATE into genie_core (audio_manager.hpp is
# pimpl'd, so no other consumer of genie_core needs the header) -- this
# test needs its own explicit link to see miniaudio's include directory.
# sound_test_clips.hpp encodes Ogg Vorbis clips with libvorbisenc.
target_link_libraries(genie_audio_tests PRIVATE miniaudio Vorbis::vorbisenc Vorbis::vorbis Ogg::ogg)
