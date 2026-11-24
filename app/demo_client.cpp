// MIT License © 2026 Binary Dice Games
/**
 * @file demo_client.cpp
 * @brief Implementation of the genie app's client half (demo_client.hpp).
 *
 * The demo scene: four textured quads in a 2x2 grid (one per demo.atlas
 * icon, with varied rotation/scale), plus a deferred-rendering showcase -- a
 * point light and three quads with distinct depths, one of them using the
 * demo_tint material shader -- shown in a Window containing a Viewport.
 */
#include "app/demo_client.hpp"

#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

namespace bdg::genie::app {

namespace {

using bdg::bison::operator""_key;
using bdg::bison::operator""_rkey;
namespace bison = bdg::bison;

// ── Demo content ──────────────────────────────────────────────────────────

// Sandbox-relative path of the demo's baked texture atlas (assets/textures/
// demo.meta -> resources/textures/demo.{atlas,albedo.*.png,normal.*.png,
// depth.*.png,thumbnails/} via the "texture_atlas" toolchain). Every demo
// material's "image" is "<kDemoAtlasPath>#<image name>".
constexpr const char* kDemoAtlasPath = "textures/demo.atlas";

// Sandbox-relative path of the demo material shader manifest (DESIGN.md §16).
constexpr const char* kDemoShaderPath = "shaders/demo_tint.shader.json";

// Sandbox-relative path the serialized demo scene is uploaded to.
constexpr const char* kDemoScenePath = "demo_scene.bin";

// One entry in the demo's 2x2 grid of textured quads -- varied rotation/
// scale on a couple of them proves those aren't just always identity.
struct demo_quad {
  const char* image_name; // logical image name inside demo.atlas
  float x, y; // world-space position
  float rotation; // radians
  float scale_x, scale_y;
};

constexpr demo_quad kDemoQuads[] = {
    {"Genie", -80.0f, -80.0f, 0.0f, 1.0f, 1.0f},
    {"Bison", 80.0f, -80.0f, 0.3f, 1.0f, 1.0f},
    {"Wish", -80.0f, 80.0f, 0.0f, 1.3f, 0.8f},
    {"BinaryDice", 80.0f, 80.0f, -0.2f, 1.0f, 1.0f},
};

// The deferred-rendering pair plus the shaded quad (DESIGN.md §12/§16).
// Each references its own dedicated atlas image (copies of Bison/Genie/
// Wish's albedo, assets/textures/demo/): an atlas image's normal/depth
// channels are shared by every reference to that name, and this demo's one
// placeholder normal map only lights objects near the light -- reusing the
// grid's image names would pull that lighting-specific normal data onto the
// grid icons too.
//
// Depths stay within roughly [0, 1]: the geometry shader writes pose depth
// plus a depth-texture offset straight to gl_FragDepth with no near/far
// normalization, and anything clamped to the 1.0 clear value is discarded
// by the depth test (DESIGN.md §12).
struct overlap_quad {
  const char* name; // object name and atlas image name
  float depth;
  float width, height;
  float x;
  const char* shader; // "" for the built-in geometry shader
};

constexpr overlap_quad kOverlapQuads[] = {
    // Wider, further back.
    {"Tree", 0.6f, 140.0f, 140.0f, 0.0f, ""},
    // Narrower, in front of Tree: the depth test (not draw order) puts it
    // there.
    {"Character", 0.2f, 70.0f, 70.0f, 0.0f, ""},
    // Off to the side, tinted toward magenta by demo_tint's fragment shader.
    {"Shaded", 0.4f, 90.0f, 90.0f, 110.0f, kDemoShaderPath},
};

std::string material_path(const char* name) {
  return std::string("materials/") + name + ".mat";
}

// A `.mat` file (material_asset::load_contents()).
std::string material_json(const char* image_name, const char* shader) {
  std::ostringstream out;
  out << "{\"image\": \"" << kDemoAtlasPath << '#' << image_name
      << "\", \"color\": [1.0, 1.0, 1.0, 1.0]";
  if (*shader != '\0')
    out << ", \"shader_name\": \"" << shader << '"';
  out << '}';
  return out.str();
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("genie: cannot read " + path.string());
  return std::string(
      (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bison::dynamic_ptr as_dynamic(const std::shared_ptr<bison::dynamic>& p) {
  return bison::dynamic_ptr{p};
}

template <typename T>
std::shared_ptr<T> make_component(const char* klass) {
  return bison::dynamic::instantiate<T>("genie"_key, bison::key_t{klass});
}

// An object with a pose, a quad mesh and a material. object::create() (not
// a raw instantiate<object>()) gives it a real, stable "id" -- without one
// the editor can't select it (src/editor/DESIGN.md).
struct quad {
  std::shared_ptr<object> obj;
  std::shared_ptr<pose_component> pose;
};

quad make_quad(
    const char* name,
    float x,
    float y,
    float width,
    float height,
    const char* material) {
  quad q{object::create(name), make_component<pose_component>("PoseComponent")};
  q.pose->set_position(x, y);
  q.obj->set_component("PoseComponent"_key, as_dynamic(q.pose));

  auto mesh = make_component<mesh_component>("MeshComponent");
  (*mesh)["width"_key] = width;
  (*mesh)["height"_key] = height;
  q.obj->set_component("MeshComponent"_key, as_dynamic(mesh));

  auto matc = make_component<material_component>("MaterialComponent");
  matc->set_material_name(material_path(material));
  q.obj->set_component("MaterialComponent"_key, as_dynamic(matc));
  return q;
}

// Builds the demo scene as plain bison data. It is never shown from this
// process: the client serializes it and uploads it, and the server loads it.
scene_ptr build_demo_scene() {
  auto lyr = bison::dynamic::instantiate<layer>("genie"_key, "Layer"_key);

  int index = 0;
  for (const auto& q : kDemoQuads) {
    auto qd = make_quad(q.image_name, q.x, q.y, 120.0f, 120.0f, q.image_name);
    (*qd.pose)["rotation"_key] = q.rotation;
    qd.pose->set_scale(q.scale_x, q.scale_y);
    lyr->add_object(
        bison::key_t{"obj" + std::to_string(index++)}, as_dynamic(qd.obj));
  }

  for (const auto& q : kOverlapQuads) {
    auto qd = make_quad(q.name, q.x, -220.0f, q.width, q.height, q.name);
    (*qd.pose)["depth"_key] = q.depth;
    lyr->add_object(bison::key_t{q.name}, as_dynamic(qd.obj));
  }

  // A flat surface's placeholder normal decodes to (0,0,1), facing the
  // larger-depth direction, so the light sits at a depth well beyond the
  // surfaces it lights for their dot product to be positive.
  auto light_obj = object::create("Light");
  auto light_pose = make_component<pose_component>("PoseComponent");
  light_pose->set_position(0.0f, -220.0f);
  (*light_pose)["depth"_key] = 150.0f;
  light_obj->set_component("PoseComponent"_key, as_dynamic(light_pose));
  auto light = make_component<light_component>("LightComponent");
  color3_field_view light_color{(*light)["color"_key]};
  light_color = color3{1.0f, 0.85f, 0.6f};
  (*light)["intensity"_key] = 1.5f;
  (*light)["range"_key] = 300.0f;
  light_obj->set_component("LightComponent"_key, as_dynamic(light));
  lyr->add_object("Light"_key, as_dynamic(light_obj));

  auto sc = bison::dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  // "_rkey" (not "_key") registers "L" in bison's key-name registry so the
  // Hierarchy window can display it (key_t's hash is one-way).
  sc->add_layer("L"_rkey, as_dynamic(lyr));
  return sc;
}

// ── UI templates ──────────────────────────────────────────────────────────

// A full-viewport docking host, so every other top-level Window can be
// docked onto it. ImGui docking keys off each Window's own id, not off the
// UI tree, so the windows don't need to be its children. "passthru" keeps
// the empty central node click-through.
constexpr const char* kDockTemplate = R"({
  "type": "DockSpaceViewport",
  "id": "genie_dockspace",
  "passthru": true
})";

// The Viewport window, placed so the Transform Tools window (pos 20,20,
// ~70 tall) sits right above it. No "flags": genie's renderers set
// io.ConfigWindowsMoveFromTitleBarOnly, so a click-drag inside the Viewport
// (camera pan, gizmo, click-to-select) never moves the window.
constexpr const char* kDemoWindowTemplate = R"({
  "type": "Window",
  "title": "genie -- textured quads demo",
  "width": 840,
  "height": 680,
  "pos_x": 20,
  "pos_y": 110,
  "closable": true,
  "children": {
    "view": { "type": "Viewport", "scene": "Demo", "width": 800, "height": 600 }
  }
})";

} // namespace

