// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief genie app -- genie's equivalent of the wish app, running in
 *        standalone mode: server and client fused into one process, with no
 *        transport between them.
 *
 * Builds a small demo scene (four textured quads, one per resources/*.png
 * icon, laid out in a 2x2 grid with varied rotation/scale) and a Window
 * containing a Viewport that renders it, so a manual run of this binary
 * actually shows something (PLAN.md's Completion Criterion 3).
 */
#include "src/assets/material_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/standalone/genie_standalone.hpp"

#include <sdl/sdl3_renderer.hpp>
#include <ui/ui_importer.hpp>
#include <ui/ui_root.hpp>
#include <web/web_renderer.hpp>

#include "src/bison/bison_object.hpp"

#include <gflags/gflags.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#ifndef GENIE_RESOURCES_DIR
#define GENIE_RESOURCES_DIR "resources"
#endif

DEFINE_string(title, "Genie", "Window title");
DEFINE_int32(width, 1280, "Initial window width in pixels");
DEFINE_int32(height, 720, "Initial window height in pixels");
DEFINE_int32(font_size, 16, "Font size in pixels");
DEFINE_string(renderer, "sdl3", "Rendering backend: sdl3 or web");
// Deliberately separate flags from any future RMI transport port/address --
// this is the web renderer's own HTTP/WebSocket endpoint (see wish's
// src/web/DESIGN.md), an unrelated concept.
DEFINE_int32(web_port, 8080, "HTTP/WebSocket port for --renderer web");
DEFINE_string(web_bind, "127.0.0.1", "Bind address for --renderer web (localhost-only by default)");

namespace {

using bdg::bison::operator""_key;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;

// One entry in the demo's 2x2 grid of textured quads -- varied rotation/
// scale on a couple of them proves those aren't just always identity.
struct demo_quad {
  const char* texture_file; // filename under GENIE_RESOURCES_DIR
  float x, y; // world-space position
  float rotation; // radians
  float scale_x, scale_y;
};

constexpr demo_quad kDemoQuads[] = {
    {"Genie.png", -80.0f, -80.0f, 0.0f, 1.0f, 1.0f},
    {"Bison.png", 80.0f, -80.0f, 0.3f, 1.0f, 1.0f},
    {"Wish.png", -80.0f, 80.0f, 0.0f, 1.3f, 0.8f},
    {"BinaryDice.png", 80.0f, 80.0f, -0.2f, 1.0f, 1.0f},
};

// asset_manager only ever resolves paths relative to the session's sandboxed
// resource_dir (src/assets/asset_manager.cpp's resolve_or_throw() always
// passes allow_absolute=false, regardless of the session's
// allow_absolute_paths setting) -- so the demo's textures must actually live
// under resource_dir. Copies them in fresh every run (resource_dir is a new
// temp directory per session).
void install_demo_textures(const std::filesystem::path& resource_dir) {
  auto dest_dir = resource_dir / "textures";
  std::filesystem::create_directories(dest_dir);
  for (const auto& q : kDemoQuads) {
    std::filesystem::path src =
        std::filesystem::path(GENIE_RESOURCES_DIR) / q.texture_file;
    std::error_code ec;
    std::filesystem::copy_file(
        src,
        dest_dir / q.texture_file,
        std::filesystem::copy_options::overwrite_existing,
        ec);
    if (ec)
      std::cerr << "[genie] warning: failed to install demo texture " << src
                << ": " << ec.message() << "\n";
  }
}

// Builds a scene ("Demo") with one layer containing one textured quad per
// entry in kDemoQuads, saves it, and loads it through scene_manager -- the
// same in-process C++ construction (dynamic::instantiate<T>() +
// set_component()/add_object()/add_layer(), then a real save/load
// round-trip) src/imgui/tests/test_genie_ui_renderer.cpp's build_test_scene()
// uses, here with real PNGs instead of a synthetic test image.
void build_demo_scene(genie::context& gs) {
  auto lyr =
      bison::dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

  int index = 0;
  for (const auto& q : kDemoQuads) {
    std::string tex_path = std::string("textures/") + q.texture_file;
    std::string mat_path = std::string("materials/") + q.texture_file + ".mat";

    auto tex = std::dynamic_pointer_cast<genie::texture_asset>(
        gs.asset_manager->load(tex_path, "TextureAsset"_key));

    auto mat = std::dynamic_pointer_cast<genie::material_asset>(
        gs.asset_manager->load(mat_path, "MaterialAsset"_key));
    (*mat)["texture"_key] =
        bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(tex)};
    (*mat)["r"_key] = 1.0f;
    (*mat)["g"_key] = 1.0f;
    (*mat)["b"_key] = 1.0f;
    (*mat)["a"_key] = 1.0f;

    auto obj =
        bison::dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

    auto pose = bison::dynamic::instantiate<genie::pose_component>(
        "genie"_key, "PoseComponent"_key);
    (*pose)["position_x"_key] = q.x;
    (*pose)["position_y"_key] = q.y;
    (*pose)["rotation"_key] = q.rotation;
    (*pose)["scale_x"_key] = q.scale_x;
    (*pose)["scale_y"_key] = q.scale_y;
    obj->set_component(
        "PoseComponent"_key,
        bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(pose)});

    auto mesh = bison::dynamic::instantiate<genie::mesh_component>(
        "genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = 120.0f;
    (*mesh)["height"_key] = 120.0f;
    obj->set_component(
        "MeshComponent"_key,
        bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(mesh)});

    auto matc = bison::dynamic::instantiate<genie::material_component>(
        "genie"_key, "MaterialComponent"_key);
    matc->set_material_name(mat_path);
    obj->set_component(
        "MaterialComponent"_key,
        bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(matc)});

    lyr->add_object(
        bison::key_t{"obj" + std::to_string(index++)},
        bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(obj)});
  }

  auto sc = bison::dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer(
      "L"_key,
      bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(lyr)});

  sc->save("demo_scene.bin", gs.resource_dir);
  gs.scene_manager->load("demo_scene.bin", "Demo"_key);
}

