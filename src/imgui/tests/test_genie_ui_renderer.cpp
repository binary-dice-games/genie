// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/sound_asset.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event.hpp"
#include "src/events/event_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/script_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <imgui.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

using bdg::genie::test::captured_quad;

// A test seam: records render_viewport()'s GPU passes instead of requiring a
// real backend (mock_deferred_renderer.hpp) and decodes the geometry pass
// back into Viewport-local screen-space quads, in submission order.
class mock_scene_renderer : public bdg::genie::test::mock_deferred_renderer {
 public:
  /// @brief True once a frame opened its geometry pass.
  bool rendered() const { return !pass_descs.empty(); }
  int target_w() const { return pass_descs.empty() ? 0 : pass_descs[0].width; }
  int target_h() const { return pass_descs.empty() ? 0 : pass_descs[0].height; }
  /// @brief Indices submitted by the geometry pass (6 per quad).
  int geometry_index_count() const {
    int n = 0;
    for (const auto& d : draws)
      if (d.pass_index == 0)
        n += static_cast<int>(d.indices.size());
    return n;
  }
  std::vector<captured_quad> quads() const {
    return bdg::genie::test::geometry_quads(*this, float(target_w()), float(target_h()));
  }
};

class RenderViewportTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    // Explicit, rather than relying on GetTexDataAsRGBA32()/Build() to
    // implicitly add a default font -- mock_scene_renderer::get_or_load_font()
    // needs a real, non-empty io.Fonts->Fonts to hand back to
    // render_text_overlay(), same as every real backend's own setup()
    // explicitly calls AddFontDefault()/AddFontFromFileTTF() rather than
    // assuming one materializes on its own.
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(10.0f, 10.0f);
  }

  void TearDown() override {
    ImGui::DestroyContext(ctx_);
    ctx_ = nullptr;
  }

  // Runs fn() inside a real ImGui frame/window -- render_viewport() emits
  // ImGui widget calls (Dummy/Image) that require an active window.
  static void in_frame(const std::function<void()>& fn) {
    ImGui::NewFrame();
    ImGui::Begin(
        "TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    fn();
    ImGui::End();
    ImGui::EndFrame();
  }

  ImGuiContext* ctx_ = nullptr;
};

// Writes a minimal valid .atlas manifest (one logical image, "chair",
// spanning the whole page) directly under gs.resource_dir -- mock_scene_renderer's
// get_or_load_texture() never touches disk (keyed purely by path string), so
// no real page PNG is needed, but atlas_asset::load_contents() does real
// file I/O + JSON parsing, unlike texture_asset's render-time resolution, so
// this one file must actually exist for sprite_component::resolved_atlas() to
// find anything.
std::string write_test_atlas(const genie::context& gs, const std::string& rel_path, const std::string& image_name) {
  auto full = gs.resource_dir / rel_path;
  std::filesystem::create_directories(full.parent_path());
  std::ofstream out(full, std::ios::binary | std::ios::trunc);
  out << genie::test::baked_atlas(
      "{\"page_size\": 64, \"channels\": {\"albedo\": 1, \"normal\": 0, \"depth\": 0}, "
      "\"images\": [{\"name\": \"" + image_name + "\", \"page\": 0, \"x\": 0, \"y\": 0, \"w\": 64, \"h\": 64}]}");
  return rel_path;
}

// atlas_asset::load_contents() (unlike texture_asset's render-time
// resolution, which mock_scene_renderer's get_or_load_texture() bypasses
// entirely) runs for real on asset_manager's background worker -- polls
// until it settles so callers can rely on sprite_component::resolved_atlas()
// finding a fully-populated atlas_asset on the very next call, rather than
// racing the very first render_viewport() call after
// build_test_scene().
void wait_for_atlas_loaded(genie::context& gs, const std::string& path) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    auto found = gs.asset_manager->find(path, "AtlasAsset"_key);
    if (found && found->get_as<bison::key_t>("state"_key, bison::key_t{0U}).id != "loading"_key.id)
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// Builds a scene with one layer and two objects at distinct positions
// (0,0) and (60,0), each a 10x10 single-cell mesh sharing one atlas
// image and a distinct tint, saves it and reloads it through
// scene_manager (exercising the real Step 7 save/load path, not a
// hand-wired in-memory tree) under the name "TestScene".
void build_test_scene(genie::context& gs) {
  write_test_atlas(gs, "textures/test.atlas", "chair");

  gs.asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/test.atlas");

  auto make_object = [](float x, float y) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
    (*mesh)["color"_key] = std::vector<float>{0.5f, 0.25f, 0.75f, 1.0f};
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

    return obj;
  };

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object(0.0f, 0.0f))});
  lyr->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object(60.0f, 0.0f))});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("scene.bin", "TestScene"_key), nullptr);
}

// Builds a scene with one layer and one object at the world origin carrying
// a TextComponent (a 40x20 box, string @p text_value) referencing a
// FontAsset, saved and reloaded as "TextScene" -- mirrors build_test_scene()'s
// save/load-through-scene_manager convention.
void build_text_test_scene(genie::context& gs, const std::string& text_value = "Hello") {
  // A real TTF: text is rasterized by genie's own glyph atlas
  // (spec/34_post_processing section 3.8).
  std::filesystem::create_directories(gs.resource_dir / "fonts");
  std::filesystem::copy_file(GENIE_TEST_FONT, gs.resource_dir / "fonts" / "test.ttf",
      std::filesystem::copy_options::overwrite_existing);
  auto font = gs.asset_manager->load("fonts/test.ttf", "FontAsset"_key);
  for (int i = 0; i < 400 && font->state().id == "loading"_key.id; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  (*text)["width"_key] = 40.0f;
  (*text)["height"_key] = 20.0f;
  (*text)["text"_key] = text_value;
  text->set_font_name("fonts/test.ttf");
  obj->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Label"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("text_scene.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("text_scene.bin", "TextScene"_key), nullptr);
}