// ── demo_client ───────────────────────────────────────────────────────────

size_t demo_client::object_count() {
  return std::size(kDemoQuads) + std::size(kOverlapQuads) + 1; // + the light
}

void demo_client::on_session() {
  setup();
  while (!should_quit_ || !should_quit_())
    std::this_thread::sleep_for(std::chrono::milliseconds{16});
}

void demo_client::setup() {
  // The scene is authored locally with genie's scene classes, so they must
  // be registered in this process (idempotent; the server registers them
  // too when both halves share a process).
  register_engine_classes();
  upload_resources();
  upload_materials();
  upload_scene();
  load_content();
  build_ui();
}

void demo_client::upload_resources() {
  // Every "demo*" entry under textures/ (manifest, channel pages,
  // thumbnails/), so this keeps working if the atlas grows a second page.
  const auto textures = resources_dir_ / "textures";
  for (const auto& entry : std::filesystem::directory_iterator(textures)) {
    if (entry.path().filename().string().rfind("demo", 0) != 0)
      continue;
    auto upload_one = [&](const std::filesystem::path& file) {
      auto rel =
          std::filesystem::relative(file, resources_dir_).generic_string();
      upload_file(rel, read_file(file)).get();
    };
    if (entry.is_directory()) {
      for (const auto& sub :
           std::filesystem::recursive_directory_iterator(entry.path()))
        if (sub.is_regular_file())
          upload_one(sub.path());
    } else if (entry.is_regular_file()) {
      upload_one(entry.path());
    }
  }
  // shader_asset resolves the manifest's relative paths against its own
  // directory, so both files land in shaders/ together.
  for (const char* name : {"demo_tint.frag.spv", "demo_tint.shader.json"})
    upload_file(
        std::string("shaders/") + name,
        read_file(resources_dir_ / "shaders" / name))
        .get();
}

