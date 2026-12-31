genie_add_test(genie_input_tests test_sdl_input_smoke.cpp test_input_config.cpp test_input_manager.cpp
    test_input_gesture_recognizer.cpp test_input_injector.cpp test_cursor_manager.cpp
    test_touch_overlay.cpp)

# test_sdl_input_smoke.cpp includes <SDL3/SDL.h> directly to smoke-test the
# vendored dependency itself, headless (SDL_INIT_EVENTS only, no video/
# window) -- mirrors test_box2d_smoke.cpp/test_miniaudio_smoke.cpp. Unlike
# those two, no extra target_link_libraries call is needed here: SDL3 is
# already a PUBLIC dependency of wish_server (see src/CMakeLists.txt's
# comment on input_manager's own linkage), and genie_add_test already
# links genie_engine, which pulls that in transitively.