// Minimal 16-bit PCM mono WAV -- content doesn't matter (this exercises
// audio_manager's playback/position wiring, not decode correctness, which
// src/audio/tests/test_audio_classes.cpp already covers), only that it's a
// file miniaudio can actually open and mix.
std::string make_wav_bytes() {
  constexpr std::uint32_t kSampleRate = 48000;
  constexpr std::uint32_t kFrameCount = kSampleRate; // 1s, long enough to
                                                      // outlive this test.
  std::string out;
  auto put = [&](const void* p, std::size_t n) { out.append(static_cast<const char*>(p), n); };
  auto put_u32 = [&](std::uint32_t v) { put(&v, sizeof(v)); };
  auto put_u16 = [&](std::uint16_t v) { put(&v, sizeof(v)); };
  std::uint32_t data_bytes = kFrameCount * sizeof(std::int16_t);
  std::uint32_t byte_rate = kSampleRate * sizeof(std::int16_t);
  out.reserve(44 + data_bytes);
  put("RIFF", 4);
  put_u32(36 + data_bytes);
  put("WAVE", 4);
  put("fmt ", 4);
  put_u32(16);
  put_u16(1);
  put_u16(1);
  put_u32(kSampleRate);
  put_u32(byte_rate);
  put_u16(static_cast<std::uint16_t>(sizeof(std::int16_t)));
  put_u16(16);
  put("data", 4);
  put_u32(data_bytes);
  out.append(data_bytes, '\0'); // silence -- only playback/position wiring is under test
  return out;
}

