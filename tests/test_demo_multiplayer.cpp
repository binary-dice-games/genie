// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_multiplayer.cpp
 * @brief Two real `genie` processes play the demo project's multiplayer
 *        scene over UDP on localhost (spec/39_networking/PLAN.md step 12).
 *
 * The host starts with `--net_host`; once it prints that it is hosting, the
 * client joins with `--net_connect` and saves its last frame. The host
 * spawns an avatar per player at fixed spawn points, so the client's
 * screenshot must show both: the host's avatar (replicated to the client)
 * and the client's own (spawned for it by the host). The hero's yellow hair
 * marks an avatar; the ground and props have none.
 *
 * A backend this environment cannot open makes the app exit with code 4;
 * that case is skipped. Set GENIE_DEMO_SCREENSHOT_DIR to keep the PNG.
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

/// Runs @p args of the genie app, output into @p log; returns the exit code.
int run_genie(const std::string& args, const fs::path& log) {
#ifdef _WIN32
  if (!std::getenv("SDL_VIDEODRIVER"))
    _putenv_s("SDL_VIDEODRIVER", "offscreen");
  _putenv_s("SDL_AUDIODRIVER", "dummy");
  const std::string cmd = "\"\"" + std::string(GENIE_APP) + "\" " + args + " > \"" + log.string() + "\" 2>&1\"";
  return std::system(cmd.c_str());
#else
  const std::string cmd = "SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} SDL_AUDIODRIVER=dummy \"" +
      std::string(GENIE_APP) + "\" " + args + " > \"" + log.string() + "\" 2>&1";
  const int status = std::system(cmd.c_str());
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

struct image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  /// Pixels of the hero's yellow hair in [x0, x1) x [y0, y1).
  int hair(int x0, int y0, int x1, int y1) const {
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) {
        const uint8_t* p = &rgba[(static_cast<size_t>(y) * w + x) * 4];
        if (p[0] > 200 && p[1] > 170 && p[2] < 100)
          ++n;
      }
    return n;
  }
};

/// Screen box around the head of an avatar standing at world (wx, 40): the
/// scene's camera is centred at the origin, 2x on a 1280x720 window.
struct box {
  int x0, y0, x1, y1;
};
box head_at(float wx) {
  const int sx = static_cast<int>(wx * 2.0f + 640.0f);
  return {sx - 30, 330, sx + 30, 370};
}

} // namespace

TEST(DemoMultiplayerTest, ClientSeesTheHostsAvatarAndItsOwn) {
  const std::string name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
  const fs::path dir = fs::temp_directory_path() / ("genie_demo_mp_" + name);
  fs::remove_all(dir);
  fs::create_directories(dir);
  fs::path shot = dir / "client.png";
  if (const char* keep = std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
    shot = fs::path(keep) / "multiplayer_client.png";
  fs::remove(shot);
  const std::string common = "--project=\"" + std::string(GENIE_DEMO_PROJECT_DIR) +
      "\" --mode=game --renderer=sdl3_gpu --scene=scenes/multiplayer.scene --rebake=false";

  // A random port; a taken one makes the host exit, and we try another.
  std::mt19937 rng(std::random_device{}());
  std::uniform_int_distribution<int> ports(20000, 60000);
  for (int attempt = 0; attempt < 3; ++attempt) {
    const int port = ports(rng);
    const fs::path host_log = dir / "host.log";
    const fs::path client_log = dir / "client.log";
    fs::remove(host_log);
    int host_rc = -1;
    std::atomic<bool> host_done{false};
    // The host outlives the client: 900 frames, about 15 s at 60 fps.
    std::thread host([&] {
      host_rc = run_genie(common + " --net_host=" + std::to_string(port) + " --exit_after_frames=900", host_log);
      host_done = true;
    });
    bool hosting = false;
    for (int i = 0; i < 600 && !hosting; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{100});
      const std::string log = read_file(host_log);
      hosting = log.find("[genie] hosting") != std::string::npos;
      if (log.find("cannot host") != std::string::npos || host_done)
        break;
    }
    if (!hosting) {
      host.join();
      if (host_rc == 4)
        GTEST_SKIP() << "sdl3_gpu unavailable here (exit 4)";
      if (read_file(host_log).find("cannot host") != std::string::npos)
        continue; // port taken
      FAIL() << "the host never started (exit " << host_rc << "):\n" << read_file(host_log);
    }
    const int client_rc = run_genie(common + " --net_connect=127.0.0.1:" + std::to_string(port) +
            " --log_level=info --exit_after_frames=180 --screenshot=\"" + shot.string() + "\"",
        client_log);
    host.join();
    const std::string client_out = read_file(client_log);
    ASSERT_EQ(client_rc, 0) << client_out;
    EXPECT_EQ(host_rc, 0) << read_file(host_log);
    EXPECT_NE(client_out.find("joined as peer 2"), std::string::npos) << client_out;

    int comp = 0;
    image img;
    unsigned char* data = stbi_load(shot.string().c_str(), &img.w, &img.h, &comp, 4);
    ASSERT_NE(data, nullptr) << "no screenshot: " << client_out;
    img.rgba.assign(data, data + static_cast<size_t>(img.w) * img.h * 4);
    stbi_image_free(data);
    ASSERT_EQ(img.w, 1280);
    ASSERT_EQ(img.h, 720);
    // Spawn points (scripts/demos/multiplayer.py): peer 1 at x -170, peer 2 at -120.
    const box host_avatar = head_at(-170.0f);
    const box own_avatar = head_at(-120.0f);
    const box empty = head_at(-20.0f);
    EXPECT_GT(img.hair(host_avatar.x0, host_avatar.y0, host_avatar.x1, host_avatar.y1), 50)
        << "the host's avatar is not at its replicated position";
    EXPECT_GT(img.hair(own_avatar.x0, own_avatar.y0, own_avatar.x1, own_avatar.y1), 50)
        << "the client's own avatar (spawned by the host) is missing";
    EXPECT_EQ(img.hair(empty.x0, empty.y0, empty.x1, empty.y1), 0);
    if (!std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
      fs::remove_all(dir);
    return;
  }
  FAIL() << "no free UDP port after 3 attempts";
}
