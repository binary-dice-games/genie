// MIT License © 2026 Binary Dice Games
/// @file prefab_commands.cpp
/// @brief Implementation of the undoable prefab editor commands.
#include "src/editor/prefab_commands.hpp"
#include "src/editor/command_text.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/package_commands.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"

#include <cctype>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

object* parent_of(const object& o) {
  auto ud = std::dynamic_pointer_cast<object_parent>(o.getUserdata());
  return ud ? ud->parent : nullptr;
}

layer* layer_of(const object& o) {
  const object* top = &o;
  while (object* p = parent_of(*top))
    top = p;
  auto ud = std::dynamic_pointer_cast<object_parent>(top->getUserdata());
  return ud ? ud->owning_layer : nullptr;
}

bool skip_key(key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT ||
      k == dynamic::NAMESPACE || k == "components"_key || k == "children"_key;
}

field clone_value(const field& f) {
  if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
    return field{dynamic_ptr{f.as<dynamic_ptr>()->clone_ptr()}};
  return f;
}

/// @brief Make @p dst's held fields equal @p src's (fields only @p dst holds
///        go back to their prototype default).
void copy_fields(dynamic& dst, const dynamic& src) {
  src.forEach([&](key_t k, const field& f) {
    if (!skip_key(k))
      static_cast<field_base&>(dst[k]) =
          static_cast<const field_base&>(clone_value(f));
  });
  // Only fields src itself holds: findField() would also find prototype
  // defaults, so a field src leaves at its default would never be reset.
  std::unordered_set<hash_t> src_keys;
  src.forEach([&](key_t k, const field&) { src_keys.insert(k.id); });
  std::vector<key_t> extra;
  dst.forEach([&](key_t k, const field&) {
    if (!skip_key(k) && !src_keys.count(k.id))
      extra.push_back(k);
  });
  const key_t klass = dst.get_as<key_t>(dynamic::CLASS, key_t{0U});
  for (key_t k : extra)
    if (const field* proto = class_field_proto(klass, k))
      static_cast<field_base&>(dst[k]) =
          static_cast<const field_base&>(clone_value(*proto));
}

std::vector<std::pair<key_t, dynamic_ptr>> entries(
    const dynamic& owner,
    key_t collection) {
  std::vector<std::pair<key_t, dynamic_ptr>> out;
  auto* f = owner.findField<dynamic_ptr>(collection);
  if (!f || !*f)
    return out;
  (*f)->forEach([&](key_t k, const field& v) {
    if (v.is<dynamic_ptr>() && v.as<dynamic_ptr>())
      out.emplace_back(k, v.as<dynamic_ptr>());
  });
  return out;
}

} // namespace

std::string unique_prefab_path(
    const std::filesystem::path& resource_dir,
    const std::string& folder,
    const std::string& name) {
  std::string base;
  for (char ch : name.empty() ? std::string{"Prefab"} : name)
    base += (std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' ||
             ch == '_' || ch == ' ' || ch == '.')
        ? ch
        : '_';
  const std::string dir = folder.empty() ? std::string{} : folder + "/";
  std::error_code ec;
  std::string candidate = dir + base + ".prefab";
  for (int i = 1; std::filesystem::exists(resource_dir / candidate, ec); ++i)
    candidate = dir + base + " (" + std::to_string(i) + ").prefab";
  return candidate;
}

// ── restore_subtree ──────────────────────────────────────────────────────────

