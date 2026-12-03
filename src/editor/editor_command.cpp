// MIT License © 2026 Binary Dice Games
/// @file editor_command.cpp
/// @brief Implementation of the four editor_command subclasses.
#include "src/animation/animatable.hpp"
#include "src/editor/animation_session.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_command.hpp"

#include "src/editor/command_text.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/json_write.hpp"
#include "src/toolchains/material_toolchain.hpp"

#include "src/rmi/shared/ids.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "src/scene/pose_component.hpp"

#include "src/math/field_vector_view.hpp"

#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Post-attach bookkeeping shared by `create_object_command::redo()`
///        and `remove_object_command::undo()`: re-links parent/owning-layer
///        back-pointers for @p owning_layer's whole subtree (cheap; needed
///        because `object::add_child()` alone -- unlike
///        `layer::add_object()` -- does not do this), marks @p obj dirty for
///        the next quad-tree query, and reindexes @p sc's id lookup map.
void attach_object(scene& sc, layer& owning_layer, object& obj) {
  owning_layer.link_objects();
  owning_layer.mark_dirty(obj);
  sc.reindex_objects();
}

/// @brief Pre-detach bookkeeping shared by `create_object_command::undo()`
///        and `remove_object_command::redo()`: evicts @p obj's (and its
///        descendants') cells from @p owning_layer's quad-tree.
///
/// Deliberately does NOT also call `scene::reindex_objects()` -- unlike
/// `attach_object()`'s single-call bundle, reindexing here must happen
/// *after* the caller has actually removed @p obj from its parent's
/// collection (via `remove_collection_entry()`), not before: `obj` is still
/// reachable from the scene tree at the point this function runs, so
/// reindexing now would just re-find and re-insert the very mapping that's
/// about to be removed, leaving a dangling entry in the id index once
/// `obj` is actually detached and (if this was its last owning reference)
/// destroyed.
void evict_from_quad_tree(layer& owning_layer, object& obj) {
  owning_layer.remove_subtree(obj);
}

/// @brief Marks @p obj dirty in its owning layer's quad-tree, so a raw field
///        write that moves/resizes it (e.g. a pose's "position") is seen by
///        the next spatial query. No-op if the object has no owning layer.
/// @brief Whether edits record prefab overrides now (not during play).
bool tracking_overrides(const context& ctx) {
  // A recorded edit becomes a key, not a change to the instance (spec/37).
  if (ctx.animation_session && ctx.animation_session->recording())
    return false;
  return !(ctx.editor_manager && ctx.editor_manager->in_play_session());
}

/// @brief Refuse deleting/moving a node a prefab instance owns (DESIGN D5).
bool refuse_locked(object& obj, const char* action) {
  if (!is_locked_prefab_node(obj))
    return false;
  log_warning(kLogEditor, std::string("cannot ") + action + " '" + obj.get_as<std::string>("name"_key) +
                              "': it belongs to a prefab instance (open the prefab or unpack the instance)");
  return true;
}

void mark_object_dirty(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (ud && ud->owning_layer)
    ud->owning_layer->mark_dirty(obj);
}

} // namespace

// ── create_object_command ────────────────────────────────────────────────────

create_object_command::create_object_command(key_t scene_name, key_t parent_layer,
                                               std::optional<object_ref> parent_object, key_t new_key,
                                               std::string name, key_t object_class)
    : scene_name_(scene_name),
      parent_layer_(parent_layer),
      parent_object_(parent_object),
      new_key_(new_key),
      name_(std::move(name)),
      object_class_(object_class) {}

void create_object_command::redo(context& ctx) {
  auto* lyr = resolve_layer(ctx, scene_name_, parent_layer_);
  if (!lyr)
    return;

  // Create once; every subsequent redo() (e.g. after an undo()) re-inserts
  // this same object -- reusing its "id" -- rather than generating a fresh
  // one each time.
  if (!created_object_) {
    // dynamic::create_instance() already resolves "Object"_key itself to a
    // plain object via its own registered factory (object.cpp:136-137), so
    // this single call covers both the default case and any registered
    // object descendant (see object.hpp's "Subclassing for scripting/
    // extension" doc comment).
    dynamic_ptr created = dynamic::create_instance("genie"_key, object_class_);
    if (!created || !dynamic_cast<object*>(created.get())) {
      // Unregistered class or not an object descendant -- fall back to a
      // plain object, same as before this parameter existed.
      created = dynamic_ptr{std::static_pointer_cast<dynamic>(object::create(name_))};
    } else {
      (*created)["id"_key] = bison::rmi::shared::generate_id();
      (*created)["name"_key] = name_;
    }
    created_id_ = (*created)["id"_key].as<key_t>();
    created_object_ = std::move(created);
  }

  if (parent_object_) {
    auto* parent_obj = resolve_object(ctx, *parent_object_);
    if (!parent_obj)
      return;
    parent_obj->add_child(new_key_, created_object_);
  } else {
    lyr->add_object(new_key_, created_object_);
  }

  auto* obj_raw = dynamic_cast<object*>(created_object_.get());
  if (!obj_raw)
    return;

  if (!ctx.scene_manager)
    return;
  auto sc = ctx.scene_manager->find(scene_name_);
  if (sc)
    attach_object(*sc, *lyr, *obj_raw);
}

void create_object_command::undo(context& ctx) {
  auto* lyr = resolve_layer(ctx, scene_name_, parent_layer_);
  if (!lyr)
    return;
  auto* obj = resolve_object(ctx, object_ref{scene_name_, created_id_});
  if (!obj)
    return;

  evict_from_quad_tree(*lyr, *obj);

  if (parent_object_) {
    auto* parent_obj = resolve_object(ctx, *parent_object_);
    if (parent_obj)
      remove_collection_entry(*parent_obj, "children"_key, new_key_);
  } else {
    remove_collection_entry(*lyr, "objects"_key, new_key_);
  }

  if (ctx.scene_manager) {
    auto sc = ctx.scene_manager->find(scene_name_);
    if (sc)
      sc->reindex_objects();
  }
}

std::string create_object_command::description() const {
  return "Create Object \"" + name_ + "\"";
}

// ── remove_object_command ────────────────────────────────────────────────────

remove_object_command::remove_object_command(object_ref target, key_t parent_layer,
                                              std::optional<object_ref> parent_object, key_t removed_key)
    : target_(target), parent_layer_(parent_layer), parent_object_(parent_object), removed_key_(removed_key) {}

