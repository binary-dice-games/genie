// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_packages.cpp
 * @brief End-to-end tests of the demo project's packages
 *        (spec/36_asset_packages PLAN.md step 13): the real `genie` app
 *        builds a copy of `projects/demo` with `--build`, and the packaged
 *        player renders the same frames as the loose project.
 *
 *  - `--build` exits 0 and writes the five declared packages and the
 *    catalog; a second build writes no package.
 *  - Per native backend: `tilemap` (linked to `tilesets`) and `audio`
 *    (linked to `ambience`) load from the packages and render like the
 *    loose files. Once their camera has settled both scenes are nearly
 *    still; a few idle animation pixels still drift with wall-clock time, so
 *    under 1% of the pixels may differ.
 *
 * A backend this environment cannot open makes the app exit with code 4;
 * that case is skipped.
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

/// Test-unique scratch name ('/' of parameterized names removed).
std::string test_tag() {
  const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
  std::string tag = std::string(info->test_suite_name()) + "_" + info->name();
  std::replace(tag.begin(), tag.end(), '/', '_');
  return tag;
}

struct run_result {
  int code = -1;
  std::string output;
};

/// Runs the genie app with @p args; captures stdout and stderr.
run_result run_genie(const std::string& args, const fs::path& log) {
#ifdef _WIN32
  if (!std::getenv("SDL_VIDEODRIVER"))
    _putenv_s("SDL_VIDEODRIVER", "offscreen");
  _putenv_s("SDL_AUDIODRIVER", "dummy");
  const std::string env_prefix = "\"";
  const std::string env_suffix = "\"";
#else
  const std::string env_prefix = "SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} SDL_AUDIODRIVER=dummy ";
  const std::string env_suffix;
#endif
  const std::string cmd =
      env_prefix + "\"" + std::string(GENIE_APP) + "\" " + args + " > \"" + log.string() + "\" 2>&1" + env_suffix;
  const int status = std::system(cmd.c_str());
  run_result r;
#ifdef _WIN32
  r.code = status;
#else
  r.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  std::ifstream in(log);
  std::stringstream ss;
  ss << in.rdbuf();
  r.output = ss.str();
  return r;
}

/// A copy of the demo project's sources (no resources/ or build/) in a
/// test-unique temp directory, deleted at the end.
class DemoPackagesFixture : public ::testing::Test {
 protected:
  void SetUp() override {
    root_ = fs::temp_directory_path() / ("genie_demo_packages_" + test_tag());
    fs::remove_all(root_);
    fs::create_directories(root_);
    const fs::path src = GENIE_DEMO_PROJECT_DIR;
    fs::copy(src / "assets", root_ / "assets", fs::copy_options::recursive);
    fs::copy_file(src / "genie.project", root_ / "genie.project");
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  run_result build() { return run_genie("--project=\"" + root_.string() + "\" --build", root_ / "build.log"); }
  fs::path packages_dir() const { return root_ / "build" / "packages"; }

  fs::path root_;
};

class DemoPackagesRenderTest : public DemoPackagesFixture, public ::testing::WithParamInterface<const char*> {};

struct image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
};

/// The frame compared: the camera eases to its place in about the first 30,
/// and until then a faster run shows the scene a few pixels off.
constexpr int kSettledFrame = 120;

/// Renders @p scene of @p project; false (with @p why) when the backend is
/// unavailable here.
bool render(const fs::path& project, const std::string& renderer, const std::string& scene, image& out,
            std::string& why) {
  const fs::path png = project.parent_path() / (project.filename().string() + "_" + scene + ".png");
  fs::remove(png);
  const auto r = run_genie(
      "--project=\"" + project.string() + "\" --mode=game --renderer=" + renderer + " --scene=scenes/" + scene +
          ".scene --max_fps=60 --exit_after_frames=" + std::to_string(kSettledFrame) +
          " --rebake=false --screenshot=\"" + png.string() + "\"",
      project.parent_path() / (project.filename().string() + "_" + scene + ".log"));
  if (r.code == 4) {
    why = renderer + " unavailable here (exit 4)";
    return false;
  }
  EXPECT_EQ(r.code, 0) << r.output;
  // A package that fails to mount fails the scene load.
  EXPECT_EQ(r.output.find("cannot load scene"), std::string::npos) << r.output;
  int comp = 0;
  unsigned char* data = stbi_load(png.string().c_str(), &out.w, &out.h, &comp, 4);
  if (!data) {
    ADD_FAILURE() << "no screenshot of " << scene << " from " << project << "\n" << r.output;
    why = "no screenshot";
    return false;
  }
  out.rgba.assign(data, data + static_cast<size_t>(out.w) * out.h * 4);
  stbi_image_free(data);
  return true;
}

} // namespace

// ── Build ─────────────────────────────────────────────────────────────────

TEST_F(DemoPackagesFixture, BuildWritesEveryDeclaredPackageAndNoOpRebuildWritesNone) {
  const auto first = build();
  ASSERT_EQ(first.code, 0) << first.output;
  for (const char* name : {"core", "sfx", "ambience", "video", "tilesets"})
    EXPECT_TRUE(fs::exists(packages_dir() / (std::string(name) + ".package"))) << name;
  EXPECT_TRUE(fs::exists(packages_dir() / "catalog.json"));
  EXPECT_TRUE(fs::exists(root_ / "build" / "genie.project"));
  EXPECT_NE(first.output.find("0 error(s), 0 warning(s)"), std::string::npos) << first.output;

  std::map<std::string, fs::file_time_type> times;
  for (const auto& e : fs::directory_iterator(packages_dir()))
    times[e.path().filename().string()] = e.last_write_time();
  const auto second = build();
  ASSERT_EQ(second.code, 0) << second.output;
  EXPECT_NE(second.output.find("0 package(s) written, 5 up to date"), std::string::npos) << second.output;
  for (const auto& [name, t] : times)
    if (name.size() > 8 && name.substr(name.size() - 8) == ".package")
      EXPECT_EQ(fs::last_write_time(packages_dir() / name), t) << name << " was rewritten";
}

// ── Packaged player ───────────────────────────────────────────────────────

TEST_P(DemoPackagesRenderTest, PackagedScenesRenderLikeTheLooseProject) {
  const auto b = build();
  ASSERT_EQ(b.code, 0) << b.output;
  for (const char* scene : {"tilemap", "audio"}) {
    image packaged, loose;
    std::string why;
    if (!render(root_ / "build", GetParam(), scene, packaged, why))
      GTEST_SKIP() << why;
    if (!render(root_, GetParam(), scene, loose, why))
      GTEST_SKIP() << why;
    ASSERT_EQ(packaged.w, loose.w);
    ASSERT_EQ(packaged.h, loose.h);
    size_t differing = 0;
    for (size_t i = 0; i < packaged.rgba.size(); i += 4)
      differing += std::abs(packaged.rgba[i] - loose.rgba[i]) > 8 ||
          std::abs(packaged.rgba[i + 1] - loose.rgba[i + 1]) > 8 ||
          std::abs(packaged.rgba[i + 2] - loose.rgba[i + 2]) > 8;
    // Identical but for wall-clock drift (an idle animation a frame apart
    // when the machine is loaded); a missing package changes far more.
    EXPECT_LT(differing, packaged.rgba.size() / 4 / 100) << scene << ": " << differing << " pixels differ";
  }
}

INSTANTIATE_TEST_SUITE_P(Backends, DemoPackagesRenderTest, ::testing::Values("sdl3_gl", "sdl3_gpu"));
