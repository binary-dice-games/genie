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
#include "src/assets/shader_asset.hpp"
#include "src/config/config.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/sdl3_gpu_renderer.hpp"
#include "src/render/web_deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/standalone/genie_standalone.hpp"

#include <ui/ui_importer.hpp>
#include <ui/ui_root.hpp>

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
// Global read-only runtime config (src/config/config.hpp): --width/--height
// above stay the effective defaults when this file doesn't set "video.width"/
// "video.height" (or doesn't exist at all, the common case).
DEFINE_string(config, "./genie.json", "Path to a JSON file of global runtime config parameters (e.g. { \"video\": { \"width\": 1920, \"height\": 1080 } })");
// sdl3_gpu/web_deferred/sdl3_gl are genie's own renderers (DESIGN.md §1) --
// wish's forward-only sdl3/web renderers are no longer offered here
// (MIGRATION_PLAN.md step 2): genie targets its own deferred-rendering
// backends exclusively. sdl3_gl is a desktop-OpenGL alternative to sdl3_gpu
// for environments with no working Vulkan driver (e.g. WSL without a
// passthrough driver) but a working OpenGL stack.
DEFINE_string(renderer, "sdl3_gpu", "Rendering backend: sdl3_gpu, sdl3_gl, or web_deferred (genie's own)");
// Deliberately separate flags from any future RMI transport port/address --
// this is the web renderer's own HTTP/WebSocket endpoint (see wish's
// src/web/DESIGN.md), an unrelated concept.
DEFINE_int32(web_port, 8080, "HTTP/WebSocket port for --renderer web_deferred");
DEFINE_string(web_bind, "127.0.0.1", "Bind address for --renderer web_deferred (localhost-only by default)");

