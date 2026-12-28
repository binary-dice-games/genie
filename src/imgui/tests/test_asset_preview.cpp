// MIT License © 2026 Binary Dice Games
//
// Previews of post effects and sprite shaders on the real backends
// (spec/63_shader_thumbnails): the preview scene feeds every input, still
// pictures repeat exactly, the thumbnail generator, the Inspector's live
// preview, and the thumbnails of the demo's whole library.
#include "src/imgui/tests/render_backend_fixture.hpp"

#include "src/baked/baked_file.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/editor/asset_preview_scene.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/imgui/thumbnail_generator.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

constexpr const char* kOnePass = R"("passes": [{"name": "main"}])";

std::string with_input(const std::string& input) {
  return R"("passes": [{"name": "main", "inputs": [")" + input + R"("]}])";
}

using image = std::vector<uint8_t>;

/// @brief Mean absolute difference per byte.
double difference(const image& a, const image& b) {
  if (a.size() != b.size() || a.empty())
    return 255.0;
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
  return sum / static_cast<double>(a.size());
}

class AssetPreviewTest : public test::render_backend_test {
 protected:
  static constexpr int kSize = 96;

  static std::string fx(const std::string& name) { return "postfx/" + name + ".postfx"; }

  /// @brief Polls and warms @p scene up until it can make its picture.
  void prepare(genie::asset_preview_scene& scene, int size = kSize) {
    std::string error;
    for (int i = 0; i < 2000; ++i) {
      const auto status = scene.poll(*gs_, error);
      ASSERT_NE(status, genie::asset_preview_scene::status::failed) << scene.path() << ": " << error;
      bool warm = false;
      if (status == genie::asset_preview_scene::status::ready)
        in_frame([&] { warm = scene.warm_up(*renderer_, *gs_, size); });
      else
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (warm)
        return;
    }
    FAIL() << scene.path() << " never loads";
  }

  /// @brief The still picture of @p scene, one frame per frame.
  image still(genie::asset_preview_scene& scene, int size = kSize) {
    image rgba;
    for (int i = 0; i < scene.frames(); ++i)
      in_frame([&] { EXPECT_TRUE(scene.render_still(*renderer_, *gs_, i, {size, {}, 0, &rgba})); });
    return rgba;
  }

  /// @brief Writes @p picture to GENIE_THUMBNAIL_DIR, when set.
  static void keep(const std::string& name, const image& picture, int size) {
    const char* dir = std::getenv("GENIE_THUMBNAIL_DIR");
    if (!dir || picture.empty())
      return;
    const std::string file = std::string(dir) + "/" + (GetParam() == test::backend::gl ? "gl_" : "gpu_") + name + ".png";
    stbi_write_png(file.c_str(), size, size, 4, picture.data(), size * 4);
  }

  image picture_of(const std::string& path, int size = kSize) {
    genie::asset_preview_scene scene("__test", 100);
    scene.show(*gs_, path);
    prepare(scene, size);
    if (HasFatalFailure())
      return {};
    image out = still(scene, size);
    EXPECT_TRUE(scene.took_part()) << path << ": " << scene.report().error;
    in_frame([&] { scene.release(*gpu_); });
    keep(std::filesystem::path(path).stem().string(), out, size);
    return out;
  }