void restore_subtree(object& live, const object& snapshot) {
  layer* lyr = layer_of(live);
  if (lyr)
    lyr->remove_subtree(live);

  // Every live node by id, and the owning pointer of each, so a node can be
  // moved (or re-attached after being detached) without losing identity.
  std::unordered_map<hash_t, object*> by_id;
  std::unordered_map<const object*, dynamic_ptr> owner_ptr;
  for_each_subtree_object(live, [&](object& o) {
    by_id[o.id().id] = &o;
    for (auto& [k, p] : entries(o, "children"_key))
      if (auto* child = dynamic_cast<object*>(p.get()))
        owner_ptr[child] = p;
  });

  std::function<void(object&, const object&)> restore = [&](object& l,
                                                            const object& s) {
    copy_fields(l, s);
    // Components.
    std::unordered_set<hash_t> wanted_comps;
    for (auto& [ck, sc] : entries(s, "components"_key)) {
      wanted_comps.insert(ck.id);
      if (auto* lc = l.find_component(ck))
        copy_fields(*lc, *sc);
      else
        l.set_component(ck, dynamic_ptr{sc->clone_ptr()});
    }
    for (auto& [ck, lc] : entries(l, "components"_key))
      if (!wanted_comps.count(ck.id))
        l.remove_component(ck);
    // Children.
    std::unordered_set<hash_t> wanted;
    for (auto& [k, sp] : entries(s, "children"_key)) {
      auto* sc = dynamic_cast<object*>(sp.get());
      if (!sc)
        continue;
      wanted.insert(sc->id().id);
      auto it = by_id.find(sc->id().id);
      if (it == by_id.end()) {
        auto fresh = dynamic_ptr{sc->clone_ptr()};
        if (auto* fresh_obj = dynamic_cast<object*>(fresh.get()))
          relink_component_owners(*fresh_obj);
        l.add_child(k, fresh);
        continue;
      }
      object* ln = it->second;
      object* lp = parent_of(*ln);
      bool attached_here = false;
      if (lp == &l)
        for (auto& [lk, lptr] : entries(l, "children"_key))
          if (lptr.get() == ln && lk.id == k.id)
            attached_here = true;
      if (!attached_here) {
        dynamic_ptr p = owner_ptr[ln];
        if (lp)
          for (auto& [lk, lptr] : entries(*lp, "children"_key))
            if (lptr.get() == ln)
              remove_collection_entry(*lp, "children"_key, lk);
        l.add_child(k, p);
      }
      restore(*ln, *sc);
    }
    for (auto& [k, lp] : entries(l, "children"_key)) {
      auto* lc = dynamic_cast<object*>(lp.get());
      if (lc && !wanted.count(lc->id().id))
        remove_collection_entry(
            l, "children"_key, k); // owner_ptr keeps it alive for a later move
    }
  };
  restore(live, snapshot);

  link_parents(live);
  if (lyr) {
    lyr->mark_dirty(live);
    lyr->invalidate_component_index();
  }
}

// ── prefab_snapshot_command ──────────────────────────────────────────────────

prefab_snapshot_command::prefab_snapshot_command(
    object_ref root,
    std::string file)
    : root_(root), file_(std::move(file)) {}

prefab_snapshot_command::state prefab_snapshot_command::capture(
    context& ctx,
    object& root) const {
  state s;
  s.subtree = root.clone_ptr();
  if (!file_.empty() && ctx.prefab_manager)
    s.file_text = ctx.prefab_manager->read_file(file_);
  return s;
}

void prefab_snapshot_command::restore(context& ctx, const state& s) {
  if (!ctx.prefab_manager)
    return;
  if (!file_.empty()) {
    if (s.file_text)
      ctx.prefab_manager->write_prefab(file_, *s.file_text);
    else
      ctx.prefab_manager->delete_prefab(file_);
  }
  if (auto* root = resolve_object(ctx, root_); root && s.subtree)
    if (auto* snap = dynamic_cast<object*>(s.subtree.get()))
      restore_subtree(*root, *snap);
  if (ctx.scene_manager)
    if (auto sc = ctx.scene_manager->find(root_.scene_name))
      sc->reindex_objects();
  ctx.prefab_manager->sync_all();
}

void prefab_snapshot_command::redo(context& ctx) {
  if (done_) {
    if (error_.empty())
      restore(ctx, after_);
    return;
  }
  done_ = true;
  auto* root = resolve_object(ctx, root_);
  if (!root || !ctx.prefab_manager) {
    error_ = "object or prefab manager not found";
    return;
  }
  before_ = capture(ctx, *root);
  try {
    perform(ctx, *ctx.prefab_manager, *root);
  } catch (const std::exception& e) {
    error_ = e.what();
    log_error(kLogEditor, description() + " failed: " + error_);
    // A failed call leaves the scene as it was; put it back exactly anyway.
    restore(ctx, before_);
    return;
  }
  if (ctx.scene_manager)
    if (auto sc = ctx.scene_manager->find(root_.scene_name))
      sc->reindex_objects();
  if (auto* after_root = resolve_object(ctx, root_))
    after_ = capture(ctx, *after_root);
}

void prefab_snapshot_command::undo(context& ctx) {
  if (!done_ || !error_.empty())
    return;
  restore(ctx, before_);
}

// ── concrete snapshot commands ───────────────────────────────────────────────

create_prefab_command::create_prefab_command(
    object_ref target,
    std::string path,
    bool overwrite)
    : prefab_snapshot_command(target, path),
      path_(std::move(path)),
      overwrite_(overwrite) {}

void create_prefab_command::perform(
    context&,
    prefab_manager& prefabs,
    object& root) {
  prefabs.create_from_object(root, path_, overwrite_);
}