// Ticks until the active scene has started, which waits for its assets.
void update_until_started(wish::imgui_renderer& renderer, genie::context& gs) {
  for (int i = 0; i < 2000 && !gs.scene_manager->started(); ++i) {
    genie::update_session(renderer, gs);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
}

// Builds a scene with one layer holding an AudioListenerComponent object at
// the origin and an AudioSourceComponent object at (@p source_x, @p
// source_y), looping so it stays playing across more than one
// render_viewport() call -- saved and reloaded as "AudioTestScene", mirroring
// build_test_scene()'s save/load-through-scene_manager convention. Returns
// the loaded scene (so a test can look the source object back up by id via
// scene::find_object()) and writes the source object's id to @p out_source_id.
genie::scene_ptr build_audio_test_scene(
    genie::context& gs, float source_x, float source_y, bison::key_t& out_source_id) {
  auto full_path = gs.resource_dir / "sfx/tone.wav";
  std::filesystem::create_directories(full_path.parent_path());
  {
    std::ofstream out(full_path, std::ios::binary);
    auto bytes = make_wav_bytes();
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  gs.asset_manager->load("sfx/tone.wav", "SoundAsset"_key);

  auto listener_obj = genie::object::create("Listener");
  {
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    listener_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto listener = dynamic::instantiate<genie::audio_listener>("genie"_key, "AudioListenerComponent"_key);
    listener_obj->set_component(
        "AudioListenerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener)});
  }

  auto source_obj = genie::object::create("Source");
  out_source_id = source_obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  {
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(source_x, source_y);
    source_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

    auto src = dynamic::instantiate<genie::audio_source>("genie"_key, "AudioSourceComponent"_key);
    (*src)["sound_name"_key] = std::string{"sfx/tone.wav"};
    (*src)["loop"_key] = true;
    (*src)["autoplay"_key] = true;
    source_obj->set_component("AudioSourceComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(src)});
  }

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  lyr->add_object("Listener"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(listener_obj)});
  lyr->add_object("Source"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(source_obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  sc->save("audio_scene.bin", gs.resource_dir);
  return gs.scene_manager->load("audio_scene.bin", "AudioTestScene"_key);
}

std::shared_ptr<wish::ui_element> make_viewport(int32_t width = 200, int32_t height = 200, float camera_x = 0.0f,
    float camera_y = 0.0f, float camera_zoom = 1.0f, float gamma = 1.0f, const std::string& scene = "TestScene") {
  auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  (*vp)["width"_key] = width;
  (*vp)["height"_key] = height;
  genie::vec2_field_view camera_position_view((*vp)["camera_position"_key]);
  camera_position_view = genie::vec2{camera_x, camera_y};
  (*vp)["camera_zoom"_key] = camera_zoom;
  (*vp)["gamma"_key] = gamma;
  (*vp)["scene"_key] = scene;
  return vp;
}

} // namespace

// ── Draw pass: correct quad count and world-to-screen coordinates ────────────

TEST_F(RenderViewportTest, DrawsExpectedQuadsAtWorldToScreenCorrectCoordinates) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport();
  mock_scene_renderer renderer;

  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_TRUE(renderer.rendered());
  EXPECT_EQ(renderer.target_w(), 200);
  EXPECT_EQ(renderer.target_h(), 200);
  ASSERT_EQ(renderer.geometry_index_count(), 12); // 6 indices/quad * 2 quads
  auto quads = renderer.quads();
  ASSERT_EQ(quads.size(), 2u);

  // width=200,height=200,camera at origin,zoom=1 -> screen = world + (100,100).
  // Object A at (0,0), 10x10 mesh: world corners (-5,-5)..(5,5) -> screen (95,95)..(105,105).
  // Object B at (60,0): world corners (55,-5)..(65,5) -> screen (155,95)..(165,105).
  ImVec2 expected_center_a(100.0f, 100.0f);
  ImVec2 expected_center_b(160.0f, 100.0f);

  bool found_a = false, found_b = false;
  for (const auto& q : quads) {
    if (std::abs(q.center.x - expected_center_a.x) < 0.01f && std::abs(q.center.y - expected_center_a.y) < 0.01f) {
      found_a = true;
      EXPECT_NEAR(q.p1.x, 95.0f, 0.01f);
      EXPECT_NEAR(q.p1.y, 95.0f, 0.01f);
      EXPECT_NEAR(q.p3.x, 105.0f, 0.01f);
      EXPECT_NEAR(q.p3.y, 105.0f, 0.01f);
      // Single-cell (1x1 grid) mesh samples the whole image.
      EXPECT_NEAR(q.uv1.x, 0.0f, 0.01f);
      EXPECT_NEAR(q.uv1.y, 0.0f, 0.01f);
      EXPECT_NEAR(q.uv3.x, 1.0f, 0.01f);
      EXPECT_NEAR(q.uv3.y, 1.0f, 0.01f);
      // Tint matches the mesh's r/g/b/a (the geometry vertex colour).
      EXPECT_NEAR(q.v0.r, 0.5f, 0.01f);
      EXPECT_NEAR(q.v0.g, 0.25f, 0.01f);
      EXPECT_NEAR(q.v0.b, 0.75f, 0.01f);
      EXPECT_NEAR(q.v0.a, 1.0f, 0.01f);
    } else if (std::abs(q.center.x - expected_center_b.x) < 0.01f &&
               std::abs(q.center.y - expected_center_b.y) < 0.01f) {
      found_b = true;
      EXPECT_NEAR(q.p1.x, 155.0f, 0.01f);
      EXPECT_NEAR(q.p1.y, 95.0f, 0.01f);
      EXPECT_NEAR(q.p3.x, 165.0f, 0.01f);
      EXPECT_NEAR(q.p3.y, 105.0f, 0.01f);
    }
  }
  EXPECT_TRUE(found_a);
  EXPECT_TRUE(found_b);

  // Both quads share one atlas page -> the same resolved ImTextureID.
  ASSERT_EQ(renderer.texture_ids.size(), 1u);

  sa.stop();
}

// ── Layer sorting (spec/27_sprite_sorting step 6) ───────────────────────────

namespace {

/// @brief Two overlapping 10x10 sprites on one layer: "Low" at y = 4 and
///        "High" at y = -4. On an Index layer "Low" has the lower sort order
///        (drawn first); on a YSort layer both have sort order 0.
void build_sorting_test_scene(genie::context& gs, bison::key_t sort_mode) {
  write_test_atlas(gs, "textures/test.atlas", "chair");
  gs.asset_manager->load("textures/test.atlas", "AtlasAsset"_key);
  wait_for_atlas_loaded(gs, "textures/test.atlas");

  const bool by_order = sort_mode == "Index"_key;
  auto make_object = [by_order](const std::string& name, float y, float depth) {
    auto obj = genie::object::create(name); // named, with a stable id
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(0.0f, y);
    // Larger depth, further back: the sort order (pose depth is gone).
    if (by_order)
      (*pose)["sort_order"_key] = static_cast<int32_t>(std::lround(-depth * 1000.0f));
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 10.0f;
    (*mesh)["height"_key] = 10.0f;
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    (*mesh)["image"_key] = std::string{"textures/test.atlas#chair"};
    return obj;
  };
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = sort_mode;
  lyr->add_object("Low"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object("Low", 4.0f, 5.0f))});
  lyr->add_object("High"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object("High", -4.0f, -5.0f))});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->save("sorting.bin", gs.resource_dir);
  ASSERT_NE(gs.scene_manager->load("sorting.bin", "TestScene"_key), nullptr);
}

/// @brief Screen-space centre y of each drawn quad, in draw order.
/// @param in_frame  The fixture's `in_frame()`.
std::vector<float> drawn_center_ys(
    genie::context& gs, const std::function<void(const std::function<void()>&)>& in_frame) {
  auto vp = make_viewport();
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, gs); });
  std::vector<float> ys;
  for (const auto& q : renderer.quads())
    ys.push_back(q.center.y);
  return ys;
}

} // namespace

TEST_F(RenderViewportTest, YSortLayerDrawsLowerSpriteLast) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  build_sorting_test_scene(*sa.ctx, "YSort"_key);
  auto ys = drawn_center_ys(*sa.ctx, in_frame);
  ASSERT_EQ(ys.size(), 2u);
  EXPECT_LT(ys[0], ys[1]); // "High" (smaller y) first, "Low" in front
  sa.stop();
}

TEST_F(RenderViewportTest, IndexLayerOrdersBySortOrder) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  build_sorting_test_scene(*sa.ctx, "Index"_key);
  auto ys = drawn_center_ys(*sa.ctx, in_frame);
  ASSERT_EQ(ys.size(), 2u);
  EXPECT_GT(ys[0], ys[1]); // larger depth ("Low") drawn first, as before
  sa.stop();
}