  /// @brief Pumps the thumbnail generator until it has nothing to do.
  void make_thumbnails() {
    for (int i = 0; i < 20000 && gs_->thumbnails->busy(); ++i) {
      in_frame([&] { gs_->thumbnails->pump(*renderer_, *gs_); });
      if (!gs_->thumbnails->busy() || gs_->asset_manager->loading_count() > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_FALSE(gs_->thumbnails->busy());
  }

  std::filesystem::path sidecar(const std::string& path) { return gs_->resource_dir / (path + ".thumbnail.png"); }

  image read_png(const std::filesystem::path& file) {
    int w = 0, h = 0, n = 0;
    stbi_uc* data = stbi_load(file.string().c_str(), &w, &h, &n, 4);
    if (!data)
      return {};
    EXPECT_EQ(w, 128);
    EXPECT_EQ(h, 128);
    image out(data, data + w * h * 4);
    stbi_image_free(data);
    return out;
  }

  /// @brief One frame of the live preview.
  ImTextureID live(genie::asset_preview::view v = {kSize, 1.0f / 60.0f, {}, false}) {
    ImTextureID texture{};
    in_frame([&] { texture = gs_->asset_preview->update(*renderer_, *gs_, v); });
    last_ = texture;
    return texture;
  }

  /// @brief Runs the live preview of @p path until it has a picture.
  genie::asset_preview& open_live(const std::string& path, bool playing) {
    genie::asset_preview& preview = genie::asset_preview_of(*gs_);
    preview.set_playing(playing);
    preview.set_asset(path, {});
    for (int i = 0; i < 2000 && !live(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(preview.message(), "");
    return preview;
  }

  ImTextureID last_{}; ///< Of live().

  /// @brief The pixels of the picture live() last returned.
  image live_picture() {
    image out;
    in_frame([&] {
      const auto copy = genie::copy_to_target(*gpu_, last_, 77, kSize, kSize);
      EXPECT_TRUE(gpu_->read_gpu_target(copy, 0, out));
    });
    EXPECT_EQ(out.size(), static_cast<size_t>(kSize * kSize * 4));
    out.resize(static_cast<size_t>(kSize * kSize * 4));
    return out;
  }
};

/// @brief Colours of @p picture that cover at least @p share of it, rounded
///        to multiples of @p step.
std::set<std::array<int, 3>> main_colors(const image& picture, double share, int step = 32) {
  std::map<std::array<int, 3>, size_t> count;
  for (size_t i = 0; i + 3 < picture.size(); i += 4) {
    std::array<int, 3> c;
    for (size_t k = 0; k < 3; ++k)
      c[k] = (picture[i + k] + step / 2) / step;
    ++count[c];
  }
  std::set<std::array<int, 3>> out;
  for (const auto& [c, n] : count)
    if (static_cast<double>(n) >= share * static_cast<double>(picture.size() / 4))
      out.insert(c);
  return out;
}

} // namespace

// ── The scene ───────────────────────────────────────────────────────────────

TEST_P(AssetPreviewTest, TheSceneHasThreeDepthsAndThreeMasks) {
  bake_effect("depth", R"("stage": "Scene", )" + with_input("depth"),
      "void main() { pp_finish(vec4(vec3(genie_distance(v_uv)), 1.0)); }\n");
  bake_effect("mask", with_input("mask"), "void main() { pp_finish(vec4(genie_mask(v_uv), 1.0)); }\n");
  EXPECT_GE(main_colors(picture_of(fx("depth")), 0.02, 16).size(), 3u);
  const auto masks = main_colors(picture_of(fx("mask")), 0.02, 255);
  EXPECT_TRUE(masks.count({1, 0, 0}) && masks.count({0, 1, 0}) && masks.count({0, 0, 1}));
}

TEST_P(AssetPreviewTest, TheSceneHasNormalsAndEmissiveLight) {
  bake_effect("normal", with_input("normal"),
      "void main() { pp_finish(vec4(genie_normal(v_uv) * 0.5 + 0.5, 1.0)); }\n");
  const image normals = picture_of(fx("normal"));
  int left = 0, right = 0;
  for (size_t i = 0; i < normals.size(); i += 4) {
    left += normals[i] < 100;
    right += normals[i] > 155;
  }
  EXPECT_GT(left, 40);
  EXPECT_GT(right, 40);
  bake_effect("light", R"("stage": "Scene", )" + with_input("light"),
      "void main() { pp_finish(vec4(genie_light(v_uv), 1.0)); }\n");
  const image light = picture_of(fx("light"));
  const auto at = [&](int x, int y) { return light[static_cast<size_t>(y * kSize + x) * 4]; };
  EXPECT_GT(at(78, 45), at(8, 80) + 40); // by the lamp, and far from it
}

TEST_P(AssetPreviewTest, OnlyTheHeroMoves) {
  bake_effect("motion", with_input("motion"),
      "void main() { pp_finish(vec4(abs(genie_velocity(v_uv)) * 0.5, 0.0, 1.0)); }\n");
  const image motion = picture_of(fx("motion"));
  int moving = 0;
  for (size_t i = 0; i < motion.size(); i += 4)
    moving += motion[i] > 128;
  // The hero covers about a tenth of the picture.
  EXPECT_GT(moving, kSize * kSize / 25);
  EXPECT_LT(moving, kSize * kSize / 4);
  EXPECT_LT(motion[0], 40); // rounding of the stored velocity
}

TEST_P(AssetPreviewTest, SightHasThreeStates) {
  bake_effect("sight", with_input("sight"),
      "void main() {\n"
      "  float seen = genie_visible(v_uv), known = genie_explored(v_uv);\n"
      "  pp_finish(vec4(seen > 0.5 ? 1.0 : 0.0, known > 0.5 ? 1.0 : 0.0, 0.0, 1.0));\n"
      "}\n");
  const auto states = main_colors(picture_of(fx("sight")), 0.02, 255);
  EXPECT_TRUE(states.count({0, 0, 0})) << "nothing unexplored";
  EXPECT_TRUE(states.count({0, 1, 0})) << "nothing remembered";
  EXPECT_TRUE(states.count({1, 1, 0})) << "nothing visible";
}

// ── Still pictures ──────────────────────────────────────────────────────────

TEST_P(AssetPreviewTest, AStillPictureRepeatsExactly) {
  bake_effect("noisy", R"("feedback": true, "history": 2, "passes": [{"name": "main",
      "inputs": ["source", "feedback", "history1"]}])",
      "void main() {\n"
      "  vec4 c = texture(source, v_uv) * 0.5 + texture(feedback, v_uv) * 0.3 + texture(history1, v_uv) * 0.2;\n"
      "  pp_finish(vec4(c.rgb + 0.1 * genie_noise(v_uv * pp_time.x * 40.0 + pp_time.w), 1.0));\n"
      "}\n");
  bake_effect("other", R"("feedback": true, "passes": [{"name": "main", "inputs": ["feedback"]}])",
      "void main() { pp_finish(vec4(texture(feedback, v_uv).rgb * 0.5, 1.0)); }\n");
  genie::asset_preview_scene a("__a", 100), b("__b", 101);
  a.show(*gs_, fx("noisy"));
  b.show(*gs_, fx("other"));
  prepare(a);
  prepare(b);
  EXPECT_EQ(a.frames(), 8);
  const image first = still(a);
  // Again, with the other one's frames in between and long after.
  for (int i = 0; i < 130; ++i)
    in_frame([] {});
  image second, unused;
  for (int i = 0; i < a.frames(); ++i)
    in_frame([&] {
      EXPECT_TRUE(b.render_still(*renderer_, *gs_, i, {kSize, {}, 0, &unused}));
      EXPECT_TRUE(a.render_still(*renderer_, *gs_, i, {kSize, {}, 0, &second}));
    });
  EXPECT_EQ(first, second);
}