namespace {

using bdg::bison::operator""_key;
using bdg::bison::operator""_rkey;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;

// One entry in the demo's 2x2 grid of textured quads -- varied rotation/
// scale on a couple of them proves those aren't just always identity.
struct demo_quad {
  const char* image_name; // logical image name inside demo.atlas (see kDemoAtlasPath)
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

// Resource-relative path of the demo's baked texture atlas (assets/textures/
// demo.meta -> resources/textures/demo.{atlas,albedo.*.png,normal.*.png,
// depth.*.png,thumbnails/} via the "texture_atlas" build-time toolchain,
// DESIGN.md's rendering-pipeline-optimization section) -- every demo
// material's "image" field is "<kDemoAtlasPath>#<image name>".
constexpr const char* kDemoAtlasPath = "textures/demo.atlas";

// asset_manager only ever resolves paths relative to the session's sandboxed
// resource_dir (src/assets/asset_manager.cpp's resolve_or_throw() always
// passes allow_absolute=false, regardless of the session's
// allow_absolute_paths setting) -- so the demo's baked atlas files must
// actually live under resource_dir. Copies them in fresh every run
// (resource_dir is a new temp directory per session). Copies every
// "demo.*" file/directory under GENIE_RESOURCES_DIR/textures/ (the manifest,
// each channel's page(s), and the thumbnails/ directory) rather than
// hardcoding page count/channel names, so this keeps working unchanged if
// the demo atlas ever grows enough source images to need a second page.
void install_demo_textures(const std::filesystem::path& resource_dir) {
  auto src_dir = std::filesystem::path(GENIE_RESOURCES_DIR) / "textures";
  auto dest_dir = resource_dir / "textures";
  std::filesystem::create_directories(dest_dir);
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(src_dir, ec)) {
    const std::string filename = entry.path().filename().string();
    if (filename.rfind("demo", 0) != 0)
      continue; // Not one of this demo's own baked atlas files.
    std::error_code copy_ec;
    std::filesystem::copy(
        entry.path(),
        dest_dir / filename,
        std::filesystem::copy_options::overwrite_existing | std::filesystem::copy_options::recursive,
        copy_ec);
    if (copy_ec)
      std::cerr << "[genie] warning: failed to install demo texture " << entry.path() << ": " << copy_ec.message()
                << "\n";
  }
  if (ec)
    std::cerr << "[genie] warning: failed to scan " << src_dir << ": " << ec.message() << "\n";
}

// Installs the demo material shader (DESIGN.md §16) into resource_dir the
// same way install_demo_textures() installs its own resources -- a manifest
// plus its pre-compiled fragment_spv sibling, both under resource_dir/shaders/
// (shader_asset::load_contents() resolves the manifest's own relative paths
// against its containing directory, so both files must land in the same
// destination directory together).
void install_demo_shaders(const std::filesystem::path& resource_dir) {
  auto dest_dir = resource_dir / "shaders";
  std::filesystem::create_directories(dest_dir);
  auto copy_one = [&](const char* filename) {
    std::filesystem::path src = std::filesystem::path(GENIE_RESOURCES_DIR) / "shaders" / filename;
    std::error_code ec;
    std::filesystem::copy_file(
        src, dest_dir / filename, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
      std::cerr << "[genie] warning: failed to install demo shader " << src << ": " << ec.message() << "\n";
  };
  copy_one("demo_tint.frag.spv");
  copy_one("demo_tint.shader.json");
}

// Adds the deferred-rendering demo pair to `lyr` (DESIGN.md §12): a point
// light, plus two overlapping quads at the same XY footprint but distinct
// pose_component depths ("Tree", further/behind; "Character", closer/in
// front), each referencing a demo.atlas image that was packed with its own
// normal/depth channels (see assets/textures/demo/). Only meaningful under
// --renderer sdl3_gpu with the Viewport's render_mode set to Deferred (see
// make_renderer()/main()) -- under forward rendering, the normal/depth
// channels are simply never read, and the two quads just draw back-to-front
// by scene traversal order like any other forward quad, which is a harmless
// (if less interesting) fallback rather than a broken one.
void build_deferred_demo_pair(genie::context& gs, genie::layer& lyr) {
  auto make_overlap_quad = [&](const char* name, const char* image_name, float depth, float width, float height,
                                float position_x = 0.0f, const char* shader_path = "") {
    std::string mat_path = std::string("materials/") + name + ".mat";

    auto mat =
        std::dynamic_pointer_cast<genie::material_asset>(gs.asset_manager->load(mat_path, "MaterialAsset"_key));
    // Every demo image in demo.atlas was packed with normal/depth channels
    // (see assets/textures/demo/), so referencing it by name alone pulls in
    // all three -- no separate normal_texture/depth_texture wiring needed
    // now that a material's fixed albedo/normal/depth textures are always
    // one atlas image reference (DESIGN.md's rendering-pipeline-optimization
    // section).
    mat->set_image(std::string(kDemoAtlasPath) + "#" + image_name, *gs.asset_manager);
    // DESIGN.md §16: a material shader customizes only the deferred geometry
    // pass's fragment stage; harmless (silently ignored) under any other
    // --renderer, exactly like normal_texture/depth_texture above.
    //
    // material_asset::resolved_shader() resolves by find(), not load() (it
    // mirrors material_component::resolved_material()'s contract: the
    // referenced asset is expected to already be known via a prior load()
    // elsewhere, e.g. a drag-and-drop assignment in the editor) -- so the
    // shader must be load()-ed here first, or set_shader_name() below would
    // silently find nothing and this material would render through the
    // built-in fixed shader instead.
    if (*shader_path != '\0') {
      gs.asset_manager->load(shader_path, "ShaderAsset"_key);
      mat->set_shader_name(shader_path, *gs.asset_manager);
    }

    // object::create(), not raw instantiate<object>() -- see build_demo_scene()'s
    // identical comment on why an object needs a real "id" to ever be
    // resolvable by the editor (select, click-to-select, etc.).
    auto obj = genie::object::create(name);

    auto pose = bison::dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(position_x, -220.0f);
    (*pose)["depth"_key] = depth;
    obj->set_component("PoseComponent"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(pose)});

    auto mesh = bison::dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = width;
    (*mesh)["height"_key] = height;
    obj->set_component("MeshComponent"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(mesh)});

    auto matc = bison::dynamic::instantiate<genie::material_component>("genie"_key, "MaterialComponent"_key);
    matc->set_material_name(mat_path);
    obj->set_component("MaterialComponent"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(matc)});