namespace {

/// @brief Window draw-list vertices added by one render of the
///        sorting scene with "Low" selected.
int selection_overlay_vertices(
    genie::context& gs, const std::function<void(const std::function<void()>&)>& in_frame) {
  auto sc = gs.scene_manager->find("TestScene"_key);
  bison::key_t low_id{};
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    lyr.for_each_descendant([&](genie::object& obj) {
      if (obj.get_as<std::string>("name"_key, "") == "Low")
        low_id = obj.id();
    });
  });
  gs.editor_manager->enter_edit_mode(gs);
  gs.editor_manager->select(genie::object_ref{"TestScene"_key, low_id});
  auto vp = make_viewport();
  mock_scene_renderer renderer;
  int added = 0;
  in_frame([&] {
    const int before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp, gs);
    added = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
  });
  return added;
}

} // namespace

TEST_F(RenderViewportTest, SortPointMarkerDrawnForSelectionInEveryMode) {
  // Every layer is sorted now (the Depth mode is gone, spec/56_scene_grid
  // 3.7): YSort and Index both mark the selection's sort point.
  int with_marker = 0, without_marker = 0;
  {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    build_sorting_test_scene(*sa.ctx, "YSort"_key);
    with_marker = selection_overlay_vertices(*sa.ctx, in_frame);
    sa.stop();
  }
  {
    test::session_host sa{std::make_unique<wish::null_renderer>()};
    sa.start();
    build_sorting_test_scene(*sa.ctx, "Index"_key);
    without_marker = selection_overlay_vertices(*sa.ctx, in_frame);
    sa.stop();
  }
  EXPECT_EQ(with_marker, without_marker);
  // Two marker lines (a thick ImDrawList line is one 4-vertex quad) and
  // the selection outline.
  EXPECT_GT(without_marker, 8);
}

// ── Grid + wireframe overlays (editor_manager::show_grid()/current_debug_view()) ──

TEST_F(RenderViewportTest, ShowGridDrawsExtraOverlayGeometryOnTheWindowDrawList) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport();
  mock_scene_renderer renderer;

  int vtx_without_grid = 0;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    vtx_without_grid = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  gs->editor_manager->set_show_grid(true);
  int vtx_with_grid = 0;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    vtx_with_grid = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  EXPECT_GT(vtx_with_grid, vtx_without_grid);

  sa.stop();
}

TEST_F(RenderViewportTest, WireframeDebugViewDrawsExtraOverlayGeometryOnTheWindowDrawList) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport();
  mock_scene_renderer renderer;

  int vtx_normal = 0;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    vtx_normal = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  gs->editor_manager->set_debug_view(genie::viewport_debug_view::wireframe);
  int vtx_wireframe = 0;
  in_frame([&] {
    genie::render_viewport(renderer, *vp, *gs);
    vtx_wireframe = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  EXPECT_GT(vtx_wireframe, vtx_normal);

  sa.stop();
}

// ── Audio: update_session() actually drives audio_manager::tick() ────────────
//
// Complements src/audio/tests/test_audio_manager.cpp (which calls tick()
// directly) by proving the real call site added to update_session()
// (spec/10_audio/DESIGN.md's "`audio_manager`" section) actually runs during a
// real update_session() call -- two consecutive calls, with the source object's
// position changed via pose_component::set_position() between them, must
// produce two different engine-reported positions. update_session() -- not
// render_viewport() -- is what ticks managers now (see that function's doc
// comment): manager ticking was moved out of
// render_viewport_deferred() so a scene shown by more
// than one Viewport in the same frame is still only simulated once (the bug
// this whole call-site move fixes).

TEST_F(RenderViewportTest, UpdateSessionDrivesAudioManagerTickAndPushesPositionUpdates) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(gs->audio_manager, nullptr);

  bison::key_t source_id{0U};
  auto sc = build_audio_test_scene(*gs, 10.0f, 20.0f, source_id);
  ASSERT_NE(sc, nullptr);

  auto vp = make_viewport(200, 200, 0.0f, 0.0f, 1.0f, 1.0f, "AudioTestScene");
  mock_scene_renderer renderer;

  update_until_started(renderer, *gs);
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto pos1 = gs->audio_manager->debug_source_position(source_id);
  EXPECT_NEAR(pos1.x, 10.0f, 0.01f);
  EXPECT_NEAR(pos1.y, 20.0f, 0.01f);

  auto* source_obj = sc->find_object(source_id);
  ASSERT_NE(source_obj, nullptr);
  auto* pose = dynamic_cast<genie::pose_component*>(source_obj->find_component("PoseComponent"_key));
  ASSERT_NE(pose, nullptr);
  pose->set_position(70.0f, -30.0f);

  genie::update_session(renderer, *gs);
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto pos2 = gs->audio_manager->debug_source_position(source_id);
  EXPECT_NEAR(pos2.x, 70.0f, 0.01f);
  EXPECT_NEAR(pos2.y, -30.0f, 0.01f);

  sa.stop();
}

// ── A scene starts once it is loaded (spec/35_async_loading section 5) ──────

