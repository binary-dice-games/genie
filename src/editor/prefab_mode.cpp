// MIT License © 2026 Binary Dice Games
/// @file prefab_mode.cpp
/// @brief Implementation of prefab edit mode.
#include "src/editor/animation_session.hpp"
#include "src/editor/prefab_mode.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

const key_t kLayer{"Prefab"};

/// @brief The prefab's root: the only top-level object of the scene's layer.
object* prefab_root(scene& sc) {
  object* root = nullptr;
  sc.for_each_layer_ordered([&](key_t, layer& l) {
    auto* objects = l.findField<dynamic_ptr>("objects"_key);
    if (!root && objects && *objects)
      (*objects)->forEachChild<object>([&](key_t, object& o) {
        if (!root)
          root = &o;
      });
  });
  return root;
}

void require_editing(const context& gs) {
  if (gs.editor_manager && gs.editor_manager->in_play_session())
    throw std::runtime_error("prefabs cannot be edited while playing");
}

} // namespace

key_t prefab_scene_name(const std::string& path) {
  const std::string name = "Prefab: " + path;
  register_key_name(hash(name.c_str()), name);
  return key_t{name};
}

std::optional<std::string> prefab_scene_path(const scene& sc) {
  if (auto* f = sc.findField<std::string>("prefab_path"_key); f && !f->empty())
    return *f;
  return std::nullopt;
}

void adopt_view_settings(const context& gs, scene& sc) {
  if (!gs.scene_manager || !gs.editor_manager)
    return;
  const auto active = gs.scene_manager->find(gs.editor_manager->active_scene());
  if (!active)
    return;
  sc["physics_plane"_key] = active->get_as<key_t>("physics_plane"_key, "Floor"_key);
  sc["cell_size"_key] = active->cell_size();
}

key_t open_prefab_scene(context& gs, const std::string& path) {
  require_editing(gs);
  if (!gs.prefab_manager || !gs.scene_manager || !gs.editor_manager)
    throw std::runtime_error(
        "prefab edit mode needs the prefab, scene and editor managers");
  const key_t name = prefab_scene_name(path);
  if (gs.animation_session)
    gs.animation_session->stop(gs); // preview values must not leak into the switch
  if (gs.scene_manager->find(name)) {
    gs.editor_manager->set_active_scene(name);
    return name;
  }
  auto e = gs.prefab_manager->expand(path);
  for_each_subtree_object(
      *e.root, [](object& o) { o["id"_key] = rmi::shared::generate_id(); });

  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  (*sc)["name"_key] = "Prefab: " + path;
  (*sc)["prefab_path"_key] = path;
  adopt_view_settings(gs, *sc);
  const key_t back = gs.editor_manager->active_scene();
  (*sc)["return_scene"_key] = back;
  auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
  register_key_name(hash("Prefab"), "Prefab");
  sc->add_layer(kLayer, lyr);
  auto* l = dynamic_cast<layer*>(lyr.get());
  const std::string root_name = e.root->get_as<std::string>("name"_key);
  l->add_object(
      key_t{root_name.empty() ? std::string{"Root"} : root_name},
      dynamic_ptr{std::static_pointer_cast<dynamic>(e.root)});
  gs.scene_manager->add(name, sc);
  gs.editor_manager->clear_selection();
  gs.editor_manager->clear_history();
  gs.editor_manager->set_active_scene(name);
  log_info(kLogEditor, "editing prefab " + path);
  return name;
}

void save_prefab_scene(context& gs, key_t scene_name) {
  require_editing(gs);
  if (gs.animation_session)
    gs.animation_session->suspend(gs); // save the real values
  auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name) : nullptr;
  auto path = sc ? prefab_scene_path(*sc) : std::nullopt;
  if (!path || !gs.prefab_manager)
    throw std::runtime_error("not a prefab scene");
  object* root = prefab_root(*sc);
  if (!root)
    throw std::runtime_error("the prefab scene has no root object");

  // New objects become prefab nodes: every node no nested instance owns
  // gets an id (on the live objects too, so saving again is stable).
  for_each_subtree_object(*root, [&](object& o) {
    if (o.get_as<key_t>("prefab_node"_key, key_t{0U}).id == 0U && &o != root)
      o["prefab_node"_key] = rmi::shared::generate_id();
  });
  auto copy = std::dynamic_pointer_cast<object>(
      std::shared_ptr<dynamic>(root->clone_ptr()));
  link_parents(*copy);
  gs.prefab_manager->check_nesting(*path, *copy);
  gs.prefab_manager->write_prefab(*path, to_prefab_text(*copy));
  gs.prefab_manager->sync_all();
  if (gs.editor_manager)
    gs.editor_manager->mark_saved(scene_name, *path);
  log_info(kLogEditor, "saved prefab " + *path);
}

void close_prefab_scene(context& gs, key_t scene_name) {
  auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name) : nullptr;
  if (!sc || !prefab_scene_path(*sc))
    return;
  const key_t back = sc->get_as<key_t>("return_scene"_key, key_t{0U});
  gs.scene_manager->unload(scene_name);
  if (gs.editor_manager) {
    gs.editor_manager->clear_selection();
    gs.editor_manager->clear_history();
    if (back.id != 0U && gs.scene_manager->find(back))
      gs.editor_manager->set_active_scene(back);
  }
}

} // namespace bdg::genie