void remove_object_command::redo(context& ctx) {
  auto* lyr = resolve_layer(ctx, target_.scene_name, parent_layer_);
  if (!lyr)
    return;
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  if (refuse_locked(*obj, "delete"))
    return;

  // Deep clone before detaching, preserving "id", so undo() can restore
  // this exact object -- clone_ptr() only shallow-copies userdata, so the
  // clone's own object_parent is stale until attach_object() relinks it on
  // undo.
  removed_clone_ = obj->clone_ptr();

  evict_from_quad_tree(*lyr, *obj);

  if (parent_object_) {
    auto* parent_obj = resolve_object(ctx, *parent_object_);
    if (parent_obj)
      remove_collection_entry(*parent_obj, "children"_key, removed_key_);
  } else {
    remove_collection_entry(*lyr, "objects"_key, removed_key_);
  }

  if (ctx.scene_manager) {
    auto sc = ctx.scene_manager->find(target_.scene_name);
    if (sc)
      sc->reindex_objects();
  }
}

void remove_object_command::undo(context& ctx) {
  if (!removed_clone_)
    return;
  auto* lyr = resolve_layer(ctx, target_.scene_name, parent_layer_);
  if (!lyr)
    return;
  auto* restored = dynamic_cast<object*>(removed_clone_.get());
  if (!restored)
    return;

  if (parent_object_) {
    auto* parent_obj = resolve_object(ctx, *parent_object_);
    if (!parent_obj)
      return;
    parent_obj->add_child(removed_key_, removed_clone_);
  } else {
    lyr->add_object(removed_key_, removed_clone_);
  }

  if (ctx.scene_manager) {
    auto sc = ctx.scene_manager->find(target_.scene_name);
    if (sc)
      attach_object(*sc, *lyr, *restored);
  }
}

std::string remove_object_command::description() const {
  return "Remove Object";
}

// ── duplicate_object_command ─────────────────────────────────────────────────

namespace {

/// @brief Gives @p obj and every descendant a fresh stable id.
void assign_fresh_ids(object& obj) {
  obj["id"_key] = rmi::shared::generate_id();
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([](key_t, object& child) { assign_fresh_ids(child); });
}

} // namespace

duplicate_object_command::duplicate_object_command(object_ref source, object_location location)
    : source_(source), location_(std::move(location)), new_key_(rmi::shared::generate_id()) {}

void duplicate_object_command::redo(context& ctx) {
  auto* lyr = resolve_layer(ctx, source_.scene_name, location_.layer_key);
  if (!lyr)
    return;
  if (!clone_) {
    auto* src = resolve_object(ctx, source_);
    if (!src)
      return;
    clone_ = src->clone_ptr();
    auto* copy = dynamic_cast<object*>(clone_.get());
    if (!copy) {
      clone_ = bison::dynamic_ptr{nullptr};
      return;
    }
    assign_fresh_ids(*copy);
    // A copy of a node inside a prefab instance is an object the instance
    // added, not a second prefab node (spec/24_prefabs/DESIGN.md D5).
    if (is_locked_prefab_node(*src))
      detach_prefab_ids(*copy);
    (*copy)["name"_key] = src->get_as<std::string>("name"_key, std::string{}) + " (1)";
    created_id_ = copy->id();
  }
  if (location_.parent_object) {
    auto* parent_obj = resolve_object(ctx, *location_.parent_object);
    if (!parent_obj)
      return;
    parent_obj->add_child(new_key_, clone_);
  } else {
    lyr->add_object(new_key_, clone_);
  }
  if (ctx.scene_manager)
    if (auto sc = ctx.scene_manager->find(source_.scene_name))
      attach_object(*sc, *lyr, *static_cast<object*>(clone_.get()));
}

void duplicate_object_command::undo(context& ctx) {
  if (!clone_)
    return;
  auto* lyr = resolve_layer(ctx, source_.scene_name, location_.layer_key);
  if (!lyr)
    return;
  evict_from_quad_tree(*lyr, *static_cast<object*>(clone_.get()));
  if (location_.parent_object) {
    if (auto* parent_obj = resolve_object(ctx, *location_.parent_object))
      remove_collection_entry(*parent_obj, "children"_key, new_key_);
  } else {
    remove_collection_entry(*lyr, "objects"_key, new_key_);
  }
  if (ctx.scene_manager)
    if (auto sc = ctx.scene_manager->find(source_.scene_name))
      sc->reindex_objects();
}

std::string duplicate_object_command::description() const {
  return "Duplicate Object";
}

// ── reparent_object_command ──────────────────────────────────────────────────

reparent_object_command::reparent_object_command(object_ref target, key_t old_parent_layer,
                                                   std::optional<object_ref> old_parent_object, key_t old_key,
                                                   key_t new_parent_layer,
                                                   std::optional<object_ref> new_parent_object, key_t new_key)
    : target_(target),
      old_parent_layer_(old_parent_layer),
      old_parent_object_(old_parent_object),
      old_key_(old_key),
      new_parent_layer_(new_parent_layer),
      new_parent_object_(new_parent_object),
      new_key_(new_key) {}

dynamic* reparent_object_command::new_collection(context& ctx) const {
  dynamic* owner = nullptr;
  const char* field_name = "children";
  if (new_parent_object_) {
    owner = resolve_object(ctx, *new_parent_object_);
  } else {
    owner = resolve_layer(ctx, target_.scene_name, new_parent_layer_);
    field_name = "objects";
  }
  if (!owner)
    return nullptr;
  auto* col = owner->findField<dynamic_ptr>(key_t{field_name});
  return col && *col ? col->get() : nullptr;
}

void reparent_object_command::redo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  auto* old_lyr = resolve_layer(ctx, target_.scene_name, old_parent_layer_);
  if (!obj || !old_lyr)
    return;
  refused_ = refuse_locked(*obj, "move");
  if (refused_)
    return;
  target_old_order_ = obj->get_as<int32_t>("sibling_order"_key, 0);
  const transform2d world = obj->world_transform();

  evict_from_quad_tree(*old_lyr, *obj);

  dynamic_ptr moved;
  if (old_parent_object_) {
    auto* old_parent_obj = resolve_object(ctx, *old_parent_object_);
    if (!old_parent_obj)
      return;
    moved = remove_collection_entry(*old_parent_obj, "children"_key, old_key_);
  } else {
    moved = remove_collection_entry(*old_lyr, "objects"_key, old_key_);
  }
  if (!moved)
    return;

  auto* new_lyr = resolve_layer(ctx, target_.scene_name, new_parent_layer_);
  if (!new_lyr)
    return;

  if (new_parent_object_) {
    auto* new_parent_obj = resolve_object(ctx, *new_parent_object_);
    if (!new_parent_obj)
      return;
    new_parent_obj->add_child(new_key_, moved);
  } else {
    new_lyr->add_object(new_key_, moved);
  }

  if (ctx.scene_manager) {
    auto sc = ctx.scene_manager->find(target_.scene_name);
    if (sc)
      attach_object(*sc, *new_lyr, *obj);
  }
  keep_world_transform(ctx, *obj, world);

  saved_orders_.clear();
  if (!new_order_.empty()) {
    if (auto* col = new_collection(ctx)) {
      int32_t pos = 0;
      for (key_t k : new_order_) {
        if (auto* f = col->findField<dynamic_ptr>(k); f && *f) {
          saved_orders_.emplace_back(k, (*f)->get_as<int32_t>("sibling_order"_key, 0));
          (**f)["sibling_order"_key] = pos;
        }
        ++pos;
      }
    }
  }
}