TEST_F(RenderViewportTest, ScriptsStartWhenTheAssetsOfTheirSceneAreLoaded) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  std::ofstream(gs->resource_dir / "starter.py") << "import genie\n"
                                                    "class Starter(genie.Behaviour):\n"
                                                    "    def on_start(self):\n"
                                                    "        genie.publish('started')\n";
  int starts = 0;
  const auto sub = gs->event_manager->subscribe("started"_key, [&](const auto&) { ++starts; });
  auto obj = genie::object::create("starter");
  auto scripts = dynamic::instantiate<genie::script_component>("genie"_key, "ScriptComponent"_key);
  scripts->add_slot("starter.py");
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(scripts)});
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  layer->add_object("starter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});

  // No asset loads while every worker waits here.
  std::promise<void> gate;
  const std::shared_future<void> opened = gate.get_future().share();
  for (unsigned i = 0; i < gs->asset_manager->pool().worker_count(); ++i)
    gs->asset_manager->pool().submit([opened]() -> genie::load_pool::finisher {
      opened.wait();
      return {};
    });
  gs->scene_manager->add("StartScene"_key, sc);
  mock_scene_renderer renderer;
  for (int i = 0; i < 3; ++i)
    genie::update_session(renderer, *gs);
  EXPECT_EQ(starts, 0);
  gate.set_value();
  for (int i = 0; i < 2000 && starts == 0; ++i) {
    genie::update_session(renderer, *gs);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  EXPECT_EQ(starts, 1);
  gs->event_manager->unsubscribe(sub);
  sa.stop();
}

// ── The manager-duplication fix itself: render_viewport() never ticks ────────
//
// Direct regression test for the reported bug: previously, ticking managers
// inside render_viewport_deferred() meant a scene
// shown by more than one Viewport was simulated once per Viewport per frame.
// Proves the fix two ways: (1) render_viewport() alone, called repeatedly,
// never advances audio state (nothing ticks without an update_session() call
// first); (2) two distinct Viewport nodes pointing at the *same* scene,
// rendered after a single update_session() call, both observe the exact same
// (single) tick's result -- not two different results from two ticks.

TEST_F(RenderViewportTest, RenderViewportAloneNeverTicksManagers) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(gs->audio_manager, nullptr);

  bison::key_t source_id{0U};
  auto sc = build_audio_test_scene(*gs, 10.0f, 20.0f, source_id);
  ASSERT_NE(sc, nullptr);

  auto vp = make_viewport(200, 200, 0.0f, 0.0f, 1.0f, 1.0f, "AudioTestScene");
  mock_scene_renderer renderer;

  // No update_session() call: audio_manager never discovers the source, so
  // its position query returns the manager's not-tracked default rather than
  // the object's real (10, 20) position -- proving render_viewport() itself
  // did not tick anything, however many times it's called.
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  auto pos = gs->audio_manager->debug_source_position(source_id);
  EXPECT_NE(pos.x, 10.0f);

  sa.stop();
}

TEST_F(RenderViewportTest, TwoViewportsOnTheSameSceneObserveOneTickNotTwo) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  ASSERT_NE(gs->audio_manager, nullptr);

  bison::key_t source_id{0U};
  auto sc = build_audio_test_scene(*gs, 10.0f, 20.0f, source_id);
  ASSERT_NE(sc, nullptr);

  // Two independent Viewport widgets, as if the same scene were docked into
  // both a "Scene" and a "Game" panel in the same frame.
  auto vp1 = make_viewport(200, 200, 0.0f, 0.0f, 1.0f, 1.0f, "AudioTestScene");
  auto vp2 = make_viewport(320, 240, 0.0f, 0.0f, 1.0f, 1.0f, "AudioTestScene");
  mock_scene_renderer renderer;

  update_until_started(renderer, *gs);
  in_frame([&] { genie::render_viewport(renderer, *vp1, *gs); });
  auto pos_from_vp1 = gs->audio_manager->debug_source_position(source_id);
  in_frame([&] { genie::render_viewport(renderer, *vp2, *gs); });
  auto pos_from_vp2 = gs->audio_manager->debug_source_position(source_id);

  // Both widgets observe the exact same, single tick's result -- rendering
  // a second Viewport over the same already-ticked scene must not advance
  // (or otherwise change) anything.
  EXPECT_NEAR(pos_from_vp1.x, 10.0f, 0.01f);
  EXPECT_NEAR(pos_from_vp1.y, 20.0f, 0.01f);
  EXPECT_NEAR(pos_from_vp2.x, pos_from_vp1.x, 0.001f);
  EXPECT_NEAR(pos_from_vp2.y, pos_from_vp1.y, 0.001f);

  sa.stop();
}

// ── No-op / early-out paths ───────────────────────────────────────────────────

TEST_F(RenderViewportTest, EmptySceneFieldReservesSpaceWithoutThrowing) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;

  auto vp = make_viewport(200, 200, 0, 0, 1.0f, 1.0f, /*scene=*/"");
  mock_scene_renderer renderer;
  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));
  EXPECT_FALSE(renderer.rendered());

  sa.stop();
}

TEST_F(RenderViewportTest, UnknownSceneNameIsSafeNoOp) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;

  auto vp = make_viewport(200, 200, 0, 0, 1.0f, 1.0f, "NoSuchScene");
  mock_scene_renderer renderer;
  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));
  EXPECT_FALSE(renderer.rendered());

  sa.stop();
}

TEST_F(RenderViewportTest, NonPositiveSizeIsSafeNoOp) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport(0, 0);
  mock_scene_renderer renderer;
  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));
  EXPECT_FALSE(renderer.rendered());

  sa.stop();
}

// A renderer that doesn't implement deferred_capable_renderer (the headless
// imgui_renderer base) must degrade to the reserve-space no-op, never throw.
TEST_F(RenderViewportTest, RendererWithoutDeferredSupportIsSafeNoOp) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport();
  wish::imgui_renderer renderer; // base class: not deferred-capable
  EXPECT_NO_THROW(in_frame([&] { genie::render_viewport(renderer, *vp, *gs); }));

  sa.stop();
}

// ── Event dispatch (Step 13's deferred piece) ─────────────────────────────────