TEST_P(AssetPreviewTest, TheEndPoseDoesNotDependOnTheFrameCount) {
  const char* body = "void main() { pp_finish(texture(source, v_uv)); }\n";
  bake_effect("one", kOnePass, body);
  bake_effect("eight", std::string(R"("preview": {"frames": 8, "camera_velocity": [9, 0]}, )") + kOnePass, body);
  EXPECT_EQ(picture_of(fx("one")), picture_of(fx("eight")));
}

TEST_P(AssetPreviewTest, PreviewSettingsChangeThePicture) {
  const std::string params = R"("params": [{"name": "amount", "default_value": [0]}], )";
  const char* body = "void main() { pp_finish(vec4(vec3(amount), 1.0)); }\n";
  bake_effect("plain", params + kOnePass, body);
  bake_effect("set", R"("preview": {"params": {"amount": [1], "nonsense": [1]}}, )" + params + kOnePass, body);
  EXPECT_EQ(picture_of(fx("plain"))[0], 0);
  EXPECT_EQ(picture_of(fx("set"))[0], 255);
}

// ── Thumbnails ──────────────────────────────────────────────────────────────

TEST_P(AssetPreviewTest, TheGeneratorWritesATaggedThumbnail) {
  bake_effect("invert", kOnePass, "void main() { pp_finish(vec4(1.0 - texture(source, v_uv).rgb, 1.0)); }\n");
  genie::thumbnails_of(*gs_).request(fx("invert"));
  make_thumbnails();
  EXPECT_EQ(read_png(sidecar(fx("invert"))).size(), 128u * 128u * 4u);
  EXPECT_TRUE(genie::asset_thumbnail_current(sidecar(fx("invert"))));
  EXPECT_EQ(gs_->scene_manager->find("__thumbnail_asset"_key), nullptr);
}

