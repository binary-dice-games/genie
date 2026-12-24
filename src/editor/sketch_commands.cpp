// MIT License © 2026 Binary Dice Games
/// @file sketch_commands.cpp
/// @brief Undoable sketch commands (spec/32_sketch_layer/DESIGN.md 6.4).
#include "src/editor/sketch_commands.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

namespace bdg::genie {

using namespace bdg::bison;

namespace {

scene_ptr find_scene(context& ctx, key_t scene_name) {
  return ctx.scene_manager ? ctx.scene_manager->find(scene_name) : nullptr;
}

std::string active_of(scene& sc) {
  return sc.get_as<std::string>("active_sketch"_key, std::string{});
}

} // namespace

std::shared_ptr<sketch_element> snapshot_sketch_element(const sketch_element* e) {
  return e ? std::dynamic_pointer_cast<sketch_element>(e->clone_ptr()) : nullptr;
}

// ── sketch_edit_command ─────────────────────────────────────────────────────

sketch_edit_command::sketch_edit_command(
    key_t scene_name, key_t layer_key, std::vector<change> changes, std::string label)
    : scene_name_(scene_name),
      layer_key_(layer_key),
      changes_(std::move(changes)),
      label_text_(std::move(label)) {}

void sketch_edit_command::apply(context& ctx, bool forward) {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (!sc)
    return;
  sketch_layer* lyr = find_sketch_layer_by_key(*sc, layer_key_);
  if (!lyr)
    return;
  for (const auto& c : changes_) {
    const auto& target = forward ? c.after : c.before;
    if (!target) {
      lyr->remove_element(c.id);
      continue;
    }
    // Store a fresh clone so later edits never alias the stored snapshot.
    auto copy = snapshot_sketch_element(target.get());
    if (copy)
      lyr->put_element(copy);
  }
}

void sketch_edit_command::redo(context& ctx) {
  apply(ctx, true);
}

void sketch_edit_command::undo(context& ctx) {
  apply(ctx, false);
}

bool sketch_edit_command::try_merge(editor_command& next) {
  auto* o = dynamic_cast<sketch_edit_command*>(&next);
  if (!o || o->scene_name_.id != scene_name_.id || o->layer_key_.id != layer_key_.id ||
      o->changes_.size() != changes_.size())
    return false;
  for (std::size_t i = 0; i < changes_.size(); ++i)
    if (o->changes_[i].id != changes_[i].id || !o->changes_[i].after || !changes_[i].after)
      return false;
  for (std::size_t i = 0; i < changes_.size(); ++i)
    changes_[i].after = o->changes_[i].after;
  label_text_ = o->label_text_;
  return true;
}

bool sketch_edit_command::edits_locked_layer(context& ctx) const {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (!sc)
    return false;
  sketch_layer* lyr = find_sketch_layer_by_key(*sc, layer_key_);
  return lyr && lyr->locked();
}

// ── create / rename / remove ────────────────────────────────────────────────

create_sketch_layer_command::create_sketch_layer_command(key_t scene_name, std::string name, sketch_plane plane)
    : scene_name_(scene_name), name_(std::move(name)), plane_(plane) {}

void create_sketch_layer_command::redo(context& ctx) {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (!sc)
    return;
  previous_active_ = active_of(*sc);
  if (layer_) {
    // Redo after undo: put the very same layer (same key) back.
    sc->add_layer(key_, dynamic_ptr{layer_});
  } else {
    sketch_layer* created = create_sketch_layer(*sc, name_);
    created->set_plane(plane_);
    name_ = created->get_as<std::string>("name"_key, name_);
    if (auto k = sketch_layer_key(*sc, created))
      key_ = *k;
    if (auto* layers = sc->findField<dynamic_ptr>("layers"_key); layers && *layers)
      if (auto* f = (*layers)->findField<dynamic_ptr>(key_))
        layer_ = *f;
  }
  if (active_of(*sc).empty())
    (*sc)["active_sketch"_key] = name_;
}

void create_sketch_layer_command::undo(context& ctx) {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (!sc)
    return;
  remove_collection_entry(*sc, "layers"_key, key_);
  sc->refresh_layers_order();
  (*sc)["active_sketch"_key] = previous_active_;
}

// ── view ────────────────────────────────────────────────────────────────────

set_sketch_plane_command::set_sketch_plane_command(key_t scene_name, key_t layer_key, sketch_plane plane)
    : scene_name_(scene_name), layer_key_(layer_key), plane_(plane) {}

void set_sketch_plane_command::redo(context& ctx) {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (sketch_layer* lyr = sc ? find_sketch_layer_by_key(*sc, layer_key_) : nullptr) {
    before_ = lyr->plane();
    lyr->set_plane(plane_);
  }
}

void set_sketch_plane_command::undo(context& ctx) {
  scene_ptr sc = find_scene(ctx, scene_name_);
  if (sketch_layer* lyr = sc ? find_sketch_layer_by_key(*sc, layer_key_) : nullptr)
    lyr->set_plane(before_);
}

bool set_sketch_plane_command::edits_locked_layer(context& ctx) const {
  return is_layer_locked(ctx, scene_name_, layer_key_);
}

sketch_plane sketch_plane_for(const editor_manager& em, const scene& sc, sketch_view view) {
  sketch_plane out{view, 0.0f};
  if (!out.standing())
    return out;
  const bool sideways = view == sketch_view::east || view == sketch_view::west;
  const int32_t slice = em.tile_slice(sideways ? tile_axis::column : tile_axis::row);
  const float along = (static_cast<float>(slice) + 0.5f) * sc.cell_size();
  // Nearer the viewer is south for a north view, west for an east one.
  out.depth = view == sketch_view::north || view == sketch_view::west ? along : -along;
  return out;
}

sketch_plane active_sketch_plane(const editor_manager& em, const scene& sc) {
  return sketch_plane_for(em, sc, sketch_view_for(em.scene_view_pitch(), em.view_direction()));
}

} // namespace bdg::genie
