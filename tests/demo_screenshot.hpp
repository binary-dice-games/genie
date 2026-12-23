// MIT License © 2026 Binary Dice Games
/**
 * @file demo_screenshot.hpp
 * @brief Shared helper of the demo screenshot tests
 *        (spec/26_genie_app_and_demos DESIGN.md section 7): runs the real
 *        `genie` app on a demo scene in game mode for a few frames with one
 *        native SDL3 backend (`--exit_after_frames`, `--screenshot`) and
 *        loads the last frame.
 *
 * Include after defining STB_IMAGE_IMPLEMENTATION in exactly one source of
 * the test executable. Needs the GENIE_APP and GENIE_DEMO_PROJECT_DIR
 * compile definitions. A backend this environment cannot open makes the app
 * exit with code 4: render() then returns `available == false` for the test
 * to skip. Set GENIE_DEMO_SCREENSHOT_DIR to keep the PNGs.
 */
#pragma once

#include <gtest/gtest.h>

#include <stb_image.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace demo_screenshot {

namespace fs = std::filesystem;

/// An RGBA8 screenshot.
struct image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  const uint8_t* px(int x, int y) const { return &rgba[(static_cast<size_t>(y) * w + x) * 4]; }
  /// Mean luminance over a box.
  double mean(int x0, int y0, int x1, int y1) const {
    double sum = 0;
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x, ++n) {
        const uint8_t* p = px(x, y);
        sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
      }
    return n ? sum / n : 0.0;
  }
};

/**
 * @brief Copies the demo project (for render()'s @p project, with
 *        `rebake`) with edits to one of its files, for a scene whose timing
 *        would make the picture depend on the machine's speed.
 *
 * @param tag   Distinguishes the copies of one test.
 * @param file  The file to edit, relative to the project.
 * @param edits Text to replace and its replacement; missing text is a test
 *              failure.
 * @return The copy's directory, under the test's temporary directory.
 */
inline std::string edited_project(const std::string& tag, const fs::path& file,
                                  const std::vector<std::pair<std::string, std::string>>& edits) {
  const fs::path source = GENIE_DEMO_PROJECT_DIR;
  const fs::path project = fs::temp_directory_path() / ("genie_demo_project_" + tag);
  fs::remove_all(project);
  fs::create_directories(project);
  fs::copy(source / "genie.project", project / "genie.project");
  fs::copy(source / "assets", project / "assets", fs::copy_options::recursive);
  // With the baked files, the rebake only bakes the edited one.
  if (fs::exists(source / "resources"))
    fs::copy(source / "resources", project / "resources", fs::copy_options::recursive);
  std::string text;
  {
    std::ifstream in(project / file, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  for (const auto& [from, to] : edits) {
    const size_t at = text.find(from);
    if (at == std::string::npos) {
      ADD_FAILURE() << file << " has no \"" << from << "\"";
      continue;
    }
    text.replace(at, from.size(), to);
  }
  std::ofstream(project / file, std::ios::binary) << text;
  return project.string();
}

/// render()'s outcome: the screenshot, or why the backend was unavailable.
struct render_result {
  bool available = false;
  std::string why;
  image img;
};

/**
 * @brief Runs the genie app on @p scene with @p renderer and loads its
 *        screenshot.
 *
 * @p project and @p rebake run a copy of the demo project (a test that
 * edits a scene) instead of the committed, already baked one.
 * @param renderer `sdl3_gpu` or `sdl3_gl`.
 * @param scene    Scene name under the demo's `scenes/` (no extension).
 * @param extra    Extra command-line flags (e.g. `--lang=ja --width=960`).
 * @param tag      Distinguishes the PNG names of several renders of one
 *                 scene in one test.
 * @param config   More members of the run's JSON config file, each with a
 *                 leading comma (e.g. `, "render": {...}`).
 * @return The screenshot; a crash, a non-zero exit other than 4, a script
 *         error or a missing PNG also records a test failure.
 */
inline render_result render(const std::string& renderer, const std::string& scene, const std::string& extra = {},
                            const std::string& tag = {}, const std::string& project = GENIE_DEMO_PROJECT_DIR,
                            bool rebake = false, const std::string& config = {}) {
  render_result r;
  // Parameterized test names contain '/': keep them out of the file name.
  std::string test_name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
  std::replace(test_name.begin(), test_name.end(), '/', '_');
  const std::string stem = renderer + "_" + scene + (tag.empty() ? "" : "_" + tag);
  fs::path out = fs::temp_directory_path() / ("genie_demo_" + stem + "_" + test_name + ".png");
  if (const char* dir = std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
    out = fs::path(dir) / (stem + ".png");
  fs::remove(out);
  // Script time limits are wall-clock: on a busy machine (software rendering,
  // tests in parallel) the game's own would stop scripts that do nothing wrong.
  const fs::path config_file = fs::temp_directory_path() / ("genie_demo_" + stem + "_" + test_name + ".json");
  std::ofstream(config_file) << R"({"scripting": {"callback_ms": 10000, "frame_ms": 10000})" << config << "}";
  const fs::path log = fs::temp_directory_path() / ("genie_demo_" + stem + "_" + test_name + ".log");
#ifdef _WIN32
  // cmd.exe has no `VAR=value cmd` prefix: set the environment directly.
  if (!std::getenv("SDL_VIDEODRIVER")) _putenv_s("SDL_VIDEODRIVER", "offscreen");
  _putenv_s("SDL_AUDIODRIVER", "dummy");
  // The outer quotes keep cmd.exe from stripping the inner ones.
  const std::string env_prefix = "\"";
  const std::string env_suffix = "\"";
#else
  const std::string env_prefix = "SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} SDL_AUDIODRIVER=dummy ";
  const std::string env_suffix;
#endif
  const std::string cmd = env_prefix + "\"" + std::string(GENIE_APP) + "\" --project=\"" +
      project + "\" --mode=game --renderer=" + renderer + " --scene=scenes/" + scene +
      ".scene --exit_after_frames=45 " + (rebake ? "--rebake " : "--rebake=false ") + "--config=\"" + config_file.string() +
      "\" " + extra + " --screenshot=\"" + out.string() + "\" > \"" +
      log.string() + "\" 2>&1" + env_suffix;
  int status = std::system(cmd.c_str());
#ifdef _WIN32
  int code = status;
#else
  int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  if (code == 4) {
    r.why = renderer + " unavailable here (exit 4)";
    return r;
  }
  // Any other failure (a crash, e.g. a shader that fails to compile) is a
  // test failure, not an unavailable backend.
  EXPECT_EQ(code, 0) << renderer << " exited with " << code;
  // So is a demo script that an error stopped (the scene goes on without it).
  std::ifstream log_file(log);
  for (std::string line; std::getline(log_file, line);)
    if (line.find("error [script]") != std::string::npos) {
      std::string rest{std::istreambuf_iterator<char>(log_file), std::istreambuf_iterator<char>()};
      ADD_FAILURE() << scene << ": " << line << "\n" << rest;
      break;
    }
  if (!fs::exists(out)) {
    ADD_FAILURE() << renderer << " wrote no screenshot (exit " << code << ")";
    r.why = "no screenshot";
    return r;
  }
  int comp = 0;
  unsigned char* data = stbi_load(out.string().c_str(), &r.img.w, &r.img.h, &comp, 4);
  if (!data) {
    r.why = "screenshot did not decode";
    return r;
  }
  r.img.rgba.assign(data, data + static_cast<size_t>(r.img.w) * r.img.h * 4);
  stbi_image_free(data);
  r.available = true;
  if (!std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
    fs::remove(out);
  return r;
}

} // namespace demo_screenshot