void reparent_object_command::keep_world_transform(context& ctx, object& obj, const transform2d& world) {
  old_pose_.reset();
  recorded_pose_overrides_.clear();
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  object* parent = new_parent_object_ ? resolve_object(ctx, *new_parent_object_) : nullptr;
  const transform2d parent_world = parent ? parent->world_transform() : transform2d{};
  const float parent_det = parent_world.m00 * parent_world.m11 - parent_world.m01 * parent_world.m10;
  if (!pose || std::abs(parent_det) < 1e-8f)
    return; // nothing to move, or a flattened parent that cannot be inverted
  const local_pose before{static_cast<vec2>(vec2_field_view((*pose)["position"_key])),
      static_cast<vec2>(vec2_field_view((*pose)["scale"_key])), pose->get_as<float>("rotation"_key, 0.0f)};

  // Split the new local matrix into position, rotation and scale. Shear (a
  // rotated child of an unevenly scaled parent) has no field and is dropped.
  const transform2d local = transform2d::compose(parent_world.inverse(), world);
  vec2 scale{std::hypot(local.m00, local.m10), 0.0f};
  if (scale.x < 1e-8f)
    return;
  float rotation = std::atan2(local.m10, local.m00);
  scale.y = (local.m00 * local.m11 - local.m01 * local.m10) / scale.x;
  constexpr float kTurn = 6.28318530718f;
  if (before.scale.x < 0.0f) { // keep a mirrored object mirrored on x
    scale = {-scale.x, -scale.y};
    rotation += kTurn * 0.5f;
  }
  rotation = before.rotation + std::remainder(rotation - before.rotation, kTurn);

  old_pose_ = before;
  auto moved = [](float a, float b) { return std::abs(a - b) > 1e-4f; };
  auto record = [&](key_t field_key) {
    if (tracking_overrides(ctx) && record_field_override(obj, "PoseComponent"_key, field_key))
      recorded_pose_overrides_.push_back(field_key);
  };
  if (moved(local.tx, before.position.x) || moved(local.ty, before.position.y)) {
    pose->set_position(local.tx, local.ty);
    record("position"_key);
  }
  if (moved(rotation, before.rotation)) {
    pose->set_rotation(rotation);
    record("rotation"_key);
  }
  if (moved(scale.x, before.scale.x) || moved(scale.y, before.scale.y)) {
    pose->set_scale(scale.x, scale.y);
    record("scale"_key);
  }
}

void reparent_object_command::undo(context& ctx) {
  if (refused_)
    return;
  auto* obj = resolve_object(ctx, target_);
  auto* new_lyr = resolve_layer(ctx, target_.scene_name, new_parent_layer_);
  if (!obj || !new_lyr)
    return;

  if (auto* col = new_collection(ctx))
    for (const auto& [k, order] : saved_orders_)
      if (auto* f = col->findField<dynamic_ptr>(k); f && *f)
        (**f)["sibling_order"_key] = order;
  (*obj)["sibling_order"_key] = target_old_order_;
  if (auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)); pose && old_pose_) {
    pose->set_position(old_pose_->position.x, old_pose_->position.y);
    pose->set_rotation(old_pose_->rotation);
    pose->set_scale(old_pose_->scale.x, old_pose_->scale.y);
    for (key_t field_key : recorded_pose_overrides_)
      forget_field_override(*obj, "PoseComponent"_key, field_key);
  }

  evict_from_quad_tree(*new_lyr, *obj);

  dynamic_ptr moved;
  if (new_parent_object_) {
    auto* new_parent_obj = resolve_object(ctx, *new_parent_object_);
    if (!new_parent_obj)
      return;
    moved = remove_collection_entry(*new_parent_obj, "children"_key, new_key_);
  } else {
    moved = remove_collection_entry(*new_lyr, "objects"_key, new_key_);
  }
  if (!moved)
    return;

  auto* old_lyr = resolve_layer(ctx, target_.scene_name, old_parent_layer_);
  if (!old_lyr)
    return;

  if (old_parent_object_) {
    auto* old_parent_obj = resolve_object(ctx, *old_parent_object_);
    if (!old_parent_obj)
      return;
    old_parent_obj->add_child(old_key_, moved);
  } else {
    old_lyr->add_object(old_key_, moved);
  }

  if (ctx.scene_manager) {
    auto sc = ctx.scene_manager->find(target_.scene_name);
    if (sc)
      attach_object(*sc, *old_lyr, *obj);
  }
}

std::string reparent_object_command::description() const {
  return "Reparent Object";
}

// ── add_component_command ────────────────────────────────────────────────────

add_component_command::add_component_command(object_ref target, key_t component_class)
    : target_(target), component_class_(component_class) {}

void add_component_command::redo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  // Unlike create_object_command, no cached-identity handling is needed:
  // components have no independent "id", are addressed by class key alone,
  // and at most one exists per class per object -- a fresh default
  // instance on every redo() (e.g. after an undo()) is correct.
  auto created = dynamic::create_instance("genie"_key, component_class_);
  if (!created || !dynamic_cast<component*>(created.get()))
    return;
  obj->set_component(component_class_, std::move(created));
  prefab_change_.reset();
  if (tracking_overrides(ctx))
    prefab_change_ = record_component_change(*obj, component_class_, /*added=*/true);
}

void add_component_command::undo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  obj->remove_component(component_class_);
  if (prefab_change_)
    undo_component_change(*prefab_change_);
  prefab_change_.reset();
}

std::string add_component_command::description() const {
  return "Add Component";
}

// ── remove_component_command ─────────────────────────────────────────────────

remove_component_command::remove_component_command(object_ref target, key_t component_class)
    : target_(target), component_class_(component_class) {}