TEST_P(AssetPreviewTest, AnEffectThatDoesNotCompileGetsNoThumbnail) {
  if (GetParam() == test::backend::gpu)
    GTEST_SKIP() << "invalid SPIR-V is undefined behaviour for the Vulkan driver";
  bake_effect("broken", kOnePass, "void main() { pp_finish(vec4(1.0)); }\n");
  bake_effect("fine", kOnePass, "void main() { pp_finish(vec4(1.0)); }\n");
  std::ofstream(gs_->resource_dir / "postfx/broken.main.frag.glsl", std::ios::trunc) << "#version 330 core\nno\n";
  genie::thumbnails_of(*gs_).request(fx("broken"));
  genie::thumbnails_of(*gs_).request(fx("fine"));
  make_thumbnails();
  EXPECT_FALSE(std::filesystem::exists(sidecar(fx("broken"))));
  EXPECT_TRUE(std::filesystem::exists(sidecar(fx("fine"))));
}

TEST_P(AssetPreviewTest, EditsAreCoalescedAndReachPresets) {
  bake_effect("base", R"("params": [{"name": "amount", "default_value": [0.5]}], )" + std::string(kOnePass),
      "void main() { pp_finish(vec4(vec3(amount), 1.0)); }\n");
  std::ofstream(gs_->resource_dir / "postfx/tuned.postfx", std::ios::binary)
      << test::baked_postfx(R"({"prelude_version": 1, "base": "postfx/base.postfx", "display_name": "Tuned"})");
  for (int i = 0; i < 5; ++i) {
    genie::refresh_asset_thumbnail(*gs_, fx("base"));
    in_frame([&] { gs_->thumbnails->pump(*renderer_, *gs_); });
    EXPECT_FALSE(std::filesystem::exists(sidecar(fx("base"))));
  }
  make_thumbnails();
  auto finished = gs_->thumbnails->take_finished();
  std::sort(finished.begin(), finished.end());
  EXPECT_EQ(finished, (std::vector<std::string>{fx("base"), fx("tuned")}));
}

// ── The live preview ────────────────────────────────────────────────────────

TEST_P(AssetPreviewTest, PausedItIsTheStillPicture) {
  bake_effect("trail", R"("feedback": true, "passes": [{"name": "main", "inputs": ["source", "feedback"]}])",
      "void main() { pp_finish(max(texture(source, v_uv), texture(feedback, v_uv) * 0.9)); }\n");
  const image thumbnail = picture_of(fx("trail"));
  auto& preview = open_live(fx("trail"), /*playing=*/false);
  EXPECT_EQ(live_picture(), thumbnail);
  // Nothing changes: nothing is rendered, and no frame is asked for.
  const int renders = preview.renders();
  live();
  live();
  EXPECT_EQ(preview.renders(), renders);
  EXPECT_FALSE(preview.wants_frames());
}

TEST_P(AssetPreviewTest, PlayingItMoves) {
  bake_effect("trail", R"("feedback": true, "passes": [{"name": "main", "inputs": ["source", "feedback"]}])",
      "void main() { pp_finish(max(texture(source, v_uv), texture(feedback, v_uv) * 0.9)); }\n");
  auto& preview = open_live(fx("trail"), /*playing=*/true);
  EXPECT_TRUE(preview.wants_frames());
  const image before = live_picture();
  for (int i = 0; i < 4; ++i)
    live();
  EXPECT_NE(live_picture(), before);
}

TEST_P(AssetPreviewTest, HoldingShowsTheSceneWithoutTheEffect) {
  bake_effect("black", kOnePass, "void main() { pp_finish(vec4(0.0, 0.0, 0.0, 1.0)); }\n");
  bake_effect("same", kOnePass, "void main() { pp_finish(texture(source, v_uv)); }\n");
  const image plain = picture_of(fx("same"));
  open_live(fx("black"), false);
  EXPECT_EQ(live_picture()[0], 0);
  live({kSize, 0.0f, {}, /*bare=*/true});
  EXPECT_LT(difference(live_picture(), plain), 1.0);
  live();
  EXPECT_EQ(live_picture()[0], 0);
}