TEST_F(RenderViewportTest, DispatchesSceneWillRenderAndSceneRenderedAroundTheDraw) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  std::vector<bison::key_t> order;
  gs->event_manager->subscribe("scene_will_render"_key, [&](const genie::event&) { order.push_back("will"_key); });
  gs->event_manager->subscribe("scene_rendered"_key, [&](const genie::event&) { order.push_back("done"_key); });

  // dispatch() (called internally by render_viewport, at the start and end
  // of its draw pass) only delivers events already queued before it runs --
  // send() both before calling render_viewport so each dispatch() point has
  // something to deliver.
  gs->event_manager->send("scene_will_render"_key, bison::key_t{0U}, nullptr);
  gs->event_manager->send("scene_rendered"_key, bison::key_t{0U}, nullptr);

  auto vp = make_viewport();
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });

  ASSERT_EQ(order.size(), 2u);
  EXPECT_EQ(order[0], "will"_key);
  EXPECT_EQ(order[1], "done"_key);

  sa.stop();
}

// ── Text overlay (shared, mode-agnostic -- spec/07_rendering/DESIGN.md) ─────

TEST_F(RenderViewportTest, TextComponentDrawsGlyphQuadsInTheGeometryPass) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);

  auto vp = make_viewport(200, 200, 0.0f, 0.0f, 1.0f, 1.0f, "TextScene");
  mock_scene_renderer renderer;

  int vtx_before = 0, vtx_after = 0;
  in_frame([&] {
    vtx_before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp, *gs);
    vtx_after = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  // Text is geometry now (spec/34_post_processing section 3.8): one quad per
  // glyph of "Hello" in the geometry pass, and nothing on the window draw
  // list beyond the composite image.
  // "Hello" wraps in the 40x20 box: the line that leaves it is dropped.
  EXPECT_GT(renderer.text_vertex_count(), 0);
  EXPECT_EQ(renderer.text_vertex_count() % 4, 0);
  EXPECT_EQ(vtx_after - vtx_before, 4);

  sa.stop();
}

TEST_F(RenderViewportTest, TextComponentIsCulledWhenOutsideCameraRect) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);

  // The label sits at the world origin; a camera centered far away never
  // overlaps its box, so it must be culled -- same contract as
  // layer::query()'s mesh-cell culling, just via a direct rect test.
  auto vp = make_viewport(200, 200, 10000.0f, 10000.0f, 1.0f, 1.0f, "TextScene");
  mock_scene_renderer renderer;

  int vtx_before = 0, vtx_after = 0;
  in_frame([&] {
    vtx_before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp, *gs);
    vtx_after = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  // Only the composite's own quad (4 vertices) should land -- no glyphs.
  EXPECT_EQ(vtx_after - vtx_before, 4);

  sa.stop();
}

TEST_F(RenderViewportTest, TextComponentWithEmptyTextDrawsNothing) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs, /*text_value=*/"");

  auto vp = make_viewport(200, 200, 0.0f, 0.0f, 1.0f, 1.0f, "TextScene");
  mock_scene_renderer renderer;

  int vtx_before = 0, vtx_after = 0;
  in_frame([&] {
    vtx_before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    genie::render_viewport(renderer, *vp, *gs);
    vtx_after = ImGui::GetWindowDrawList()->VtxBuffer.Size;
  });

  // Only the composite's own quad (4 vertices) should land -- no glyphs.
  EXPECT_EQ(vtx_after - vtx_before, 4);

  sa.stop();
}

// Fill mode (spec/06_viewport/DESIGN.md "Fields"): a negative width/height
// renders at the enclosing window's remaining content region, and publishes
// that size back as __view_width/__view_height.
TEST_F(RenderViewportTest, NegativeSizeFillsTheWindowContentRegion) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto vp = make_viewport(-1, -1);
  mock_scene_renderer renderer;
  ImVec2 avail{};
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(400, 300));
  in_frame([&] {
    avail = ImGui::GetContentRegionAvail();
    genie::render_viewport(renderer, *vp, *gs);
  });
  ASSERT_TRUE(renderer.rendered());
  EXPECT_EQ(renderer.target_w(), static_cast<int>(avail.x));
  EXPECT_EQ(renderer.target_h(), static_cast<int>(avail.y));
  EXPECT_EQ((*vp)["__view_width"_key].as<int32_t>(), static_cast<int32_t>(avail.x));
  EXPECT_EQ((*vp)["__view_height"_key].as<int32_t>(), static_cast<int32_t>(avail.y));
  sa.stop();
}

