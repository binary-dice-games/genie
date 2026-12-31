// MIT License © 2026 Binary Dice Games
/**
 * @file test_app_options.cpp
 * @brief The genie app's options: parsing, validation, precedence
 *        (command line > --config file > project settings > default) and
 *        project resolution (spec/26_genie_app_and_demos/DESIGN.md 3.1-3.2),
 *        and the release's install layout (docs/releases.md).
 */
#include <gtest/gtest.h>

#include "app/app_options.hpp"
#include "app/install_layout.hpp"
#include "src/config/config.hpp"
#include "src/server/project.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace app = bdg::genie::app;
namespace config = bdg::genie::config;
namespace bison = bdg::bison;

namespace {

/// Flags as a command line would set them (from_command_line = true).
app::flag_map cli(std::initializer_list<std::pair<const char*, const char*>> values) {
  app::flag_map m;
  for (const auto& [k, v] : values)
    m[k] = app::flag_value{v, true};
  return m;
}

/// The error code and message parse_app_options() throws for @p flags.
std::pair<int, std::string> parse_error(const app::flag_map& flags) {
  try {
    app::parse_app_options(flags);
  } catch (const app::app_error& e) {
    return {e.code(), e.what()};
  }
  return {0, ""};
}

} // namespace

// ── Parsing and validation ───────────────────────────────────────────────────

TEST(AppOptionsTest, DefaultsAreEditorModeWithRebake) {
  auto o = app::parse_app_options({});
  EXPECT_EQ(o.mode, app::app_mode::editor);
  EXPECT_TRUE(o.rebake);
  EXPECT_EQ(o.width, 1280);
  EXPECT_EQ(o.height, 720);
  EXPECT_FALSE(o.vsync);
  EXPECT_EQ(o.exit_after_frames, 0);
  EXPECT_EQ(o.echo_level, bdg::genie::log_level::warning);
}

TEST(AppOptionsTest, GameModeSkipsRebakeUnlessAsked) {
  EXPECT_FALSE(app::parse_app_options(cli({{"mode", "game"}})).rebake);
  EXPECT_TRUE(app::parse_app_options(cli({{"mode", "game"}, {"rebake", "true"}})).rebake);
  EXPECT_FALSE(app::parse_app_options(cli({{"rebake", "false"}})).rebake);
}

TEST(AppOptionsTest, BuildFlagsDefaultOffAndCleanBuildImpliesBuild) {
  EXPECT_FALSE(app::parse_app_options({}).build);
  EXPECT_TRUE(app::parse_app_options(cli({{"build", "true"}})).build);
  const app::app_options clean = app::parse_app_options(cli({{"clean_build", "true"}}));
  EXPECT_TRUE(clean.build);
  EXPECT_TRUE(clean.clean_build);
}

TEST(AppOptionsTest, PackagedProjectRunsInGameModeWithoutRebake) {
  app::app_options o = app::parse_app_options({});
  app::apply_packaged_project(o, {});
  EXPECT_EQ(o.mode, app::app_mode::game);
  EXPECT_FALSE(o.rebake);

  const auto editor = cli({{"mode", "editor"}});
  app::app_options e = app::parse_app_options(editor);
  try {
    app::apply_packaged_project(e, editor);
    FAIL() << "expected app_error";
  } catch (const app::app_error& err) {
    EXPECT_EQ(err.code(), app::kExitBadOption);
  }
}

TEST(AppOptionsTest, DeprecatedGameFlagIsAnAliasOfModeGame) {
  const app::app_options o = app::parse_app_options(cli({{"game", "true"}}));
  EXPECT_EQ(o.mode, app::app_mode::game);
  ASSERT_EQ(o.warnings.size(), 1u);
  EXPECT_NE(o.warnings[0].find("deprecated"), std::string::npos);
  EXPECT_TRUE(app::parse_app_options(cli({{"mode", "game"}})).warnings.empty());
  EXPECT_EQ(parse_error(cli({{"game", "true"}, {"mode", "editor"}})).first, app::kExitBadOption);
}

TEST(AppOptionsTest, EveryInvalidValueIsABadOptionNamingTheFlag) {
  const std::pair<const char*, const char*> bad[] = {{"mode", "play"}, {"width", "0"}, {"height", "-5"},
      {"width", "wide"}, {"max_fps", "-1"}, {"renderer", "opengl"}, {"log_level", "loud"},
      {"exit_after_frames", "-3"}, {"fullscreen", "maybe"}, {"mcp_port", "70000"}, {"font_size", "0"}};
  for (const auto& [flag, value] : bad) {
    auto [code, message] = parse_error(cli({{flag, value}}));
    EXPECT_EQ(code, app::kExitBadOption) << flag << "=" << value;
    EXPECT_NE(message.find(std::string("--") + flag), std::string::npos) << message;
  }
}