void remove_component_command::redo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  auto* comp = obj->find_component(component_class_);
  if (!comp)
    return;
  // Clone before detaching, preserving any field edits the user made
  // before removing, so undo() restores the exact prior state.
  removed_clone_ = comp->clone_ptr();
  obj->remove_component(component_class_);
  prefab_change_.reset();
  if (tracking_overrides(ctx))
    prefab_change_ = record_component_change(*obj, component_class_, /*added=*/false);
}

void remove_component_command::undo(context& ctx) {
  if (!removed_clone_)
    return;
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  obj->set_component(component_class_, removed_clone_);
  if (prefab_change_)
    undo_component_change(*prefab_change_);
  prefab_change_.reset();
}

std::string remove_component_command::description() const {
  return "Remove Component";
}

void assign_field_value(field& target, const field& value) {
  const bool is_enum = target.findAttribute<Enum>() || target.findAttribute<EnumFlags>();
  if (target.is<key_t>() && value.is<key_t>())
    target.as<key_t>() = value.as<key_t>();
  else if (is_enum && target.is<int32_t>() && value.is<std::string>())
    target = value.as<std::string>(); // parsed through the Enum table
  else
    target = value;
}

// ── set_field_command ────────────────────────────────────────────────────────

set_field_command::set_field_command(object_ref target, key_t field_name, dynamic new_value,
                                      std::optional<key_t> component_class)
    : target_(target), field_name_(field_name), new_value_(std::move(new_value)), component_class_(component_class) {
}

void set_field_command::redo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  dynamic* target_dyn = obj;
  if (component_class_) {
    target_dyn = obj->find_component(*component_class_);
    if (!target_dyn)
      return;
  }
  if (!captured_) {
    old_value_[field_name_] = (*target_dyn)[field_name_];
    captured_ = true;
  }
  assign_field_value((*target_dyn)[field_name_], new_value_[field_name_]);
  mark_object_dirty(*obj);
  recorded_override_ = tracking_overrides(ctx) &&
                       record_field_override(*obj, component_class_.value_or(key_t{0U}), field_name_);
}

void set_field_command::undo(context& ctx) {
  if (!captured_)
    return;
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  dynamic* target_dyn = obj;
  if (component_class_) {
    target_dyn = obj->find_component(*component_class_);
    if (!target_dyn)
      return;
  }
  (*target_dyn)[field_name_] = old_value_[field_name_];
  mark_object_dirty(*obj);
  if (recorded_override_)
    forget_field_override(*obj, component_class_.value_or(key_t{0U}), field_name_);
  recorded_override_ = false;
}

std::string set_field_command::description() const {
  return "Set Field";
}

// ── set_layer_field_command ──────────────────────────────────────────────────

set_layer_field_command::set_layer_field_command(key_t scene_name, key_t layer_key, key_t field_name,
                                                 dynamic new_value)
    : scene_name_(scene_name), layer_key_(layer_key), field_name_(field_name), new_value_(std::move(new_value)) {
}

void set_layer_field_command::apply(context& ctx, const dynamic& value) {
  layer* lyr = resolve_layer(ctx, scene_name_, layer_key_);
  if (!lyr)
    return;
  if (!captured_) {
    old_value_[field_name_] = (*lyr)[field_name_];
    captured_ = true;
  }
  assign_field_value((*lyr)[field_name_], value[field_name_]);
  if (field_name_.id == "order"_key.id && ctx.scene_manager) {
    if (scene_ptr sc = ctx.scene_manager->find(scene_name_))
      sc->refresh_layers_order();
  }
}

void set_layer_field_command::redo(context& ctx) {
  apply(ctx, new_value_);
}

void set_layer_field_command::undo(context& ctx) {
  if (captured_)
    apply(ctx, old_value_);
}

std::string set_layer_field_command::description() const {
  return "Set Layer Field";
}

// ── set_asset_field_command ──────────────────────────────────────────────────

namespace {

/// @brief Resolves @p asset_class/@p asset_name through @p ctx's
///        `asset_manager`, then drills into @p nested_field (if set) --
///        shared by `set_asset_field_command::redo()`/`undo()`, which both
///        need to re-resolve fresh each call (mirrors `resolve_object()`'s
///        role for `set_field_command`).
dynamic* resolve_asset_field_target(
    context& ctx, key_t asset_class, const std::string& asset_name, std::optional<key_t> nested_field) {
  if (!ctx.asset_manager)
    return nullptr;
  asset_ptr a = ctx.asset_manager->find(asset_name, asset_class);
  if (!a)
    return nullptr;
  dynamic* target = a.get();
  if (nested_field) {
    auto* nested = target->findField<dynamic_ptr>(*nested_field);
    if (!nested || !*nested)
      return nullptr;
    target = nested->get();
  }
  return target;
}

/// @brief The `.material` source and `.meta` of baked material @p path
///        ("materials/Foo.mat" -> `<source_dir>/materials/Foo.{material,
///        meta}`); both empty when the session has no source directory.
std::pair<std::filesystem::path, std::filesystem::path> material_source_files(
    context& ctx, const std::string& path) {
  if (!ctx.asset_manager || ctx.asset_manager->source_dir().empty() || path.empty())
    return {};
  std::filesystem::path rel{path};
  auto base = ctx.asset_manager->source_dir() / rel.parent_path() / rel.stem();
  return {base.string() + ".material", base.string() + ".meta"};
}

/// @brief Applies material @p path's edited state to disk the way every
///        asset is built (spec/13_asset_toolchains/DESIGN.md): the `.material`
///        source (and its `.meta`, if new) is rewritten, then the "material"
///        toolchain reruns on it to regenerate the baked `.mat` the runtime
///        loads. Without a source directory the `.mat` is written directly.
void save_material(context& ctx, const std::string& path) {
  if (!ctx.asset_manager)
    return;
  auto* mat = dynamic_cast<material_asset*>(ctx.asset_manager->find(path, "MaterialAsset"_key).get());
  auto file = ctx.asset_manager->file_path(path);
  if (!mat || file.empty())
    return;
  auto [source, meta] = material_source_files(ctx, path);
  if (source.empty()) {
    mat->save_contents(file);
    return;
  }

  if (!mat->save_contents(source)) {
    log_error(kLogAssets, "cannot write material source " + source.string());
    return;
  }
  if (!std::filesystem::exists(meta)) {
    std::ofstream out(meta, std::ios::trunc);
    out << "{\"toolchain\":\"material\",\"sources\":[{\"role\":\"material\",\"path\":"
        << toolchains::json_string(source.filename().string()) << "}]}\n";
  }

  toolchains::toolchain_registry registry;
  toolchains::register_material_toolchain(registry);
  toolchains::asset_processor_options options;
  options.assets_dir = ctx.asset_manager->source_dir();
  // The processor mirrors the .meta's folder under output_dir, and the
  // sandbox root is the baked tree's root.
  options.output_dir = ctx.resource_dir;
  options.only_meta = meta;
  options.worker_count = 1;
  options.force = true;
  for (const auto& r : toolchains::asset_processor{options, registry}.run())
    if (!r.success)
      log_error(kLogAssets, "material bake failed: " + r.error);
}

} // namespace