// The player's and the Game panel's view: "reference_size" letterboxes it; the full
// build's GameShell has no such field and fills its window.
TEST_F(RenderViewportTest, FillModeKeepsTheReferenceRatioOnlyWhenGiven) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);

  auto render = [&](const auto& vp) {
    mock_scene_renderer renderer;
    // in_frame() opens the window, so size it from inside; applied next frame.
    in_frame([] { ImGui::SetWindowSize(ImVec2(400, 400)); });
    in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
    EXPECT_TRUE(renderer.rendered());
    return std::pair{renderer.target_w(), renderer.target_h()};
  };

  auto full = make_viewport(-1, -1);
  (*full)["edge_to_edge"_key] = true;
  const auto [full_w, full_h] = render(full);
  EXPECT_GT(full_h, 300);

  auto player = make_viewport(-1, -1);
  (*player)["edge_to_edge"_key] = true;
  (*player)["reference_size"_key] = std::vector<float>{1280.0f, 720.0f};
  const auto [w, h] = render(player);
  EXPECT_EQ(w, full_w);
  EXPECT_NEAR(h, w * 9 / 16, 1);

  // The editor's Game panel: the same inside the window's padding, or the
  // whole panel when no screen is chosen ("Free").
  auto panel = make_viewport(-1, -1);
  (*panel)["reference_size"_key] = std::vector<float>{720.0f, 1280.0f};
  const auto [panel_w, panel_h] = render(panel);
  EXPECT_GT(panel_h, 300);
  EXPECT_NEAR(panel_w, panel_h * 9 / 16, 1);
  (*panel)["reference_size"_key] = std::vector<float>{0.0f, 0.0f};
  const auto [free_w, free_h] = render(panel);
  EXPECT_EQ(free_h, panel_h);
  EXPECT_GT(free_w, 300);

  // A panel its bar already fills: nothing to draw, and no ImGui assertion.
  (*panel)["reference_size"_key] = std::vector<float>{1280.0f, 720.0f};
  mock_scene_renderer renderer;
  in_frame([&] {
    ImGui::Dummy(ImVec2(10.0f, ImGui::GetContentRegionAvail().y));
    genie::render_viewport(renderer, *panel, *gs);
  });
  EXPECT_FALSE(renderer.rendered());
  sa.stop();
}

// ── Camera parallax (spec/25_camera_parallax/PLAN.md steps 4 and 7) ─────────

namespace {

// The one layer ("L") of scene @p scene_name, as loaded by build_test_scene()
// / build_text_test_scene().
genie::layer& loaded_layer(genie::context& gs, const char* scene_name) {
  auto sc = gs.scene_manager->find(bison::key_t{scene_name});
  genie::layer* lyr = nullptr;
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    if (!lyr)
      lyr = &l;
  });
  return *lyr;
}

const captured_quad* quad_near(const std::vector<captured_quad>& quads, float cx, float cy) {
  for (const auto& q : quads)
    if (std::abs(q.center.x - cx) < 0.01f && std::abs(q.center.y - cy) < 0.01f)
      return &q;
  return nullptr;
}

} // namespace

TEST_F(RenderViewportTest, FarLayerQuadMovesHalfAsFarWhenCameraMoves) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  loaded_layer(*gs, "TestScene")["camera_distance"_key] = 2.0f;

  // Camera at the origin: A stays at the centre, B (x=60) draws at 100+30,
  // both at half size.
  auto vp = make_viewport();
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto quads = renderer.quads();
  const captured_quad* b = quad_near(quads, 130.0f, 100.0f);
  ASSERT_NE(b, nullptr);
  EXPECT_NEAR(b->p3.x - b->p1.x, 5.0f, 0.01f);
  ASSERT_NE(quad_near(quads, 100.0f, 100.0f), nullptr);

  // Camera moved 20 to the right: A moves 10 px to the left, not 20.
  auto moved = make_viewport(200, 200, 20.0f, 0.0f);
  mock_scene_renderer renderer2;
  in_frame([&] { genie::render_viewport(renderer2, *moved, *gs); });
  EXPECT_NE(quad_near(renderer2.quads(), 90.0f, 100.0f), nullptr);

  sa.stop();
}

TEST_F(RenderViewportTest, NearLayerQuadIsDrawnTwiceAsLarge) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  loaded_layer(*gs, "TestScene")["camera_distance"_key] = 0.5f;

  auto vp = make_viewport();
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto quads = renderer.quads();
  const captured_quad* a = quad_near(quads, 100.0f, 100.0f);
  ASSERT_NE(a, nullptr);
  EXPECT_NEAR(a->p1.x, 90.0f, 0.01f);
  EXPECT_NEAR(a->p3.x, 110.0f, 0.01f);

  sa.stop();
}

TEST_F(RenderViewportTest, ScreenSpaceLayerIgnoresCameraPosition) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  loaded_layer(*gs, "TestScene")["screen_space"_key] = true;

  auto vp = make_viewport(200, 200, 400.0f, -300.0f);
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto quads = renderer.quads();
  EXPECT_NE(quad_near(quads, 100.0f, 100.0f), nullptr);
  EXPECT_NE(quad_near(quads, 160.0f, 100.0f), nullptr);

  sa.stop();
}

TEST_F(RenderViewportTest, FarLayerCullsWithItsOwnVisibleRect) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  loaded_layer(*gs, "TestScene")["camera_distance"_key] = 2.0f;

  // Camera at x=-120: the base view covers x in [-220, -20], which holds
  // neither object; the far layer covers [-320, 80] and draws both.
  auto vp = make_viewport(200, 200, -120.0f, 0.0f);
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  auto quads = renderer.quads();
  EXPECT_EQ(quads.size(), 2u);
  EXPECT_NE(quad_near(quads, 160.0f, 100.0f), nullptr); // A: 100 + 120 * 0.5
  EXPECT_NE(quad_near(quads, 190.0f, 100.0f), nullptr); // B: 100 + 180 * 0.5

  sa.stop();
}

TEST_F(RenderViewportTest, TextOnFarLayerFollowsLayerView) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_text_test_scene(*gs);
  loaded_layer(*gs, "TextScene")["camera_distance"_key] = 4.0f;

  // Camera at x=300: the base view ([200, 400]) misses the label at the
  // origin, the far layer's view ([-100, 700]) does not.
  auto vp = make_viewport(200, 200, 300.0f, 0.0f, 1.0f, 1.0f, "TextScene");
  mock_scene_renderer renderer;
  in_frame([&] { genie::render_viewport(renderer, *vp, *gs); });
  // "Hello" wraps in the 40x20 box: the line that leaves it is dropped.
  EXPECT_GT(renderer.text_vertex_count(), 0);
  EXPECT_EQ(renderer.text_vertex_count() % 4, 0);

  sa.stop();
}