TEST(AppOptionsTest, RendererWebDeferredIsRejected) {
  // spec/28_unified_deferred_rendering: only the two SDL3 backends remain.
  auto [code, message] = parse_error(cli({{"renderer", "web_deferred"}}));
  EXPECT_EQ(code, app::kExitBadOption);
  EXPECT_NE(message.find("sdl3_gpu or sdl3_gl"), std::string::npos) << message;
}

TEST(AppOptionsTest, PerfDefaultsOff) {
  EXPECT_FALSE(app::parse_app_options({}).perf);
  EXPECT_TRUE(app::parse_app_options(cli({{"perf", "true"}, {"mode", "game"}})).perf);
}

TEST(AppOptionsTest, ScreenshotNeedsExitAfterFrames) {
  EXPECT_EQ(parse_error(cli({{"screenshot", "out.png"}})).first, app::kExitBadOption);
  auto o = app::parse_app_options(cli({{"screenshot", "out.png"}, {"exit_after_frames", "30"}}));
  EXPECT_EQ(o.screenshot, "out.png");
  EXPECT_EQ(o.exit_after_frames, 30);
}

// ── Multiplayer flags (spec/39_networking/DESIGN.md 13.3) ────────────────────

TEST(AppOptionsNetTest, NoNetFlagsMeansOffline) {
  const auto o = app::parse_app_options({});
  EXPECT_FALSE(o.net_host);
  EXPECT_TRUE(o.net_connect.empty());
  EXPECT_EQ(o.net_mode, "client_server");
}

TEST(AppOptionsNetTest, HostImpliesGameModeWithAnOptionalPort) {
  const auto bare = app::parse_app_options(cli({{"net_host", "0"}}));
  EXPECT_TRUE(bare.net_host);
  EXPECT_EQ(bare.net_port, 0) << "0: config net.port";
  EXPECT_EQ(bare.mode, app::app_mode::game);
  EXPECT_FALSE(bare.rebake) << "game mode's default";
  const auto p2p = app::parse_app_options(cli({{"net_host", "4000"}, {"net_mode", "p2p"}, {"net_name", "Ann"}}));
  EXPECT_EQ(p2p.net_port, 4000);
  EXPECT_EQ(p2p.net_mode, "p2p");
  EXPECT_EQ(p2p.net_name, "Ann");
}

TEST(AppOptionsNetTest, ConnectSplitsAddressAndPort) {
  const auto plain = app::parse_app_options(cli({{"net_connect", "192.168.1.5"}}));
  EXPECT_EQ(plain.net_connect, "192.168.1.5");
  EXPECT_EQ(plain.net_port, 0);
  EXPECT_EQ(plain.mode, app::app_mode::game);
  const auto ported = app::parse_app_options(cli({{"net_connect", "localhost:4001"}}));
  EXPECT_EQ(ported.net_connect, "localhost");
  EXPECT_EQ(ported.net_port, 4001);
  const auto v6 = app::parse_app_options(cli({{"net_connect", "[::1]:4002"}}));
  EXPECT_EQ(v6.net_connect, "::1");
  EXPECT_EQ(v6.net_port, 4002);
}

TEST(AppOptionsNetTest, ConflictsAndMisuseAreBadOptions) {
  const std::vector<std::pair<app::flag_map, const char*>> cases = {
      {cli({{"net_host", "0"}, {"net_connect", "a"}}), "--net_connect"},
      {cli({{"net_host", "0"}, {"mode", "editor"}}), "game mode only"},
      {cli({{"net_connect", "a"}, {"mode", "editor"}}), "game mode only"},
      {cli({{"net_connect", "a"}, {"net_mode", "p2p"}}), "--net_mode"},
      {cli({{"net_mode", "p2p"}}), "--net_mode"},
      {cli({{"net_name", "Ann"}}), "--net_name"},
      {cli({{"net_host", "0"}, {"net_mode", "mesh"}}), "client_server or p2p"},
      {cli({{"net_host", "70000"}}), "--net_host"},
      {cli({{"net_host", "abc"}}), "--net_host"},
      {cli({{"net_connect", "a:b"}}), "--net_connect"},
      {cli({{"net_connect", ":4000"}}), "missing the host"},
      {cli({{"net_connect", "::1"}}), "brackets"},
      {cli({{"net_connect", "[::1"}}), "unclosed"},
  };
  for (const auto& [flags, expected] : cases) {
    auto [code, message] = parse_error(flags);
    EXPECT_EQ(code, app::kExitBadOption) << expected;
    EXPECT_NE(message.find(expected), std::string::npos) << message;
  }
}