std::string create_prefab_command::description() const {
  return "Create Prefab";
}

apply_prefab_command::apply_prefab_command(
    object_ref instance_root,
    std::string prefab_path,
    object_ref node,
    override_filter filter)
    : prefab_snapshot_command(instance_root, std::move(prefab_path)),
      node_(node),
      filter_(std::move(filter)) {}

void apply_prefab_command::perform(
    context& ctx,
    prefab_manager& prefabs,
    object& root) {
  object* node = resolve_object(ctx, node_);
  count_ = prefabs.apply(node ? *node : root, filter_);
}

std::string apply_prefab_command::description() const {
  return "Apply Prefab Overrides";
}

revert_prefab_command::revert_prefab_command(
    object_ref instance_root,
    object_ref node,
    override_filter filter)
    : prefab_snapshot_command(instance_root, ""),
      node_(node),
      filter_(std::move(filter)) {}

void revert_prefab_command::perform(
    context& ctx,
    prefab_manager& prefabs,
    object& root) {
  object* node = resolve_object(ctx, node_);
  count_ = prefabs.revert(node ? *node : root, filter_);
}

std::string revert_prefab_command::description() const {
  return "Revert Prefab Overrides";
}

unpack_prefab_command::unpack_prefab_command(
    object_ref instance_root,
    bool completely)
    : prefab_snapshot_command(instance_root, ""), completely_(completely) {}

void unpack_prefab_command::perform(
    context&,
    prefab_manager& prefabs,
    object& root) {
  prefabs.unpack(root, completely_);
}

std::string unpack_prefab_command::description() const {
  return completely_ ? "Unpack Prefab Completely" : "Unpack Prefab";
}

// ── instantiate_prefab_command ───────────────────────────────────────────────

instantiate_prefab_command::instantiate_prefab_command(
    std::string path,
    key_t scene_name,
    std::optional<key_t> layer_key,
    std::optional<object_ref> parent,
    std::string name,
    std::optional<std::array<float, 2>> position)
    : path_(std::move(path)),
      scene_name_(scene_name),
      layer_key_(layer_key),
      parent_(parent),
      name_(std::move(name)),
      position_(position) {}

void instantiate_prefab_command::redo(context& ctx) {
  if (!error_.empty() || !ctx.prefab_manager)
    return;
  if (!created_) {
    object* parent = parent_ ? resolve_object(ctx, *parent_) : nullptr;
    if (parent_ && !parent) {
      error_ = "parent object not found";
      return;
    }
    try {
      auto obj = ctx.prefab_manager->instantiate_prefab(
          path_, scene_name_, layer_key_, parent, name_, position_);
      created_ = dynamic_ptr{std::static_pointer_cast<dynamic>(obj)};
      created_id_ = obj->id();
      location_ = locate_object(ctx, object_ref{scene_name_, created_id_});
    } catch (const std::exception& e) {
      error_ = e.what();
      log_error(kLogEditor, "Instantiate Prefab failed: " + error_);
    }
    return;
  }
  if (!location_)
    return;
  auto* lyr = resolve_layer(ctx, scene_name_, location_->layer_key);
  if (!lyr)
    return;
  if (location_->parent_object) {
    auto* p = resolve_object(ctx, *location_->parent_object);
    if (!p)
      return;
    p->add_child(location_->own_key, created_);
  } else {
    lyr->add_object(location_->own_key, created_);
  }
  lyr->mark_dirty(*static_cast<object*>(created_.get()));
  if (auto sc = ctx.scene_manager->find(scene_name_))
    sc->reindex_objects();
  // The prefab may have changed while this instance was undone.
  try {
    ctx.prefab_manager->sync_instance(*static_cast<object*>(created_.get()));
  } catch (const std::exception&) {
  }
}

void instantiate_prefab_command::undo(context& ctx) {
  if (!created_ || !location_)
    return;
  auto* lyr = resolve_layer(ctx, scene_name_, location_->layer_key);
  if (!lyr)
    return;
  lyr->remove_subtree(*static_cast<object*>(created_.get()));
  if (location_->parent_object) {
    if (auto* p = resolve_object(ctx, *location_->parent_object))
      remove_collection_entry(*p, "children"_key, location_->own_key);
  } else {
    remove_collection_entry(*lyr, "objects"_key, location_->own_key);
  }
  if (auto sc = ctx.scene_manager->find(scene_name_))
    sc->reindex_objects();
}

std::string instantiate_prefab_command::description() const {
  return "Instantiate Prefab";
}