set_asset_field_command::set_asset_field_command(key_t asset_class, std::string asset_name, key_t field_name,
    dynamic new_value, std::optional<key_t> nested_field)
    : asset_class_(asset_class),
      asset_name_(std::move(asset_name)),
      field_name_(field_name),
      new_value_(std::move(new_value)),
      nested_field_(nested_field) {}

void set_asset_field_command::redo(context& ctx) {
  dynamic* target = resolve_asset_field_target(ctx, asset_class_, asset_name_, nested_field_);
  if (!target)
    return;
  if (!captured_) {
    old_value_[field_name_] = (*target)[field_name_];
    captured_ = true;
  }
  assign_field_value((*target)[field_name_], new_value_[field_name_]);
  if (asset_class_ == "MaterialAsset"_key)
    save_material(ctx, asset_name_);
}

void set_asset_field_command::undo(context& ctx) {
  if (!captured_)
    return;
  dynamic* target = resolve_asset_field_target(ctx, asset_class_, asset_name_, nested_field_);
  if (!target)
    return;
  (*target)[field_name_] = old_value_[field_name_];
  if (asset_class_ == "MaterialAsset"_key)
    save_material(ctx, asset_name_);
}

std::string set_asset_field_command::description() const {
  return "Set Asset Field";
}

// ── set_material_shader_command ──────────────────────────────────────────────

set_material_shader_command::set_material_shader_command(std::string material_name, std::string new_shader_name)
    : material_name_(std::move(material_name)), new_shader_name_(std::move(new_shader_name)) {}

void set_material_shader_command::redo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  auto* mat = dynamic_cast<material_asset*>(ctx.asset_manager->find(material_name_, "MaterialAsset"_key).get());
  if (!mat)
    return;
  if (!captured_) {
    old_shader_name_ = mat->get_as<std::string>("shader_name"_key, "");
    captured_ = true;
  }
  mat->set_shader_name(new_shader_name_, *ctx.asset_manager);
  save_material(ctx, material_name_);
}

void set_material_shader_command::undo(context& ctx) {
  if (!captured_ || !ctx.asset_manager)
    return;
  auto* mat = dynamic_cast<material_asset*>(ctx.asset_manager->find(material_name_, "MaterialAsset"_key).get());
  if (!mat)
    return;
  mat->set_shader_name(old_shader_name_, *ctx.asset_manager);
  save_material(ctx, material_name_);
}

std::string set_material_shader_command::description() const {
  return "Set Material Shader";
}

// ── set_material_image_command ───────────────────────────────────────────────

set_material_image_command::set_material_image_command(std::string material_name, std::string new_image)
    : material_name_(std::move(material_name)), new_image_(std::move(new_image)) {}

void set_material_image_command::redo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  auto* mat = dynamic_cast<material_asset*>(ctx.asset_manager->find(material_name_, "MaterialAsset"_key).get());
  if (!mat)
    return;
  if (!captured_) {
    old_image_ = mat->get_as<std::string>("image"_key, "");
    captured_ = true;
  }
  mat->set_image(new_image_, *ctx.asset_manager);
  save_material(ctx, material_name_);
}

void set_material_image_command::undo(context& ctx) {
  if (!captured_ || !ctx.asset_manager)
    return;
  auto* mat = dynamic_cast<material_asset*>(ctx.asset_manager->find(material_name_, "MaterialAsset"_key).get());
  if (!mat)
    return;
  mat->set_image(old_image_, *ctx.asset_manager);
  save_material(ctx, material_name_);
}

std::string set_material_image_command::description() const {
  return "Set Material Image";
}

// ── edit_tileset_command ─────────────────────────────────────────────────────

edit_tileset_command::edit_tileset_command(
    std::string path, tileset_definition before, tileset_definition after, std::string description)
    : path_(std::move(path)), before_(std::move(before)), after_(std::move(after)),
      description_(std::move(description)) {}

void edit_tileset_command::apply(context& ctx, const tileset_definition& def) {
  if (!ctx.asset_manager)
    return;
  auto* ts = dynamic_cast<tileset_asset*>(ctx.asset_manager->find(path_, "TilesetAsset"_key).get());
  if (!ts)
    return;
  if (!(ts->definition() == def))
    ts->set_definition(def);
  auto file = ctx.asset_manager->file_path(path_);
  if (file.empty())
    return;
  try {
    ts->save_to(file);
    ctx.asset_manager->write_back_copy(path_);
  } catch (const std::exception& e) {
    log_error(kLogAssets, std::string("cannot save tileset: ") + e.what());
  }
}

void edit_tileset_command::redo(context& ctx) {
  apply(ctx, after_);
}

void edit_tileset_command::undo(context& ctx) {
  apply(ctx, before_);
}

std::string edit_tileset_command::description() const {
  return description_;
}

bool edit_tileset(context& ctx, const std::string& path, const std::string& description,
    const std::function<void(tileset_asset&)>& edit) {
  if (!ctx.asset_manager || !ctx.editor_manager)
    return false;
  auto* ts = dynamic_cast<tileset_asset*>(ctx.asset_manager->find(path, "TilesetAsset"_key).get());
  if (!ts)
    return false;
  tileset_definition before = ts->definition();
  try {
    edit(*ts);
  } catch (...) {
    ts->set_definition(before);
    throw;
  }
  tileset_definition after = ts->definition();
  if (after == before)
    return false;
  ctx.editor_manager->execute(
      ctx, std::make_unique<edit_tileset_command>(path, std::move(before), std::move(after), description));
  return true;
}

// ── call_method_command ──────────────────────────────────────────────────────

namespace {

/// @brief The field a `set_<field>` method of @p target writes, if @p target
///        has a field of that name.
std::optional<key_t> setter_field(const dynamic& target, key_t method) {
  auto name = lookup_registered_key_name(method.id);
  if (!name || name->rfind("set_", 0) != 0)
    return std::nullopt;
  key_t field_key{name->substr(4)};
  if (!target.findField(field_key))
    return std::nullopt;
  return field_key;
}

} // namespace

