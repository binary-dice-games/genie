// MIT License © 2026 Binary Dice Games
// Smoke test for the vendored SDL3 dependency itself (spec/12_input/DESIGN.md)
// -- not genie::input_manager, which wraps it. Headless: only initializes the
// events/gamepad subsystems (no SDL_INIT_VIDEO), matching CI environments with
// no display, and asserts the global-query APIs input_manager relies on don't
// crash and report a sane (empty/false) state with no real keyboard/gamepad
// attached. Mirrors test_box2d_smoke.cpp/test_miniaudio_smoke.cpp's "exercise
// the vendored dependency directly" precedent.
#include <gtest/gtest.h>

#include <SDL3/SDL.h>

TEST(SDLInputSmokeTest, EventsAndGamepadSubsystemsInitHeadless) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));
  SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
}

TEST(SDLInputSmokeTest, KeyboardStateQueryDoesNotCrash) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  int num_keys = 0;
  const bool* keys = SDL_GetKeyboardState(&num_keys);
  EXPECT_NE(keys, nullptr);
  EXPECT_GT(num_keys, 0);
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST(SDLInputSmokeTest, MouseStateQueryDoesNotCrash) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  float x = 0.0f, y = 0.0f;
  SDL_MouseButtonFlags buttons = SDL_GetMouseState(&x, &y);
  (void)buttons;
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST(SDLInputSmokeTest, GamepadEnumerationReportsSaneCountOnACIBox) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  // No real controller attached in CI -- 0 is expected, but any
  // non-negative count (and no crash) is what this test actually pins
  // down.
  EXPECT_GE(count, 0);
  if (ids)
    SDL_free(ids);
  SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
}

TEST(SDLInputSmokeTest, TouchDeviceEnumerationReportsSaneCountOnACIBox) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS));
  int count = 0;
  SDL_TouchID* devices = SDL_GetTouchDevices(&count);
  // No real touchscreen attached in CI -- 0 is expected, but any
  // non-negative count (and no crash) is what this test actually pins
  // down; input_manager.cpp's sample_touch_from_sdl() relies on this
  // never crashing headlessly.
  EXPECT_GE(count, 0);
  if (devices)
    SDL_free(devices);
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST(SDLInputSmokeTest, SensorSubsystemInitsAndEnumeratesHeadlessly) {
  ASSERT_TRUE(SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_SENSOR));
  int count = 0;
  SDL_SensorID* sensors = SDL_GetSensors(&count);
  // No real accelerometer attached in CI -- 0 is expected, but any
  // non-negative count (and no crash) is what this test actually pins
  // down; input_manager.cpp's sample_accelerometer_from_sdl() relies on
  // this never crashing headlessly.
  EXPECT_GE(count, 0);
  if (sensors)
    SDL_free(sensors);
  SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_SENSOR);
}