void demo_client::upload_materials() {
  for (const auto& q : kDemoQuads)
    upload_file(material_path(q.image_name), material_json(q.image_name, ""))
        .get();
  for (const auto& q : kOverlapQuads)
    upload_file(material_path(q.name), material_json(q.name, q.shader)).get();
}

void demo_client::upload_scene() {
  // scene::save() writes into a directory; use a private scratch one, then
  // upload the bytes.
  std::random_device rd;
  auto scratch = std::filesystem::temp_directory_path() /
      ("genie_demo_" + std::to_string(rd()));
  std::filesystem::create_directories(scratch);
  try {
    build_demo_scene()->save(kDemoScenePath, scratch);
    upload_file(kDemoScenePath, read_file(scratch / kDemoScenePath)).get();
  } catch (...) {
    std::filesystem::remove_all(scratch);
    throw;
  }
  std::filesystem::remove_all(scratch);
}

void demo_client::load_content() {
  auto assets = find_manager("asset_manager").get();
  auto load_asset = [&](const std::string& path, const char* klass) {
    bison::dynamic params;
    params["path"_key] = path;
    params["class"_key] = bison::key_t{klass};
    assets.call("load"_key, std::move(params)).get();
  };
  // Materials resolve their shader with find(), not load(), so the shader
  // is loaded first; scenes resolve their materials the same way.
  load_asset(kDemoShaderPath, "ShaderAsset");
  for (const auto& q : kDemoQuads)
    load_asset(material_path(q.image_name), "MaterialAsset");
  for (const auto& q : kOverlapQuads)
    load_asset(material_path(q.name), "MaterialAsset");

  auto scenes = find_manager("scene_manager").get();
  bison::dynamic params;
  params["path"_key] = std::string{kDemoScenePath};
  params["name"_key] = bison::key_t{kSceneName};
  scenes.call("load"_key, std::move(params)).get();
}

void demo_client::build_ui() {
  register_template_from_json("GenieDockSpace"_key, kDockTemplate).get();
  register_template_from_json("GenieDemoWindow"_key, kDemoWindowTemplate).get();
  templates_.push_back(instantiate_template("GenieDockSpace"_key).get());
  templates_.push_back(instantiate_template("GenieDemoWindow"_key).get());

  auto open_window = [&](const char* klass, bool with_scene) {
    auto win = instantiate("genie"_key, bison::key_t{klass}).get();
    if (with_scene) {
      bison::dynamic params;
      params["scene"_key] = std::string{kSceneName};
      win.set(std::move(params)).get();
    }
    proxies_.push_back(std::move(win));
  };
  // The Inspector, Transform Tools and Assets windows need no fields: they
  // follow editor_manager's selection/tool state and the session sandbox.
  open_window("HierarchyWindow", true);
  open_window("InspectorWindow", false);
  open_window("TransformToolbar", false);
  open_window("AssetWindow", false);
  open_window("NavMeshEditorWindow", true);
}

} // namespace bdg::genie::app