call_method_command::call_method_command(object_ref target, key_t redo_method, dynamic redo_params,
                                          key_t undo_method, dynamic undo_params,
                                          std::optional<key_t> component_class)
    : target_(target),
      redo_method_(redo_method),
      redo_params_(std::move(redo_params)),
      undo_method_(undo_method),
      undo_params_(std::move(undo_params)),
      component_class_(component_class) {}

void call_method_command::redo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  dynamic* target_dyn = obj;
  if (component_class_) {
    target_dyn = obj->find_component(*component_class_);
    if (!target_dyn)
      return;
  }
  target_dyn->call(redo_method_, redo_params_);
  // A "set_<field>" method (e.g. PoseComponent's set_position) changes
  // that field: record it as a prefab override like a field write.
  recorded_override_ = false;
  if (tracking_overrides(ctx))
    if (auto field_key = setter_field(*target_dyn, redo_method_))
      recorded_override_ = record_field_override(*obj, component_class_.value_or(key_t{0U}), *field_key);
}

void call_method_command::undo(context& ctx) {
  auto* obj = resolve_object(ctx, target_);
  if (!obj)
    return;
  dynamic* target_dyn = obj;
  if (component_class_) {
    target_dyn = obj->find_component(*component_class_);
    if (!target_dyn)
      return;
  }
  target_dyn->call(undo_method_, undo_params_);
  if (recorded_override_)
    if (auto field_key = setter_field(*target_dyn, redo_method_))
      forget_field_override(*obj, component_class_.value_or(key_t{0U}), *field_key);
  recorded_override_ = false;
}

std::string call_method_command::description() const {
  return "Call Method";
}


// ── group_command ────────────────────────────────────────────────────────────

void group_command::redo(context& ctx) {
  for (auto& c : children_)
    c->redo(ctx);
}

void group_command::undo(context& ctx) {
  for (auto it = children_.rbegin(); it != children_.rend(); ++it)
    (*it)->undo(ctx);
}

// ── create_scene_command ─────────────────────────────────────────────────────

create_scene_command::create_scene_command(std::string name, std::vector<std::string> layers)
    : name_(std::move(name)), layers_(std::move(layers)) {
  if (layers_.empty())
    layers_.emplace_back("Layer");
}

void create_scene_command::redo(context& ctx) {
  if (!ctx.scene_manager)
    return;
  register_key_name(hash(name_.c_str()), name_);
  if (!scene_) {
    scene_ = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto* sc = static_cast<scene*>(scene_.get());
    for (const auto& l : layers_) {
      register_key_name(hash(l.c_str()), l);
      sc->add_layer(key_t{l}, dynamic::create_instance("genie"_key, "Layer"_key));
    }
  }
  ctx.scene_manager->add(key_t{name_}, std::static_pointer_cast<scene>(scene_));
}

void create_scene_command::undo(context& ctx) {
  if (ctx.scene_manager)
    ctx.scene_manager->unload(key_t{name_});
}

std::string create_scene_command::description() const {
  return "Create Scene \"" + name_ + "\"";
}

// ── create_material_command ──────────────────────────────────────────────────

create_material_command::create_material_command(
    std::string path, std::string image, std::string shader_name, std::vector<float> color)
    : path_(std::move(path)),
      image_(std::move(image)),
      shader_name_(std::move(shader_name)),
      color_(std::move(color)) {
  if (color_.size() != 4)
    color_ = {1.0f, 1.0f, 1.0f, 1.0f};
}

void create_material_command::redo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  if (!material_) {
    material_ = dynamic::create_instance("genie"_key, "MaterialAsset"_key);
    if (!material_)
      return;
    (*material_)["image"_key] = image_;
    (*material_)["color"_key] = color_;
  }
  ctx.asset_manager->add(path_, std::static_pointer_cast<asset>(material_));
  // set_shader_name() rebuilds the shader parameter fields, so it can only
  // run once the material is registered.
  if (!shader_name_.empty())
    if (auto* mat = dynamic_cast<material_asset*>(material_.get()))
      mat->set_shader_name(shader_name_, *ctx.asset_manager);
  // A material is always a file: write the .mat the registration mirrors.
  save_material(ctx, path_);
}

void create_material_command::undo(context& ctx) {
  if (!ctx.asset_manager)
    return;
  ctx.asset_manager->unload(path_, "MaterialAsset"_key);
  std::error_code ec;
  std::filesystem::remove(ctx.asset_manager->file_path(path_), ec);
  auto [source, meta] = material_source_files(ctx, path_);
  if (!source.empty()) {
    std::filesystem::remove(source, ec);
    std::filesystem::remove(meta, ec);
    // Its agent-metadata sidecar (spec/31) goes with it.
    std::filesystem::path info_file = meta;
    info_file.replace_extension(".info");
    std::filesystem::remove(info_file, ec);
  }
}

std::string create_material_command::description() const {
  return "Create Material \"" + path_ + "\"";
}

// ── Layer lock (spec/09_editor/DESIGN.md section 3) ─────────────────────────

bool create_object_command::edits_locked_layer(context& ctx) const {
  // A sketch layer holds sketch elements only: refuse objects like a lock would.
  return is_layer_locked(ctx, scene_name_, parent_layer_) || is_sketch_layer(ctx, scene_name_, parent_layer_);
}

bool remove_object_command::edits_locked_layer(context& ctx) const {
  return is_layer_locked(ctx, target_.scene_name, parent_layer_) || is_object_locked(ctx, target_);
}

bool duplicate_object_command::edits_locked_layer(context& ctx) const {
  return is_layer_locked(ctx, source_.scene_name, location_.layer_key) || is_object_locked(ctx, source_);
}

bool reparent_object_command::edits_locked_layer(context& ctx) const {
  return is_layer_locked(ctx, target_.scene_name, old_parent_layer_) ||
         is_layer_locked(ctx, target_.scene_name, new_parent_layer_) ||
         is_sketch_layer(ctx, target_.scene_name, new_parent_layer_) || is_object_locked(ctx, target_);
}

bool add_component_command::edits_locked_layer(context& ctx) const {
  return is_object_locked(ctx, target_);
}

bool remove_component_command::edits_locked_layer(context& ctx) const {
  return is_object_locked(ctx, target_);
}

bool set_field_command::edits_locked_layer(context& ctx) const {
  return is_object_locked(ctx, target_);
}

bool set_layer_field_command::edits_locked_layer(context& ctx) const {
  // The lock and visibility toggles stay usable on a locked layer (the
  // Hierarchy's row buttons): they are view state, not content.
  if (field_name_.id == "locked"_key.id || field_name_.id == "visible"_key.id)
    return false;
  return is_layer_locked(ctx, scene_name_, layer_key_);
}