    lyr.add_object(bison::key_t{name}, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(obj)});
  };

  // "Tree": wider, further back (larger depth). "Character": narrower,
  // closer to the camera (smaller depth), overlapping the tree's XY footprint
  // -- the depth test (not draw order) is what makes it render in front.
  //
  // Depth values here are deliberately small fractions, not arbitrary world
  // units: the geometry shader writes final_depth (pose depth + a
  // depth_texture-sampled offset, itself already in [0,1] since it comes
  // straight from an 8-bit texture channel) directly to gl_FragDepth with no
  // near/far normalization step, and SDL_GPU's Vulkan backend clamps an
  // out-of-[0,1] depth output before the depth test runs -- a value that
  // clamps to 1.0 (the depth-stencil target's clear value) fails a strict
  // "less than" test against that same 1.0 and is silently discarded. A real
  // normalization step (world depth -> [0,1] via a configured near/far
  // range) is future work (DESIGN.md §12); for now, every pose_component
  // depth feeding the deferred pipeline must stay within roughly [0, 1]
  // minus the depth_texture's own maximum offset.
  // Note: Tree/Character/Shaded reference their own dedicated atlas images
  // (Tree/Character/Shaded -- copies of Bison/Genie/Wish's albedo content,
  // assets/textures/demo/), not the grid's own "Bison"/"Genie"/"Wish"
  // entries: an atlas image's normal/depth channels are baked once and
  // shared by every reference to that name (this material system's whole
  // point), and this demo's one placeholder normal map (character_normal.
  // png's content) only produces a lit result for objects near the light's
  // own position/angle -- reusing the grid's image names here would silently
  // pull that same lighting-specific normal data onto the flat grid icons
  // too, which sit at very different world positions and would render
  // unlit (black) for whichever ones face away from the light.
  make_overlap_quad("Tree", "Tree", /*depth=*/0.6f, /*width=*/140.0f, /*height=*/140.0f);
  make_overlap_quad("Character", "Character", /*depth=*/0.2f, /*width=*/70.0f, /*height=*/70.0f);
  // "Shaded": off to the side (no XY overlap with Tree/Character, so it
  // doesn't interfere with their depth-test demo), using demo_tint's custom
  // fragment shader (installed by install_demo_shaders()) -- a real,
  // manually-verifiable proof that a material's assigned shader actually
  // drives the geometry pass's rendered output (DESIGN.md §16), not just
  // that it compiles: this quad renders visibly tinted toward magenta,
  // every other quad in the scene doesn't.
  make_overlap_quad("Shaded", "Shaded", /*depth=*/0.4f, /*width=*/90.0f, /*height=*/90.0f, /*position_x=*/110.0f,
      "shaders/demo_tint.shader.json");

  auto light_obj = genie::object::create("Light");
  auto light_pose = bison::dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  light_pose->set_position(0.0f, -220.0f);
  // A flat (no normal_texture) surface's placeholder normal decodes to
  // (0,0,1) -- given final_depth's "smaller = closer to camera" convention
  // (DESIGN.md §12), that normal faces the *larger*-depth direction, so a
  // light needs a depth clearly larger than the surfaces it illuminates
  // (here, 0-5) for their dot product to be positive instead of ~0/negative.
  (*light_pose)["depth"_key] = 150.0f;
  light_obj->set_component(
      "PoseComponent"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(light_pose)});
  auto light = bison::dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  genie::color3_field_view light_color((*light)["color"_key]);
  light_color = genie::color3{1.0f, 0.85f, 0.6f};
  (*light)["intensity"_key] = 1.5f;
  (*light)["range"_key] = 300.0f;
  light_obj->set_component("LightComponent"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(light)});
  lyr.add_object("Light"_key, bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(light_obj)});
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
    std::string mat_path = std::string("materials/") + q.image_name + ".mat";

    auto mat = std::dynamic_pointer_cast<genie::material_asset>(
        gs.asset_manager->load(mat_path, "MaterialAsset"_key));
    mat->set_image(std::string(kDemoAtlasPath) + "#" + q.image_name, *gs.asset_manager);
    genie::color4_field_view mat_color((*mat)["color"_key]);
    mat_color = genie::color4{1.0f, 1.0f, 1.0f, 1.0f};

    // object::create() (not a raw dynamic::instantiate<object>()) so the
    // demo objects get a real, stable "id" -- scene::reindex_objects()
    // skips id 0 entirely (its "unassigned" sentinel), so an object built
    // without going through create() is permanently unresolvable via
    // resolve_object()/find_object() (by the editor's click-to-select, the
    // Hierarchy window's own row selection, or anything else addressing it
    // by object_ref) even though it renders and reports a real (empty)
    // "id" field. See src/editor/DESIGN.md.
    auto obj = genie::object::create(q.image_name);

    auto pose = bison::dynamic::instantiate<genie::pose_component>(
        "genie"_key, "PoseComponent"_key);
    pose->set_position(q.x, q.y);
    (*pose)["rotation"_key] = q.rotation;
    pose->set_scale(q.scale_x, q.scale_y);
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

  build_deferred_demo_pair(gs, *lyr);

  auto sc = bison::dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer(
      // "_rkey" (not "_key") registers "L" in bison's key-name registry, so
      // the hierarchy window can display it (key_t's hash is one-way and
      // otherwise unrecoverable) -- see hierarchy_window.cpp's
      // build_display_dict() usage.
      "L"_rkey,
      bison::dynamic_ptr{std::static_pointer_cast<bison::dynamic>(lyr)});

  sc->save("demo_scene.bin", gs.resource_dir);
  gs.scene_manager->load("demo_scene.bin", "Demo"_key);
}