TEST_P(AssetPreviewTest, ADraggedRowShowsBeforeItIsCommitted) {
  bake_effect("level",
      R"("preview": {"params": {"amount": [1]}}, "params": [{"name": "amount", "default_value": [0]}], )" +
          std::string(kOnePass),
      "void main() { pp_finish(vec4(vec3(amount), 1.0)); }\n");
  auto widget = std::make_shared<dynamic>();
  (*widget)["value"_key] = 0.0f;
  auto& preview = open_live(fx("level"), false);
  preview.set_asset(fx("level"), {{"amount", widget}});
  live();
  EXPECT_EQ(live_picture()[0], 255); // the preview value
  (*widget)["value"_key] = 0.5f;
  live();
  EXPECT_NEAR(live_picture()[0], 128, 2); // the row, moved
  (*widget)["value"_key] = 0.0f;
  live();
  EXPECT_EQ(live_picture()[0], 255); // back where it was
  preview.set_use_settings(false);
  live();
  EXPECT_EQ(live_picture()[0], 0);
}

TEST_P(AssetPreviewTest, AThumbnailInTheSameFrameChangesNothing) {
  bake_effect("trail", R"("feedback": true, "passes": [{"name": "main", "inputs": ["source", "feedback"]}])",
      "void main() { pp_finish(max(texture(source, v_uv), texture(feedback, v_uv) * 0.9)); }\n");
  open_live(fx("trail"), false);
  const image before = live_picture();
  genie::thumbnails_of(*gs_).request(fx("trail"));
  for (int i = 0; i < 2000 && gs_->thumbnails->busy(); ++i) {
    in_frame([&] {
      gs_->thumbnails->pump(*renderer_, *gs_);
      gs_->asset_preview->restart();
      gs_->asset_preview->update(*renderer_, *gs_, {kSize, 0.0f, {}, false});
    });
  }
  EXPECT_EQ(live_picture(), before);
}