TEST(AppOptionsNetTest, BareNetHostGetsAValueBeforeGflagsSeesIt) {
  using args = std::vector<std::string>;
  EXPECT_EQ(app::expand_optional_flag_values({"genie", "--net_host"}), (args{"genie", "--net_host=0"}));
  EXPECT_EQ(app::expand_optional_flag_values({"genie", "--net_host", "--mode=game"}),
      (args{"genie", "--net_host=0", "--mode=game"}));
  EXPECT_EQ(app::expand_optional_flag_values({"genie", "-net_host", "4000"}), (args{"genie", "-net_host", "4000"}));
  EXPECT_EQ(app::expand_optional_flag_values({"genie", "--net_host=4000"}), (args{"genie", "--net_host=4000"}));
  EXPECT_EQ(app::expand_optional_flag_values({"genie", "--", "--net_host"}), (args{"genie", "--", "--net_host"}));
}

// ── Precedence ───────────────────────────────────────────────────────────────

TEST(AppOptionsPrecedenceTest, CommandLineBeatsConfigFileBeatsProjectSettings) {
  auto project_settings =
      bison::extensions::from_json(R"({"video": {"width": 800, "height": 600, "vsync": true}, "render": {"fps": 30}})");
  auto config_file = bison::extensions::from_json(R"({"video": {"width": 1024}, "audio": {"mute": true}})");
  auto flags = cli({{"width", "1600"}});
  config::load_layers({project_settings, config_file, app::command_line_config_layer(flags)});
  auto o = app::parse_app_options(flags);
  app::resolve_from_config(o);
  EXPECT_EQ(o.width, 1600);  // command line
  EXPECT_EQ(o.height, 600);  // project settings
  EXPECT_TRUE(o.vsync);      // project settings
  EXPECT_EQ(o.max_fps, 30);  // project settings
  EXPECT_TRUE(o.mute);       // config file
}

TEST(AppOptionsPrecedenceTest, ThePlatformsSettingsLieBetweenTheProjectsAndTheConfigFile) {
  bdg::genie::project p;
  p.settings = bison::extensions::from_json(R"({"video": {"width": 800, "height": 600}, "render": {"fps": 60}})");
  p.platforms = bison::extensions::from_json(
      R"({"android": {"video": {"width": 640, "height": 360}, "render": {"fps": 30}}, "high": {"render": {"fps": 1}}})");
  auto config_file = bison::extensions::from_json(R"({"video": {"height": 400}})");
  auto flags = cli({{"platform", "android"}, {"width", "1600"}});
  auto o = app::parse_app_options(flags);
  bdg::genie::platform::info machine;
  machine.quality = "high";
  config::load_layers(app::config_layers(p, app::resolve_platform(o, machine), config_file, flags));
  app::resolve_from_config(o);
  EXPECT_EQ(o.max_fps, 30);
  EXPECT_EQ(o.height, 400);
  EXPECT_EQ(o.width, 1600);

  try {
    app::resolve_platform(app::parse_app_options(cli({{"platform", "phone"}})), machine);
    FAIL() << "an unknown tag was accepted";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitBadOption);
    EXPECT_NE(std::string(e.what()).find("\"phone\""), std::string::npos);
  }
}

TEST(AppOptionsPrecedenceTest, FlagsLeftAtTheirDefaultsAreNotACommandLineLayer) {
  app::flag_map flags;
  flags["width"] = app::flag_value{"1280", false};
  flags["mute"] = app::flag_value{"true", true};
  auto layer = app::command_line_config_layer(flags);
  EXPECT_EQ(layer->findField<bison::dynamic_ptr>(bison::key_t{"video"}), nullptr);
  auto* audio = layer->findField<bison::dynamic_ptr>(bison::key_t{"audio"});
  ASSERT_TRUE(audio && *audio);
  EXPECT_TRUE((*audio)->get_as<bool>(bison::key_t{"mute"}, false));
}

TEST(AppOptionsPrecedenceTest, InvalidConfiguredValueIsABadOption) {
  config::load_layers({bison::extensions::from_json(R"({"video": {"width": -4}})")});
  auto o = app::parse_app_options({});
  try {
    app::resolve_from_config(o);
    FAIL() << "expected an app_error";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitBadOption);
  }
}