// Registers a full-viewport DockSpaceViewport (wish's own docking host
// element, src/ui/ui_elements/docking.cpp) as its own top-level object, so
// every other top-level Window this app creates -- the demo viewport window
// below, plus HierarchyWindow/InspectorWindow/TransformToolbar/AssetWindow/
// NavMeshEditorWindow (main(), further down) -- can be dragged onto it and
// docked. ImGui's docking system keys off each Window's own ImGui ID and a
// DockSpace node existing somewhere in the frame, not off any parent/child
// relationship in wish's UI tree (see src/editor/DESIGN.md §8), so this
// dockspace doesn't need those windows nested as its children the way
// wish's own examples/demo/main.cpp nests them -- it only needs to exist,
// once, for the app to have a docking target at all. "passthru": true keeps
// the central node's own background unrendered and click-through, so any
// area nothing is currently docked into doesn't occlude/block whatever is
// visually behind it.
void build_dock_container(wish::context& s) {
  static constexpr const char* kDockDesc = R"({
    "type": "DockSpaceViewport",
    "id": "genie_dockspace",
    "passthru": true
  })";

  auto tree = wish::import_json(kDockDesc);
  auto root = tree[""];

  const bison::key_t dock_key{"__genie_dockspace"};
  s.top_level_objects[dock_key] = root;
  if (auto* root_iface = dynamic_cast<wish::ui_root*>(root.get()))
    s.top_level_handlers[dock_key] = root_iface;
}