// Builds a Window containing a Viewport showing the "Demo" scene and
// registers it as a top-level renderable object -- the same thing
// wish::ui_template::instantiate_prototype() does for a template's cloned
// root (src/ui/ui_template.cpp), simplified here since this demo needs
// neither RMI ids nor remote-destroy cleanup for its one fixed window.
void build_demo_window(wish::context& s) {
  static constexpr const char* kWindowDesc = R"({
    "type": "Window",
    "title": "genie -- textured quads demo",
    "width": 840,
    "height": 680,
    "closable": true,
    "children": {
      "view": { "type": "Viewport", "scene": "Demo", "width": 800, "height": 600 }
    }
  })";

  auto tree = wish::import_json(kWindowDesc);
  auto root = tree[""];

  const bison::key_t window_key{"__genie_demo_window"};
  s.top_level_objects[window_key] = root;
  if (auto* root_iface = dynamic_cast<wish::ui_root*>(root.get()))
    s.top_level_handlers[window_key] = root_iface;
}

// Fuses server+client into one process (genie::standalone), then builds the
// demo scene and window once the session (and its genie::context) exists.
class demo_session : public genie::standalone {
 public:
  using genie::standalone::standalone;

 protected:
  void on_session_created(wish::context& s) override {
    genie::standalone::on_session_created(
        s); // attaches asset/scene/event managers
    auto& gs = static_cast<genie::context&>(s);
    install_demo_textures(gs.resource_dir);
    build_demo_scene(gs);
    build_demo_window(gs);
  }
};

// Selects the concrete renderer backend named by --renderer, mirroring
// wish's own wish_server_app.cpp make_renderer(): throws if the requested
// backend wasn't compiled into this binary or the value is unrecognized.
// Both backends share the same render_fn_map construction parameter, so
// the Viewport hookup itself is identical either way.
std::unique_ptr<wish::renderer> make_renderer() {
  wish::render_fn_map render_fns{{"Viewport"_key.id, genie::render_viewport}};

  if (FLAGS_renderer == "sdl3") {
#ifdef WISH_SDL3_ENABLED
    return std::make_unique<wish::sdl3_renderer>(
        FLAGS_title.c_str(), FLAGS_width, FLAGS_height, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error("--renderer=sdl3 requested but this binary was built with WISH_ENABLE_SDL3=OFF");
#endif
  }
  if (FLAGS_renderer == "web") {
#ifdef WISH_WEB_ENABLED
    return std::make_unique<wish::web_renderer>(FLAGS_web_bind, FLAGS_web_port, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error("--renderer=web requested but this binary was built with WISH_ENABLE_WEB=OFF");
#endif
  }
  throw std::runtime_error("unknown --renderer value '" + FLAGS_renderer + "' (expected sdl3 or web)");
}

} // namespace

int main(int argc, char** argv) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  if (FLAGS_renderer == "web")
    std::cout << "[genie] open http://" << FLAGS_web_bind << ':' << FLAGS_web_port << " in a browser\n"
              << std::flush;

  demo_session game{make_renderer()};
  game.start();

  while (!game.should_quit()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  game.stop();
  return 0;
}
