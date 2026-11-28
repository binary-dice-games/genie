// MIT License © 2026 Binary Dice Games
/**
 * @file demo_client.cpp
 * @brief Implementation of the genie app's client half (demo_client.hpp).
 *
 * The demo scene: four textured quads in a 2x2 grid (one per demo.atlas
 * icon, with varied rotation/scale), plus a deferred-rendering showcase -- a
 * point light and three quads with distinct depths, one of them using the
 * demo_tint material shader -- edited in the docked EditorShell workspace.
 *
 * Like any wish client, this file links no engine code: every scene object,
 * component and material is created on the server with instantiate(),
 * configured with set()/call(), and linked by passing object ids
 * (proxy::dynamic::object_id()) to the scene graph's bison methods.
 */
#include "app/demo_client.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace bdg::genie::app {

namespace {

using bdg::bison::operator""_key;
using bdg::bison::operator""_rkey;
namespace bison = bdg::bison;

// ── Demo content ──────────────────────────────────────────────────────────

// Sandbox-relative path of the demo's baked texture atlas (assets/textures/
// demo.meta -> resources/textures/demo.{atlas,albedo.*.png,normal.*.png,
// depth.*.png,thumbnails/} via the "texture_atlas" toolchain); the demo
// materials (assets/materials/*.material) reference it as
// "textures/demo.atlas#<image name>".

// Sandbox-relative paths of the demo's baked fonts (Karla, Cousine).
constexpr const char* kDemoTextFont = "fonts/Karla.ttf";
constexpr const char* kDemoMonoFont = "fonts/Cousine.ttf";

// Sandbox-relative path of the demo material shader manifest
// (spec/03_assets/DESIGN.md's "Material shaders" section).
constexpr const char* kDemoShaderPath = "shaders/demo_tint.shader.json";

// Demo game scripts (assets/scripts/demo/*.py -> resources/scripts/demo/ via
// the "script" toolchain; spec/23_scripting/DESIGN.md). They run while the
// simulation runs: in the editor after Play, or right away with --game.
struct demo_script {
  const char* object;  // demo quad image name, or text object name
  const char* script;  // sandbox path
};
constexpr demo_script kDemoScripts[] = {
    {"Genie", "scripts/demo/spinner.py"},
    {"Bison", "scripts/demo/bobber.py"},
    {"BinaryDice", "scripts/demo/clicker.py"},
    {"ScriptStatus", "scripts/demo/status.py"},
};

const char* script_for(const char* object) {
  for (const auto& d : kDemoScripts)
    if (std::string_view{d.object} == object)
      return d.script;
  return nullptr;
}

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

// The deferred-rendering pair plus the shaded quad
// (spec/07_rendering/DESIGN.md's "Deferred pipeline" and "Material shaders"
// sections). Each references its own dedicated atlas image (copies of
// Bison/Genie/Wish's albedo, assets/textures/demo/): an atlas image's
// normal/depth channels are shared by every reference to that name, and this
// demo's one placeholder normal map only lights objects near the light --
// reusing the grid's image names would pull that lighting-specific normal data
// onto the grid icons too.
//
// Depths stay within roughly [0, 1]: the geometry shader writes pose depth
// plus a depth-texture offset straight to gl_FragDepth with no near/far
// normalization, and anything clamped to the 1.0 clear value is discarded
// by the depth test (spec/07_rendering/DESIGN.md's "Geometry pass" section).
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

// One object of a parallax demo layer (spec/24_camera_parallax/DESIGN.md):
// coordinates and size in that layer's own units.
struct parallax_quad {
  const char* name;
  const char* material;
  float x, y;
  float size;
  float depth;
};

// "Far": three big trees at camera distance 3 -- they move a third as much as
// the gameplay layer and look a third of their size. Deep in the depth range
// so the gameplay quads cover them.
constexpr parallax_quad kFarQuads[] = {
    {"FarTreeLeft", "Tree", -600.0f, -150.0f, 300.0f, 0.9f},
    {"FarTreeMid", "Tree", 0.0f, -150.0f, 300.0f, 0.9f},
    {"FarTreeRight", "Tree", 600.0f, -150.0f, 300.0f, 0.9f},
};

// "Near": two foreground props at camera distance 0.6 -- they move faster
// than the gameplay layer. Kept off the quads the lighting tests sample.
constexpr parallax_quad kNearQuads[] = {
    {"NearPropLeft", "BinaryDice", -200.0f, 100.0f, 60.0f, 0.05f},
    {"NearPropRight", "BinaryDice", 200.0f, 100.0f, 60.0f, 0.05f},
};

// "Hud": a screen-space logo that never moves with the camera.
constexpr parallax_quad kHudQuads[] = {
    {"HudLogo", "Genie", -300.0f, -140.0f, 48.0f, 0.01f},
};

// One demo Text object.
struct text_def {
  const char* name;
  const char* text;
  const char* font;
  float x;
  float y;
};

// Sandbox-relative path of a demo material's ".mat" file.
std::string material_path(const char* name) {
  return std::string("materials/") + name + ".mat";
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("genie: cannot read " + path.string());
  return std::string(
      (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bison::dynamic params_xy(float x, float y) {
  bison::dynamic p;
  p["x"_key] = x;
  p["y"_key] = y;
  return p;
}

} // namespace

// ── demo_client ───────────────────────────────────────────────────────────

size_t demo_client::object_count() {
  return std::size(kDemoQuads) + std::size(kOverlapQuads) + 1 + 1 + 3 // + the light, + the camera, + three texts
      + std::size(kFarQuads) + std::size(kNearQuads) + std::size(kHudQuads);
}

size_t demo_client::layer_count() {
  return 4;
}

void demo_client::on_session() {
  setup();
  // A stable marker that the demo is fully built, e.g. for the browser
  // build's smoke test (tests/wasm/test_wasm_smoke.py).
  std::cout << "[genie] demo scene ready" << std::endl;
  while (!should_quit_ || !should_quit_())
    std::this_thread::sleep_for(std::chrono::milliseconds{16});
}

void demo_client::setup() {
  upload_resources();
  load_shader();
  build_materials();
  build_scene();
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
  // Game scripts (assets/scripts/demo/*.py, baked by the "script" toolchain).
  for (const auto& d : kDemoScripts)
    upload_file(d.script, read_file(resources_dir_ / d.script)).get();
  // Fonts (assets/fonts/*.meta -> resources/fonts/*.ttf via the "font"
  // toolchain), referenced by the demo's Text objects.
  for (const char* font : {kDemoTextFont, kDemoMonoFont})
    upload_file(font, read_file(resources_dir_ / font)).get();
  // shader_asset resolves the manifest's relative paths against its own
  // directory, so both files land in shaders/ together.
  for (const char* name : {"demo_tint.frag.spv", "demo_tint.shader.json"})
    upload_file(
        std::string("shaders/") + name,
        read_file(resources_dir_ / "shaders" / name))
        .get();
}

// ── Server objects over RMI ───────────────────────────────────────────────

demo_client::remote_id demo_client::create(
    const char* klass,
    bison::dynamic params) {
  auto px =
      instantiate("genie"_key, bison::key_t{klass}, std::move(params)).get();
  bison::key_t id = px.object_id();
  scratch_.push_back(std::move(px));
  return id;
}

void demo_client::call(
    remote_id target,
    bison::key_t method,
    bison::dynamic params) {
  find_scratch(target).call(method, std::move(params)).get();
}

void demo_client::set(remote_id target, bison::dynamic fields) {
  find_scratch(target).set(std::move(fields)).get();
}

void demo_client::attach(
    remote_id owner,
    bison::key_t method,
    const char* name_param,
    bison::key_t name,
    const char* ref_param,
    remote_id ref) {
  bison::dynamic p;
  p[bison::key_t{name_param}] = name;
  p[bison::key_t{ref_param}] = ref; // an object id: the server resolves it
  call(owner, method, std::move(p));
}

bison::rmi::proxy::dynamic& demo_client::find_scratch(remote_id id) {
  for (auto& px : scratch_)
    if (px.object_id() == id)
      return px;
  throw std::logic_error("genie demo: unknown proxy");
}

void demo_client::release_scratch() {
  // Once linked into the scene graph (or registered with a manager), the
  // server-side objects are kept alive by their owners; drop them from the
  // session's RMI object table.
  for (auto& px : scratch_)
    px.destroy();
  scratch_.clear();
}

// ── Content ───────────────────────────────────────────────────────────────

void demo_client::load_shader() {
  // A material resolves its shader with find(), not load(), so the shader
  // is loaded before any material names it.
  auto assets = find_manager("asset_manager").get();
  bison::dynamic params;
  params["path"_key] = std::string{kDemoShaderPath};
  params["class"_key] = "ShaderAsset"_key;
  assets.call("load"_key, std::move(params)).get();
}

void demo_client::build_materials() {
  // Materials are baked from assets/materials/*.material (the "material"
  // toolchain) into resources/materials/*.mat like every other asset; the
  // Material components load them from the sandbox on first use.
  auto upload_material = [&](const char* name) {
    const auto rel = material_path(name);
    upload_file(rel, read_file(resources_dir_ / rel)).get();
  };
  for (const auto& q : kDemoQuads)
    upload_material(q.image_name);
  for (const auto& q : kOverlapQuads)
    upload_material(q.name);
}

demo_client::quad demo_client::make_quad(
    const char* name,
    float x,
    float y,
    float width,
    float height,
    const char* material) {
  bison::dynamic obj_params;
  obj_params["name"_key] = std::string{name};
  // Object's __construct hook gives it a stable "id", which the editor
  // selects objects by.
  quad q{create("Object", std::move(obj_params)), create("PoseComponent")};
  call(q.pose, "set_position"_key, params_xy(x, y));
  attach(
      q.obj,
      "set_component"_key,
      "class",
      "PoseComponent"_key,
      "component",
      q.pose);

  remote_id mesh = create("MeshComponent");
  bison::dynamic size;
  size["width"_key] = width;
  size["height"_key] = height;
  set(mesh, std::move(size));
  attach(
      q.obj,
      "set_component"_key,
      "class",
      "MeshComponent"_key,
      "component",
      mesh);

  remote_id matc = create("MaterialComponent");
  bison::dynamic mat;
  mat["name"_key] = material_path(material);
  call(matc, "set_material_name"_key, std::move(mat));
  attach(
      q.obj,
      "set_component"_key,
      "class",
      "MaterialComponent"_key,
      "component",
      matc);
  return q;
}

demo_client::remote_id demo_client::make_text(
    const char* name,
    const char* text_string,
    const char* font_name,
    float x,
    float y) {
  bison::dynamic obj_params;
  obj_params["name"_key] = std::string{name};
  remote_id obj = create("Object", std::move(obj_params));
  remote_id pose = create("PoseComponent");
  call(pose, "set_position"_key, params_xy(x, y));
  attach(obj, "set_component"_key, "class", "PoseComponent"_key, "component", pose);

  remote_id text = create("TextComponent");
  bison::dynamic fields;
  fields["text"_key] = std::string{text_string};
  fields["width"_key] = 480.0f;
  fields["height"_key] = 40.0f;
  fields["color"_key] = std::vector<float>{1.0f, 0.95f, 0.7f, 1.0f};
  set(text, std::move(fields));
  bison::dynamic font;
  font["name"_key] = std::string{font_name};
  call(text, "set_font_name"_key, std::move(font));
  attach(obj, "set_component"_key, "class", "TextComponent"_key, "component", text);
  return obj;
}

void demo_client::attach_script(remote_id obj, const char* script) {
  remote_id sc = create("ScriptComponent");
  bison::dynamic slot;
  slot["script"_key] = std::string{script};
  call(sc, "add_slot"_key, std::move(slot));
  attach(obj, "set_component"_key, "class", "ScriptComponent"_key, "component", sc);
}

void demo_client::build_scene() {
  remote_id lyr = create("Layer");

  int index = 0;
  for (const auto& q : kDemoQuads) {
    auto qd = make_quad(q.image_name, q.x, q.y, 120.0f, 120.0f, q.image_name);
    bison::dynamic rot;
    rot["radians"_key] = q.rotation;
    call(qd.pose, "set_rotation"_key, std::move(rot));
    call(qd.pose, "set_scale"_key, params_xy(q.scale_x, q.scale_y));
    if (const char* script = script_for(q.image_name))
      attach_script(qd.obj, script);
    attach(
        lyr,
        "add_object"_key,
        "name",
        bison::key_t{"obj" + std::to_string(index++)},
        "object",
        qd.obj);
  }

  for (const auto& q : kOverlapQuads) {
    auto qd = make_quad(q.name, q.x, -220.0f, q.width, q.height, q.name);
    bison::dynamic depth;
    depth["depth"_key] = q.depth;
    set(qd.pose, std::move(depth));
    attach(
        lyr, "add_object"_key, "name", bison::key_t{q.name}, "object", qd.obj);
  }

  // Two Text objects exercising font loading and rendering: a proportional
  // and a monospaced face, assigned through TextComponent's font slot.
  int text_index = 0;
  for (const auto& t : {text_def{"Title", "Genie: font rendering demo", kDemoTextFont, 0.0f, 210.0f},
           text_def{"Mono", "monospaced: 0123456789 {}[]", kDemoMonoFont, 0.0f, -300.0f},
           text_def{"ScriptStatus", "Scripts idle (press Play)", kDemoMonoFont, 0.0f, 260.0f}}) {
    remote_id text_obj = make_text(t.name, t.text, t.font, t.x, t.y);
    if (const char* script = script_for(t.name))
      attach_script(text_obj, script);
    attach(
        lyr,
        "add_object"_key,
        "name",
        bison::key_t{"text" + std::to_string(text_index++)},
        "object",
        text_obj);
  }

  // A flat surface's placeholder normal decodes to (0,0,1), facing the
  // larger-depth direction, so the light sits at a depth well beyond the
  // surfaces it lights for their dot product to be positive.
  bison::dynamic light_params;
  light_params["name"_key] = std::string{"Light"};
  remote_id light_obj = create("Object", std::move(light_params));
  remote_id light_pose = create("PoseComponent");
  call(light_pose, "set_position"_key, params_xy(0.0f, -220.0f));
  bison::dynamic light_depth;
  light_depth["depth"_key] = 150.0f;
  set(light_pose, std::move(light_depth));
  attach(
      light_obj,
      "set_component"_key,
      "class",
      "PoseComponent"_key,
      "component",
      light_pose);
  remote_id light = create("LightComponent");
  bison::dynamic light_fields;
  light_fields["color"_key] = std::vector<float>{1.0f, 0.85f, 0.6f};
  light_fields["intensity"_key] = 1.5f;
  light_fields["range"_key] = 300.0f;
  set(light, std::move(light_fields));
  attach(
      light_obj,
      "set_component"_key,
      "class",
      "LightComponent"_key,
      "component",
      light);
  attach(lyr, "add_object"_key, "name", "Light"_key, "object", light_obj);

  // The camera the Game view / GameShell renders through.
  bison::dynamic cam_params;
  cam_params["name"_key] = std::string{"Main Camera"};
  remote_id cam_obj = create("Object", std::move(cam_params));
  remote_id cam_pose = create("PoseComponent");
  attach(cam_obj, "set_component"_key, "class", "PoseComponent"_key, "component", cam_pose);
  remote_id cam = create("CameraComponent");
  attach(cam_obj, "set_component"_key, "class", "CameraComponent"_key, "component", cam);
  attach(lyr, "add_object"_key, "name", "MainCamera"_key, "object", cam_obj);

  remote_id sc = create("Scene");
  // "_rkey" registers "L" in bison's key-name registry, where the Hierarchy
  // window looks up layer names (key_t's hash is one-way). That registry is
  // per process: it works because the genie app's server shares this one.
  attach(sc, "add_layer"_key, "name", "L"_rkey, "layer", lyr);

  // Parallax layers (spec/24_camera_parallax/DESIGN.md): each holds a few
  // quads in its own coordinates; "order" sorts them around the gameplay
  // layer (order 0).
  auto add_parallax_layer = [&](bison::key_t name, int32_t order, float distance, bool screen_space,
                                const parallax_quad* quads, size_t count) {
    remote_id layer_id = create("Layer");
    bison::dynamic fields;
    fields["order"_key] = order;
    fields["camera_distance"_key] = distance;
    fields["screen_space"_key] = screen_space;
    set(layer_id, std::move(fields));
    for (size_t i = 0; i < count; ++i) {
      const parallax_quad& q = quads[i];
      auto qd = make_quad(q.name, q.x, q.y, q.size, q.size, q.material);
      bison::dynamic depth;
      depth["depth"_key] = q.depth;
      set(qd.pose, std::move(depth));
      attach(layer_id, "add_object"_key, "name", bison::key_t{q.name}, "object", qd.obj);
    }
    attach(sc, "add_layer"_key, "name", name, "layer", layer_id);
  };
  add_parallax_layer("Far"_rkey, -1, 3.0f, false, kFarQuads, std::size(kFarQuads));
  add_parallax_layer("Near"_rkey, 1, 0.6f, false, kNearQuads, std::size(kNearQuads));
  add_parallax_layer("Hud"_rkey, 2, 1.0f, true, kHudQuads, std::size(kHudQuads));

  auto scenes = find_manager("scene_manager").get();
  bison::dynamic params;
  params["name"_key] = bison::key_t{kSceneName};
  params["scene"_key] = sc;
  scenes.call("add"_key, std::move(params)).get();

  release_scratch();
}

void demo_client::build_ui() {
  // One EditorShell builds the whole docked editor workspace server-side
  // (menu bar, toolbar, Scene view, Hierarchy/Inspector/Assets/Navigation
  // panels, default dock layout -- spec/21_editor_ux/DESIGN.md section 3);
  // the client only names the scene it edits.
  auto shell = instantiate("genie"_key, game_mode_ ? "GameShell"_key : "EditorShell"_key).get();
  bison::dynamic params;
  params["scene"_key] = std::string{kSceneName};
  shell.set(std::move(params)).get();
  proxies_.push_back(std::move(shell));
}

} // namespace bdg::genie::app