// Builds a Window containing a Viewport showing the "Demo" scene and
// registers it as a top-level renderable object -- the same thing
// wish::ui_template::instantiate_prototype() does for a template's cloned
// root (src/ui/ui_template.cpp), simplified here since this demo needs
// neither RMI ids nor remote-destroy cleanup for its one fixed window.
void build_demo_window(wish::context& s) {
  // pos_x/pos_y placed so the TransformToolbar window (transform_toolbar.cpp's
  // kToolbarLayout, pos 20,20, ~70 tall) sits directly above this window's
  // top edge, reading as "a toolbar at the top of the viewport" even though
  // it is its own top-level Window (see src/editor/DESIGN.md).
  //
  // No "flags" override here: a click-drag inside the Viewport -- an ImGui
  // item with no id (ImageWithBg(..., 0), see genie_ui_renderer.cpp) --
  // would otherwise fall through to ImGui's own default "click on an
  // id-less item drags the window" behavior, dragging this entire Window
  // instead of (or on top of) whatever the click was actually for: camera
  // pan, a gizmo drag, or click-to-select (src/editor/DESIGN.md §5). This
  // used to be worked around with "flags": 4 (NoMove), which also made the
  // window impossible to move by its title bar. The three genie renderers
  // (sdl3_gpu_renderer.cpp/sdl3_gl_renderer.cpp/web_deferred_renderer.cpp)
  // instead set `io.ConfigWindowsMoveFromTitleBarOnly = true` at setup, so
  // only a title-bar drag moves any window in genie -- a body click-drag
  // (the Viewport's own content) never does, without disabling move
  // entirely. Border-hover resize is unaffected either way, so this window
  // (title bar drag to move, edge drag to resize) behaves exactly like
  // every other editor window.
  static constexpr const char* kWindowDesc = R"({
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

  // Deferred rendering (DESIGN.md §12/§12.10) is now Viewport's default
  // "render_mode" (both remaining --renderer backends implement
  // deferred_capable_renderer, MIGRATION_PLAN.md step 2), so no override is
  // needed here.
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
    install_demo_shaders(gs.resource_dir);
    build_demo_scene(gs);
    build_dock_container(gs);
    build_demo_window(gs);
  }
};