TEST_F(RenderViewportTest, GridSpacingScalesWithActiveLayerDistance) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  genie::layer& lyr = loaded_layer(*gs, "TestScene");
  auto vp = make_viewport();
  mock_scene_renderer renderer;

  auto grid_vtx = [&](float distance) {
    lyr["camera_distance"_key] = distance;
    int without = 0, with = 0;
    gs->editor_manager->set_show_grid(false);
    in_frame([&] {
      genie::render_viewport(renderer, *vp, *gs);
      without = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    });
    gs->editor_manager->set_show_grid(true);
    in_frame([&] {
      genie::render_viewport(renderer, *vp, *gs);
      with = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    });
    return with - without;
  };

  // Nearer layer: bigger cells, fewer lines; farther: smaller cells, more.
  const int near_vtx = grid_vtx(0.5f);
  const int ref_vtx = grid_vtx(1.0f);
  const int far_vtx = grid_vtx(4.0f);
  EXPECT_LT(near_vtx, ref_vtx);
  EXPECT_LT(ref_vtx, far_vtx);

  sa.stop();
}

TEST_F(RenderViewportTest, GridToggleAppliesToPerspectiveAndSideViews) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  auto vp = make_viewport();
  mock_scene_renderer renderer;

  auto grid_vtx = [&] {
    int without = 0, with = 0;
    for (const bool show : {false, true}) {
      gs->editor_manager->set_show_grid(show);
      in_frame([&] {
        genie::render_viewport(renderer, *vp, *gs);
        (show ? with : without) = ImGui::GetWindowDrawList()->VtxBuffer.Size;
      });
    }
    return with - without;
  };

  gs->editor_manager->set_view_perspective(true);
  EXPECT_GT(grid_vtx(), 0);
  gs->editor_manager->set_view_perspective(false);
  gs->editor_manager->set_view_pitch(genie::view_pitch::side);
  EXPECT_GT(grid_vtx(), 0);

  sa.stop();
}

TEST_F(RenderViewportTest, GridFollowsTheSelectedFloorWithoutASelectedTilemap) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  auto vp = make_viewport();
  mock_scene_renderer renderer;
  gs->editor_manager->set_show_grid(true);
  gs->editor_manager->set_view_perspective(true);

  auto vertices = [&](int32_t level) {
    gs->editor_manager->set_tile_level(level);
    std::vector<std::pair<float, float>> verts;
    in_frame([&] {
      auto* dl = ImGui::GetWindowDrawList();
      const int start = dl->VtxBuffer.Size;
      genie::render_viewport(renderer, *vp, *gs);
      const ImVec2 origin = ImGui::GetItemRectMin();
      for (int i = start; i < dl->VtxBuffer.Size; ++i)
        verts.emplace_back(dl->VtxBuffer[i].pos.x - origin.x, dl->VtxBuffer[i].pos.y - origin.y);
    });
    return verts;
  };

  vertices(0); // lays the window out
  EXPECT_NE(vertices(0), vertices(3));

  sa.stop();
}

TEST_F(RenderViewportTest, GridDecimatesBelowMinimumPixelSpacing) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  genie::layer& lyr = loaded_layer(*gs, "TestScene");
  auto vp = make_viewport();
  mock_scene_renderer renderer;
  gs->editor_manager->set_show_grid(true);

  auto total_vtx = [&](float distance) {
    lyr["camera_distance"_key] = distance;
    int n = 0;
    in_frame([&] {
      genie::render_viewport(renderer, *vp, *gs);
      n = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    });
    return n;
  };

  // At distance 8 a 32-unit cell is exactly 4 px; at distance 64 it would be
  // 0.5 px (8x the lines) but is decimated back to >= 4 px.
  const int at_min = total_vtx(8.0f);
  const int far = total_vtx(64.0f);
  EXPECT_LE(far, at_min + at_min / 10);

  sa.stop();
}

TEST_F(RenderViewportTest, GridOnScreenSpaceLayerIgnoresCamera) {
  test::session_host sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  genie::context* gs = sa.ctx;
  build_test_scene(*gs);
  loaded_layer(*gs, "TestScene")["screen_space"_key] = true;
  gs->editor_manager->set_show_grid(true);

  auto first_vertex = [&](float camera_x) {
    auto vp = make_viewport(200, 200, camera_x, 0.0f);
    mock_scene_renderer renderer;
    // Positions relative to the Viewport image's top-left, so the window's
    // own layout does not matter.
    std::vector<ImVec2> verts;
    in_frame([&] {
      auto* dl = ImGui::GetWindowDrawList();
      const int start = dl->VtxBuffer.Size;
      genie::render_viewport(renderer, *vp, *gs);
      const ImVec2 origin = ImGui::GetItemRectMin();
      for (int i = start; i < dl->VtxBuffer.Size; ++i)
        verts.emplace_back(dl->VtxBuffer[i].pos.x - origin.x, dl->VtxBuffer[i].pos.y - origin.y);
    });
    return verts;
  };
  auto a = first_vertex(0.0f);
  auto b = first_vertex(37.0f);
  ASSERT_EQ(a.size(), b.size());
  for (std::size_t i = 0; i < a.size(); ++i) {
    EXPECT_NEAR(a[i].x, b[i].x, 1e-3f);
    EXPECT_NEAR(a[i].y, b[i].y, 1e-3f);
  }

  sa.stop();
}