// ── Layer lock (spec/09_editor/DESIGN.md section 3) ─────────────────────────

bool prefab_snapshot_command::edits_locked_layer(context& ctx) const {
  return is_object_locked(ctx, root_);
}

bool instantiate_prefab_command::edits_locked_layer(context& ctx) const {
  if (parent_ && is_object_locked(ctx, *parent_))
    return true;
  return layer_key_ && (is_layer_locked(ctx, scene_name_, *layer_key_) || is_sketch_layer(ctx, scene_name_, *layer_key_));
}

// ── History labels (spec/29_undo_history) ────────────────────────────────────

namespace {

std::string root_name(context& ctx, const object_ref& ref) {
  auto* obj = resolve_object(ctx, ref);
  return quoted(obj ? object_label(*obj) : std::string{"object"});
}

} // namespace

std::string create_prefab_command::describe(context& ctx) const {
  return "Create prefab " + quoted(file_name_of(path_)) + " from " + root_name(ctx, root_ref());
}

std::string apply_prefab_command::describe(context& ctx) const {
  return "Apply overrides of " + root_name(ctx, node_);
}

std::string revert_prefab_command::describe(context& ctx) const {
  return "Revert overrides of " + root_name(ctx, node_);
}

std::string unpack_prefab_command::describe(context& ctx) const {
  return "Unpack " + root_name(ctx, root_ref()) + (completely_ ? " completely" : "");
}

std::string instantiate_prefab_command::describe(context&) const {
  return "Instantiate prefab " + quoted(file_name_of(path_));
}

// ── Scene view drop ──────────────────────────────────────────────────────────

std::optional<key_t> drop_prefab_at(
    context& ctx,
    key_t scene_name,
    const std::string& path,
    const view_2d& base,
    vec2 screen_point) {
  if (!ctx.editor_manager || base.zoom == 0.0f)
    return std::nullopt;
  // Under the selected object (of this scene), else on the active layer.
  std::optional<object_ref> parent_ref;
  object* parent = nullptr;
  if (auto sel = ctx.editor_manager->current_selection(); sel && sel->scene_name == scene_name) {
    parent = resolve_object(ctx, *sel);
    if (parent)
      parent_ref = sel;
  }
  std::optional<key_t> layer_key;
  layer* lyr = nullptr;
  if (parent) {
    lyr = layer_of(*parent);
  } else {
    layer_key = ctx.editor_manager->active_layer(ctx, scene_name);
    if (!layer_key)
      return std::nullopt;
    lyr = resolve_layer(ctx, scene_name, *layer_key);
  }
  const view_2d view = lyr ? layer_view(base, *lyr) : base;
  vec2 position = view.to_world(screen_point);
  // From the side the pointer also gives a height, on the camera's depth row.
  float elevation = 0.0f;
  if (view.pitch == view_pitch::side && view.level_height > 0.0f) {
    const vec2 on_row = view.point_on_row(screen_point, view.turn(view.camera).y);
    position = view.unturn({on_row.x, view.turn(view.camera).y});
    elevation = on_row.y / view.level_height - (parent ? elevation_of(*parent) : 0.0f);
  }
  if (parent)
    position = parent->world_transform().inverse().apply(position);

  drop_link_scope link_scope(ctx, scene_name, path); // spec/36 section 6.6
  auto cmd = std::make_unique<instantiate_prefab_command>(
      path, scene_name, layer_key, parent_ref, std::string{}, std::array<float, 2>{position.x, position.y});
  auto* raw = cmd.get();
  const bool grouped = elevation != 0.0f && ctx.editor_manager->begin_group("Drop prefab");
  if (!ctx.editor_manager->execute(ctx, std::move(cmd)) || raw->created_id().id == 0U) {
    if (grouped)
      ctx.editor_manager->end_group();
    return std::nullopt;
  }
  const key_t created = raw->created_id();
  if (elevation != 0.0f) {
    object* obj = resolve_object(ctx, object_ref{scene_name, created});
    auto* pose = obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
    if (pose) {
      dynamic now, before;
      now["levels"_key] = pose->elevation() + elevation;
      before["levels"_key] = pose->elevation();
      ctx.editor_manager->execute(ctx, std::make_unique<call_method_command>(object_ref{scene_name, created},
          "set_elevation"_key, std::move(now), "set_elevation"_key, std::move(before), "PoseComponent"_key));
    }
  }
  if (grouped)
    ctx.editor_manager->end_group();
  return created;
}

} // namespace bdg::genie