// Selects the concrete renderer backend named by --renderer: throws if the
// requested backend wasn't compiled into this binary or the value is
// unrecognized. All three backends share the same render_fn_map construction
// parameter, so the Viewport hookup itself is identical across them.
// Per MIGRATION_PLAN.md step 2, only genie's own sdl3_gpu/sdl3_gl/web_deferred
// (deferred-rendering) backends are offered -- wish's forward-only sdl3/web
// renderers are no longer a supported runtime option.
std::unique_ptr<wish::renderer> make_renderer() {
  wish::render_fn_map render_fns{
      {"Viewport"_key.id, genie::render_viewport}, {"CurveEditor"_key.id, genie::render_curve_editor}};

  if (FLAGS_renderer == "sdl3_gpu") {
#ifdef GENIE_SDL3_GPU_ENABLED
    return std::make_unique<genie::sdl3_gpu_renderer>(
        FLAGS_title.c_str(), FLAGS_width, FLAGS_height, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=sdl3_gpu requested but this binary was built with GENIE_ENABLE_SDL3_GPU=OFF");
#endif
  }
  if (FLAGS_renderer == "web_deferred") {
#ifdef GENIE_WEB_DEFERRED_ENABLED
    return std::make_unique<genie::web_deferred_renderer>(FLAGS_web_bind, FLAGS_web_port, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=web_deferred requested but this binary was built with GENIE_ENABLE_WEB_DEFERRED=OFF");
#endif
  }
  if (FLAGS_renderer == "sdl3_gl") {
#ifdef GENIE_SDL3_GL_ENABLED
    return std::make_unique<genie::sdl3_gl_renderer>(
        FLAGS_title.c_str(), FLAGS_width, FLAGS_height, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=sdl3_gl requested but this binary was built with GENIE_ENABLE_SDL3_GL=OFF");
#endif
  }
  throw std::runtime_error(
      "unknown --renderer value '" + FLAGS_renderer + "' (expected sdl3_gpu, sdl3_gl, or web_deferred)");
}

} // namespace

int main(int argc, char** argv) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  // Loaded before any other thread starts (see config.hpp's threading
  // contract). A "video.width"/"video.height" config value overrides
  // --width/--height's own default, but an explicit --width/--height on the
  // command line still wins over both (gflags has already parsed argv by
  // this point, so is_default tells the two cases apart).
  genie::config::load(FLAGS_config);
  if (gflags::GetCommandLineFlagInfoOrDie("width").is_default)
    FLAGS_width = genie::config::get_as<int32_t>("video.width", FLAGS_width);
  if (gflags::GetCommandLineFlagInfoOrDie("height").is_default)
    FLAGS_height = genie::config::get_as<int32_t>("video.height", FLAGS_height);

  if (FLAGS_renderer == "web" || FLAGS_renderer == "web_deferred")
    std::cout << "[genie] open http://" << FLAGS_web_bind << ':' << FLAGS_web_port << " in a browser\n"
              << std::flush;

  demo_session game{make_renderer()};
  game.start();

  // Instantiate the editor's hierarchy window as a second top-level window,
  // pointed at the demo scene the Window/Viewport above already renders --
  // genie::standalone::instantiate() is the same "client role" entry point
  // wish's own standalone apps use to build UI after start() (there is no
  // separate RMI transport to go through in standalone mode). The proxy
  // must be kept alive for the window to stay open -- see the "premature
  // destroy" gotcha in wish's own CLAUDE.md.
  auto hierarchy = game.instantiate("genie"_key, "HierarchyWindow"_key).get();
  {
    bison::dynamic params;
    params["scene"_key] = std::string{"Demo"};
    hierarchy.set(std::move(params)).get();
  }

  // The inspector window has no client-visible fields to set -- it reads
  // whatever hierarchy_window's editor_manager::select() last selected
  // directly from genie::context (see src/editor/DESIGN.md). Positioned
  // (in inspector_window.cpp's own layout) below the hierarchy window so
  // the two don't default to overlapping screen positions.
  auto inspector = game.instantiate("genie"_key, "InspectorWindow"_key).get();

  // The transform toolbar (iteration 3, src/editor/DESIGN.md): Pan/Move/
  // Rotate/Scale radio buttons driving editor_manager::set_tool(), read by
  // render_viewport() every frame to draw/drive the selected object's
  // gizmo. No client-visible fields to set, same as the Inspector window.
  auto transform_toolbar = game.instantiate("genie"_key, "TransformToolbar"_key).get();

  // The asset window (iteration 4, src/editor/DESIGN.md): browses every
  // file under the session's resource_dir (install_demo_textures() above
  // populates textures/ with the demo's own baked atlas) as thumbnailed,
  // draggable tiles. No client-visible fields to set, same as the Inspector/toolbar;
  // positioned (in asset_window.cpp's own layout) below the demo
  // viewport/toolbar so it doesn't default to overlapping them.
  auto asset_window = game.instantiate("genie"_key, "AssetWindow"_key).get();

  // The nav mesh editor window (navigation section): bakes/queries the
  // demo scene's navigation grid. Positioned (nav_mesh_editor_window.cpp's
  // own layout) to the right of the Hierarchy/Inspector column so it
  // doesn't default to overlapping them.
  auto nav_mesh_editor = game.instantiate("genie"_key, "NavMeshEditorWindow"_key).get();
  {
    bison::dynamic params;
    params["scene"_key] = std::string{"Demo"};
    nav_mesh_editor.set(std::move(params)).get();
  }

  // Drains any editor_manager selection/scene-changed event not already
  // picked up by some editor widget's own on_event() -- e.g. Viewport
  // click-to-select, which has no widget event of its own to piggyback a
  // dispatch() on (see genie::standalone::pump_editor_events()'s doc
  // comment). Without this, clicking an object directly in the Viewport
  // would select it, but the Hierarchy window/Inspector wouldn't show that
  // selection until the user separately interacted with one of them.
  while (!game.should_quit()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    game.pump_editor_events();
  }

  game.stop();
  return 0;
}