TEST_P(AssetPreviewTest, FailuresHaveAMessage) {
  genie::asset_preview& preview = genie::asset_preview_of(*gs_);
  std::filesystem::create_directories(gs_->resource_dir / "postfx");
  std::ofstream(gs_->resource_dir / "postfx/garbage.postfx") << "not an effect";
  preview.set_asset(fx("garbage"), {});
  for (int i = 0; i < 500 && preview.message().rfind("No preview", 0) != 0; ++i) {
    EXPECT_FALSE(live());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(preview.message(), "No preview: it failed to load.");
  EXPECT_FALSE(preview.wants_frames());
}

TEST_P(AssetPreviewTest, TheElementAsksForFramesOnlyWhilePlayingInView) {
  bake_effect("same", kOnePass, "void main() { pp_finish(texture(source, v_uv)); }\n");
  auto element = dynamic::instantiate<bdg::wish::ui_element>("wish"_key, "AssetPreview"_key);
  (*element)["asset"_key] = fx("same");
  (*element)["height"_key] = 96.0f;
  genie::asset_preview& preview = genie::asset_preview_of(*gs_);
  EXPECT_TRUE(preview.playing()) << "it starts playing";
  // Whether drawing it at @p y in the window asks for another frame.
  const auto asks = [&](float y) {
    gs_->dirty.store(0);
    in_frame([&] {
      ImGui::SetCursorPosY(y);
      genie::render_asset_preview(*renderer_, *element, *gs_);
    });
    return gs_->dirty.load() > 0;
  };
  for (int i = 0; i < 2000 && !preview.has_picture(); ++i) {
    asks(30.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(preview.has_picture());
  for (int i = 0; i < 10; ++i)
    EXPECT_TRUE(asks(30.0f));

  // Something else (a load that ends) may ask for a frame, but not for long.
  const auto settles = [&](float y) {
    for (int i = 0; i < 500; ++i) {
      if (!asks(y))
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  };
  const int renders = preview.renders();
  EXPECT_TRUE(settles(5000.0f)) << "scrolled out of view";
  EXPECT_EQ(preview.renders(), renders);
  EXPECT_TRUE(asks(30.0f)) << "in view again";
  preview.set_playing(false);
  EXPECT_TRUE(settles(30.0f)) << "paused";
}

TEST_P(AssetPreviewTest, AnUnusedPreviewIsReleasedAndComesBack) {
  bake_effect("same", kOnePass, "void main() { pp_finish(texture(source, v_uv)); }\n");
  auto& preview = open_live(fx("same"), false);
  const image before = live_picture();
  for (uint64_t i = 0; i < genie::asset_preview::kIdleFrames + 2; ++i)
    in_frame([&] { preview.collect(*renderer_); });
  EXPECT_FALSE(preview.has_picture());
  open_live(fx("same"), false);
  EXPECT_EQ(live_picture(), before);
}

// ── The demo's library ──────────────────────────────────────────────────────
//
// Set GENIE_THUMBNAIL_DIR to keep the pictures (<backend>_<name>.png).

TEST_P(AssetPreviewTest, EveryDemoEffectAndShaderHasItsOwnThumbnail) {
  const std::filesystem::path demo = GENIE_DEMO_RESOURCES;
  if (!std::filesystem::exists(demo / "postfx"))
    GTEST_SKIP() << "demo project not baked";
  for (const char* dir : {"postfx", "shaders"})
    std::filesystem::copy(demo / dir, gs_->resource_dir / dir, std::filesystem::copy_options::recursive);
  gs_->asset_manager->set_source_dir(std::filesystem::path{GENIE_DEMO_ASSETS});
  std::vector<std::string> paths;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(gs_->resource_dir)) {
    const std::string path = entry.path().lexically_relative(gs_->resource_dir).generic_string();
    if (path.size() > 14 && path.substr(path.size() - 14) == ".thumbnail.png")
      std::filesystem::remove(entry.path());
    else if (genie::is_previewable_asset(path))
      paths.push_back(path);
  }
  std::sort(paths.begin(), paths.end());
  ASSERT_GE(paths.size(), 45u);

  using clock = std::chrono::steady_clock;
  double longest = 0.0;
  const auto make = [&] {
    const auto start = clock::now();
    for (int i = 0; i < 20000 && gs_->thumbnails->busy(); ++i) {
      const auto before = clock::now();
      in_frame([&] { gs_->thumbnails->pump(*renderer_, *gs_); });
      longest = std::max(longest, std::chrono::duration<double, std::milli>(clock::now() - before).count());
    }
    return std::chrono::duration<double>(clock::now() - start).count();
  };
  for (const std::string& path : paths)
    genie::thumbnails_of(*gs_).request(path);
  const double seconds = make();
  std::cout << "[ thumbnails ] " << paths.size() << " in " << seconds << " s, longest frame " << longest << " ms\n";

  std::map<std::string, image> pictures;
  for (const std::string& path : paths) {
    pictures[path] = read_png(sidecar(path));
    EXPECT_FALSE(pictures[path].empty()) << path << " has no thumbnail";
    std::filesystem::remove(sidecar(path));
  }
  for (const auto& [path, picture] : pictures)
    keep(std::filesystem::path(path).stem().string(), picture, 128);

  // The same again in the opposite order.
  for (auto it = paths.rbegin(); it != paths.rend(); ++it)
    genie::thumbnails_of(*gs_).request(*it);
  make();
  for (const std::string& path : paths)
    EXPECT_EQ(read_png(sidecar(path)), pictures[path]) << path << " does not repeat";

  // Each looks like nothing else.
  for (auto a = pictures.begin(); a != pictures.end(); ++a)
    for (auto b = std::next(a); b != pictures.end(); ++b)
      EXPECT_GT(difference(a->second, b->second), 0.3) << a->first << " looks like " << b->first;
}

// A build writes the preview's art into the project once; a later build may
// read another format, and the preview is empty if the old file stays.
TEST(AssetPreviewArt, AFileLeftByAnEarlierBuildIsRewritten) {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "genie_preview_art_test";
  std::filesystem::remove_all(dir);
  genie::install_preview_art(dir);
  const std::filesystem::path atlas = dir / "genie" / "preview_v1" / "preview.atlas";
  const std::vector<uint8_t> current = bdg::genie::baked::read_file(atlas);
  std::vector<uint8_t> old = current;
  old[4] = 2; // the format version
  std::ofstream(atlas, std::ios::binary).write(reinterpret_cast<const char*>(old.data()), old.size());

  genie::install_preview_art(dir);
  EXPECT_EQ(bdg::genie::baked::read_file(atlas), current);
  std::filesystem::remove_all(dir);
}

INSTANTIATE_TEST_SUITE_P(Backends, AssetPreviewTest, ::testing::ValuesIn(test::kBackends), test::backend_name);