bool call_method_command::edits_locked_layer(context& ctx) const {
  return is_object_locked(ctx, target_);
}

// ── Recorded properties (spec/37_animation_system section 7.2) ──────────────

std::vector<edited_property> set_field_command::edited_properties(context&) const {
  return {{target_, component_class_.value_or(key_t{0U}), field_name_}};
}

std::vector<edited_property> call_method_command::edited_properties(context& ctx) const {
  // A method counts as a field edit when it is that field's ScriptSetter.
  object* obj = resolve_object(ctx, target_);
  if (!obj)
    return {};
  const dynamic* target = obj;
  if (component_class_) {
    target = obj->find_component(*component_class_);
    if (!target)
      return {};
  }
  for (const animatable_field& info : animatable_fields(*target))
    if (const auto* setter = info.proto->findAttribute<ScriptSetter>())
      if (key_t{setter->method()}.id == redo_method_.id)
        return {{target_, component_class_.value_or(key_t{0U}), info.key}};
  return {};
}

// ── History labels, kinds and merging (spec/29_undo_history) ────────────────

const char* history_kind_name(history_kind kind) {
  switch (kind) {
  case history_kind::create:
    return "create";
  case history_kind::remove:
    return "remove";
  case history_kind::component:
    return "component";
  case history_kind::move:
    return "move";
  case history_kind::rotate:
    return "rotate";
  case history_kind::scale:
    return "scale";
  case history_kind::hierarchy:
    return "hierarchy";
  case history_kind::property:
    return "property";
  case history_kind::prefab:
    return "prefab";
  case history_kind::group:
    return "group";
  case history_kind::sketch:
    return "sketch";
  case history_kind::other:
    break;
  }
  return "other";
}

namespace {

/// @brief `"Name"` of @p ref's object (quoted), or `"object"` if unresolved.
std::string object_name(context& ctx, const object_ref& ref) {
  auto* obj = resolve_object(ctx, ref);
  return quoted(obj ? object_label(*obj) : std::string{"object"});
}

/// @brief The object or its @p component_class component, or null.
dynamic* field_owner(context& ctx, const object_ref& ref, const std::optional<key_t>& component_class) {
  auto* obj = resolve_object(ctx, ref);
  if (!obj || !component_class)
    return obj;
  return obj->find_component(*component_class);
}

/// @brief The value held under @p key in a single-entry wrapper, as text.
std::string wrapped_value(const dynamic& wrapper, key_t key) {
  const field* f = wrapper.findField(key);
  return f ? format_value(*f) : std::string{"-"};
}

/// @brief `"Set <target> [<Comp>.]<Field> = <value>"` for a field write.
std::string set_text(const std::string& target, const std::string& component, const std::string& field_name,
                     const std::string& value) {
  std::string out = "Set " + target + " ";
  if (!component.empty())
    out += component + ".";
  return out + field_name + " = " + value;
}

/// @brief Text of a setter method's params: `(x, y)`, degrees for
///        `"radians"`, a single value as is, else `{...}`.
std::string params_text(const dynamic& params) {
  if (params.findField("x"_key) && params.findField("y"_key))
    return "(" + format_number(params.get_as<float>("x"_key, 0.0f)) + ", " +
           format_number(params.get_as<float>("y"_key, 0.0f)) + ")";
  if (params.findField("radians"_key))
    return format_number(params.get_as<float>("radians"_key, 0.0f) * 57.29577951308232f) + " deg";
  const field* only = nullptr;
  size_t count = 0;
  params.forEach([&](key_t k, const field& f) {
    if (k.id == dynamic::CLASS)
      return;
    only = &f;
    ++count;
  });
  return count == 1 && only ? format_value(*only) : std::string{"{...}"};
}

/// @brief "material" for a MaterialAsset, else the class's lower-case label.
std::string asset_noun(key_t asset_class) {
  if (asset_class == "MaterialAsset"_key)
    return "material";
  std::string name = class_label("genie"_key, asset_class);
  const std::string suffix = "Asset";
  if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
    name.resize(name.size() - suffix.size());
  while (!name.empty() && name.back() == ' ')
    name.pop_back();
  for (auto& c : name)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return name.empty() ? std::string{"asset"} : name;
}

/// @brief Hide/Show (or Lock/Unlock) text for a bool view-state field, or
///        empty when @p field_name is not one.
std::string toggle_text(key_t field_name, const dynamic& wrapper, const std::string& target) {
  const field* f = wrapper.findField(field_name);
  if (!f || !f->is<bool>())
    return {};
  const bool on = f->as<bool>();
  if (field_name.id == "visible"_key.id)
    return (on ? "Show " : "Hide ") + target;
  if (field_name.id == "locked"_key.id)
    return (on ? "Lock " : "Unlock ") + target;
  return {};
}

} // namespace

std::string create_object_command::describe(context& ctx) const {
  std::string out = "Create ";
  if (object_class_ != "Object"_key)
    out += class_label("genie"_key, object_class_) + " ";
  out += quoted(name_);
  if (parent_object_)
    out += " under " + object_name(ctx, *parent_object_);
  return out;
}

history_kind create_object_command::kind() const {
  return history_kind::create;
}

std::string remove_object_command::describe(context& ctx) const {
  return "Delete " + object_name(ctx, target_);
}

history_kind remove_object_command::kind() const {
  return history_kind::remove;
}

std::string duplicate_object_command::describe(context& ctx) const {
  return "Duplicate " + object_name(ctx, source_);
}

history_kind duplicate_object_command::kind() const {
  return history_kind::create;
}

std::string reparent_object_command::describe(context& ctx) const {
  const std::string name = object_name(ctx, target_);
  const bool same_parent = old_parent_layer_ == new_parent_layer_ &&
                           old_parent_object_.has_value() == new_parent_object_.has_value() &&
                           (!old_parent_object_ || *old_parent_object_ == *new_parent_object_);
  if (same_parent)
    return "Reorder " + name;
  if (new_parent_object_)
    return "Move " + name + " under " + object_name(ctx, *new_parent_object_);
  return "Move " + name + " to layer " + quoted(key_text(new_parent_layer_));
}

history_kind reparent_object_command::kind() const {
  return history_kind::hierarchy;
}

std::string add_component_command::describe(context& ctx) const {
  return "Add " + class_label("genie"_key, component_class_) + " to " + object_name(ctx, target_);
}

history_kind add_component_command::kind() const {
  return history_kind::component;
}

std::string remove_component_command::describe(context& ctx) const {
  return "Remove " + class_label("genie"_key, component_class_) + " from " + object_name(ctx, target_);
}

history_kind remove_component_command::kind() const {
  return history_kind::remove;
}