// ── Project resolution ───────────────────────────────────────────────────────

TEST(AppProjectPathTest, OptionThenWorkingDirectoryThenFallback) {
  auto dir = std::filesystem::temp_directory_path() /
      ("genie_app_options_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir / "here");
  std::filesystem::create_directories(dir / "fallback");
  std::ofstream(dir / "here" / "genie.project") << "{}";

  EXPECT_EQ(app::resolve_project_path((dir / "fallback").string(), (dir / "here").string(), ""),
      (dir / "fallback").string());
  EXPECT_EQ(app::resolve_project_path("", (dir / "here").string(), (dir / "fallback").string()),
      (dir / "here" / "genie.project").string());
  EXPECT_EQ(app::resolve_project_path("", dir.string(), (dir / "fallback").string()), (dir / "fallback").string());
  try {
    app::resolve_project_path("", dir.string(), "");
    FAIL() << "expected an app_error";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitBadOption);
  }
  try {
    app::resolve_project_path((dir / "missing").string(), dir.string(), "");
    FAIL() << "expected an app_error";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitBadOption);
  }
  std::filesystem::remove_all(dir);
}

// ── New project ──────────────────────────────────────────────────────────────

#ifndef GENIE_PLAYER_ONLY
TEST(AppOptionsTest, NewProjectIsReadAndConflictsWithProject) {
  EXPECT_EQ(app::parse_app_options(cli({{"new_project", "games/my_game"}})).new_project, "games/my_game");
  EXPECT_TRUE(app::parse_app_options(cli({})).new_project.empty());
  const auto [code, message] = parse_error(cli({{"new_project", "a"}, {"project", "b"}}));
  EXPECT_EQ(code, app::kExitBadOption);
  EXPECT_NE(message.find("--project"), std::string::npos) << message;
}
#endif

// ── Install layout ───────────────────────────────────────────────────────────

namespace {

/// A release-archive-like directory named after the running test: the
/// baker, the demo project and the sketch resources beside "the executable".
std::filesystem::path make_release_dir() {
  auto dir = std::filesystem::temp_directory_path() /
      ("genie_install_layout_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir / "projects" / "demo");
  std::filesystem::create_directories(dir / "resources" / "sketch");
  std::ofstream(dir / app::asset_processor_name()) << "";
  return dir;
}

} // namespace

TEST(AppInstallLayoutTest, ReleaseFindsItsFilesBesideTheExecutable) {
  const auto dir = make_release_dir();
  const auto layout = app::resolve_install_layout(dir, {});
  EXPECT_EQ(layout.asset_processor, dir / app::asset_processor_name());
  EXPECT_EQ(layout.default_project, dir / "projects" / "demo");
  EXPECT_EQ(layout.sketch_dir, dir / "resources" / "sketch");
  std::filesystem::remove_all(dir);
}

TEST(AppInstallLayoutTest, BuildTreePathsWinWhenTheyExistAndMissingFilesAreEmpty) {
  const auto dir = make_release_dir();
  const auto other = dir / "build_tree";
  std::filesystem::create_directories(other);

  app::install_layout built;
  built.asset_processor = other;                // exists: used
  built.default_project = other / "missing";    // missing: the release's
  const auto layout = app::resolve_install_layout(dir, built);
  EXPECT_EQ(layout.asset_processor, other);
  EXPECT_EQ(layout.default_project, dir / "projects" / "demo");

  // Nothing beside an unknown or empty executable directory.
  EXPECT_TRUE(app::resolve_install_layout({}, {}).asset_processor.empty());
  EXPECT_TRUE(app::resolve_install_layout(other, {}).default_project.empty());
  EXPECT_TRUE(app::resolve_install_layout(other, {}).sketch_dir.empty());
  std::filesystem::remove_all(dir);
}

// ── Build and Run ────────────────────────────────────────────────────────────

TEST(AppOptionsTest, PlayerRunCommandSurvivesTheShell) {
  const std::string command = bdg::genie::app::player_run_command("dir a/genie", "project b/build");
#if defined(_WIN32)
  // cmd /c drops the outer pair, leaving the two quoted paths intact.
  EXPECT_EQ(command, "\"\"dir a/genie\" --project=\"project b/build\" --mode=game\"");
#else
  EXPECT_EQ(command, "\"dir a/genie\" --project=\"project b/build\" --mode=game");
#endif
}