std::string set_field_command::describe(context& ctx) const {
  const std::string target = object_name(ctx, target_);
  if (!component_class_) {
    if (field_name_.id == "name"_key.id) {
      return "Rename " + target + " to " + quoted(new_value_.get_as<std::string>(field_name_, std::string{}));
    }
    if (auto t = toggle_text(field_name_, new_value_, target); !t.empty())
      return t;
  }
  dynamic* owner = field_owner(ctx, target_, component_class_);
  const std::string field_name = owner ? field_label(*owner, field_name_) : humanize_key(key_text(field_name_));
  const std::string component = component_class_ ? class_label("genie"_key, *component_class_) : std::string{};
  return set_text(target, component, field_name, wrapped_value(new_value_, field_name_));
}

history_kind set_field_command::kind() const {
  return history_kind::property;
}

bool set_field_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<set_field_command*>(&next);
  if (!other || !(other->target_ == target_) || other->field_name_ != field_name_ ||
      other->component_class_ != component_class_)
    return false;
  new_value_ = std::move(other->new_value_);
  recorded_override_ = recorded_override_ || other->recorded_override_;
  if (!component_class_ && field_name_.id == "name"_key.id) {
    // The newer label names the object by its intermediate name; a merged
    // rename reads from the name before the gesture to the latest one.
    label_ = "Rename " + quoted(old_value_.get_as<std::string>(field_name_, std::string{})) + " to " +
             quoted(new_value_.get_as<std::string>(field_name_, std::string{}));
  } else {
    label_ = other->label();
  }
  return true;
}

std::string set_layer_field_command::describe(context& ctx) const {
  const std::string target = "layer " + quoted(key_text(layer_key_));
  if (auto t = toggle_text(field_name_, new_value_, target); !t.empty())
    return t;
  layer* lyr = resolve_layer(ctx, scene_name_, layer_key_);
  const std::string field_name = lyr ? field_label(*lyr, field_name_) : humanize_key(key_text(field_name_));
  return set_text(target, {}, field_name, wrapped_value(new_value_, field_name_));
}

history_kind set_layer_field_command::kind() const {
  return history_kind::property;
}

bool set_layer_field_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<set_layer_field_command*>(&next);
  if (!other || other->scene_name_ != scene_name_ || other->layer_key_ != layer_key_ ||
      other->field_name_ != field_name_)
    return false;
  new_value_ = std::move(other->new_value_);
  label_ = other->label();
  return true;
}

std::string set_asset_field_command::describe(context& ctx) const {
  dynamic* target = resolve_asset_field_target(ctx, asset_class_, asset_name_, nested_field_);
  const std::string field_name = target ? field_label(*target, field_name_) : humanize_key(key_text(field_name_));
  return set_text(asset_noun(asset_class_) + " " + quoted(file_name_of(asset_name_)), {}, field_name,
                  wrapped_value(new_value_, field_name_));
}

history_kind set_asset_field_command::kind() const {
  return history_kind::property;
}

bool set_asset_field_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<set_asset_field_command*>(&next);
  if (!other || other->asset_class_ != asset_class_ || other->asset_name_ != asset_name_ ||
      other->field_name_ != field_name_ || other->nested_field_ != nested_field_)
    return false;
  new_value_ = std::move(other->new_value_);
  label_ = other->label();
  return true;
}

std::string set_material_shader_command::describe(context&) const {
  return "Set material " + quoted(file_name_of(material_name_)) + " shader to " + quoted(new_shader_name_);
}

history_kind set_material_shader_command::kind() const {
  return history_kind::property;
}

std::string set_material_image_command::describe(context&) const {
  field image{new_image_};
  return "Set material " + quoted(file_name_of(material_name_)) + " image to " + format_value(image);
}

history_kind set_material_image_command::kind() const {
  return history_kind::property;
}

namespace {

/// @brief The pose setter @p method is (move/rotate/scale), or `other`.
history_kind pose_setter_kind(key_t method, const std::optional<key_t>& component_class) {
  if (!component_class || *component_class != "PoseComponent"_key)
    return history_kind::other;
  if (method == "set_position"_key)
    return history_kind::move;
  if (method == "set_rotation"_key)
    return history_kind::rotate;
  if (method == "set_scale"_key)
    return history_kind::scale;
  return history_kind::other;
}

} // namespace

std::string call_method_command::describe(context& ctx) const {
  const std::string target = object_name(ctx, target_);
  const std::string value = params_text(redo_params_);
  switch (pose_setter_kind(redo_method_, component_class_)) {
  case history_kind::move:
    return "Move " + target + " to " + value;
  case history_kind::rotate:
    return "Rotate " + target + " to " + value;
  case history_kind::scale:
    return "Scale " + target + " to " + value;
  default:
    break;
  }
  const std::string component = component_class_ ? class_label("genie"_key, *component_class_) : std::string{};
  if (dynamic* owner = field_owner(ctx, target_, component_class_))
    if (auto field_key = setter_field(*owner, redo_method_))
      return set_text(target, component, field_label(*owner, *field_key), value);
  return "Call " + (component.empty() ? std::string{} : component + ".") + key_text(redo_method_) + " on " + target;
}

history_kind call_method_command::kind() const {
  const history_kind k = pose_setter_kind(redo_method_, component_class_);
  if (k != history_kind::other)
    return k;
  auto name = lookup_registered_key_name(redo_method_.id);
  return name && name->rfind("set_", 0) == 0 ? history_kind::property : history_kind::other;
}

bool call_method_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<call_method_command*>(&next);
  // Only a setter (same method both ways) merges: the kept undo call still
  // restores the value from before the gesture.
  if (!other || !(other->target_ == target_) || other->component_class_ != component_class_ ||
      other->redo_method_ != redo_method_ || redo_method_ != undo_method_ || other->undo_method_ != undo_method_)
    return false;
  redo_params_ = std::move(other->redo_params_);
  recorded_override_ = recorded_override_ || other->recorded_override_;
  label_ = other->label();
  return true;
}

std::vector<std::string> group_command::child_labels(size_t limit) const {
  std::vector<std::string> out;
  for (const auto& c : children_) {
    if (out.size() >= limit)
      break;
    out.push_back(c->label());
  }
  return out;
}

std::string create_scene_command::describe(context&) const {
  return "Create scene " + quoted(name_);
}

history_kind create_scene_command::kind() const {
  return history_kind::create;
}

std::string create_material_command::describe(context&) const {
  return "Create material " + quoted(file_name_of(path_));
}

history_kind create_material_command::kind() const {
  return history_kind::create;
}

} // namespace bdg::genie
