// MIT License © 2026 Binary Dice Games
/// @file layer_commands.cpp
/// @brief Create-layer command (Create > Layer).
#include "src/editor/layer_commands.hpp"
#include "src/server/scene_manager.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cctype>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

std::string lower_trimmed(const std::string& v) {
  std::size_t a = 0, b = v.size();
  while (a < b && std::isspace(static_cast<unsigned char>(v[a])))
    ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(v[b - 1])))
    --b;
  std::string out = v.substr(a, b - a);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
  return out;
}

std::string name_of(key_t key, const layer& l) {
  return layer_display_name(l, key);
}

scene_ptr scene_of(context& ctx, key_t scene_name) {
  return ctx.scene_manager ? ctx.scene_manager->find(scene_name) : nullptr;
}

layer* layer_by_key(scene& sc, key_t key) {
  layer* found = nullptr;
  sc.for_each_layer_ordered([&](key_t k, layer& l) {
    if (k.id == key.id)
      found = &l;
  });
  return found;
}

} // namespace

bool layer_name_taken(const scene& sc, const std::string& name, const key_t* ignore) {
  const std::string want = lower_trimmed(name);
  if (want.empty())
    return true;
  bool taken = false;
  sc.for_each_layer_ordered([&](key_t k, layer& l) {
    if (ignore && ignore->id == k.id)
      return;
    if (lower_trimmed(name_of(k, l)) == want)
      taken = true;
  });
  return taken;
}


std::string unique_layer_name(const scene& sc, const std::string& base) {
  if (!layer_name_taken(sc, base))
    return base;
  for (int i = 2;; ++i) {
    std::string candidate = base + " " + std::to_string(i);
    if (!layer_name_taken(sc, candidate))
      return candidate;
  }
}

create_layer_command::create_layer_command(key_t scene_name, std::string name)
    : scene_name_(scene_name), name_(std::move(name)) {}

std::string create_layer_command::describe(context& ctx) const {
  // The label is captured before redo() picks the unique name.
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name_) : nullptr;
  std::string name = layer_ || !sc ? name_ : unique_layer_name(*sc, name_.empty() ? std::string{"Layer"} : name_);
  return "Create Layer \"" + name + "\"";
}

void create_layer_command::redo(context& ctx) {
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name_) : nullptr;
  if (!sc)
    return;
  if (!layer_) {
    name_ = unique_layer_name(*sc, name_.empty() ? std::string{"Layer"} : name_);
    auto fresh = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*fresh)["name"_key] = name_;
    int32_t top = 0;
    sc->for_each_layer_ordered([&top](key_t, layer& l) { top = std::max(top, l.get_as<int32_t>("order"_key, 0)); });
    (*fresh)["order"_key] = top + 1;
    layer_ = fresh;
    // A renamed layer keeps its key, so the key of a free name can be in use.
    key_name_ = sc->free_layer_key(name_);
  }
  // Layer keys are one-way hashes: register the readable name so the
  // Hierarchy and MCP show it.
  register_key_name(layer_key().id, key_name_);
  sc->add_layer(layer_key(), dynamic_ptr{layer_});
}

void create_layer_command::undo(context& ctx) {
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(scene_name_) : nullptr;
  if (!sc)
    return;
  sc->remove_layer(layer_key());
}

// ── rename / remove / reorder ───────────────────────────────────────────────

rename_layer_command::rename_layer_command(key_t scene_name, key_t layer_key, std::string new_name)
    : scene_name_(scene_name), layer_key_(layer_key), new_name_(std::move(new_name)) {}

bool rename_layer_command::edits_locked_layer(context& ctx) const {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  return l && l->locked();
}

void rename_layer_command::set_name(context& ctx, const std::string& from, const std::string& to) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  if (!l)
    return;
  (*l)["name"_key] = to;
  // The key stays and the "name" field is the current name (the key-name
  // registry never changes once registered: see layer_display_name()).
  if (dynamic_cast<sketch_layer*>(l) && sc->get_as<std::string>("active_sketch"_key, std::string{}) == from)
    (*sc)["active_sketch"_key] = to;
}

void rename_layer_command::redo(context& ctx) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  applied_ = false;
  if (!l)
    return;
  sketch_ = dynamic_cast<sketch_layer*>(l) != nullptr;
  old_name_ = name_of(layer_key_, *l);
  std::string wanted = new_name_;
  while (!wanted.empty() && std::isspace(static_cast<unsigned char>(wanted.back())))
    wanted.pop_back();
  if (wanted.empty() || layer_name_taken(*sc, wanted, &layer_key_))
    return; // refused: unique, non-empty names only
  new_name_ = wanted;
  set_name(ctx, old_name_, new_name_);
  applied_ = true;
}

void rename_layer_command::undo(context& ctx) {
  if (applied_)
    set_name(ctx, new_name_, old_name_);
}

bool rename_layer_command::try_merge(editor_command& next) {
  auto* o = dynamic_cast<rename_layer_command*>(&next);
  if (!o || o->scene_name_.id != scene_name_.id || o->layer_key_.id != layer_key_.id || !applied_ || !o->applied_)
    return false;
  new_name_ = o->new_name_; // one history entry for a whole typed name
  return true;
}

set_scene_field_command::set_scene_field_command(key_t scene_name, key_t field_name, dynamic new_value)
    : scene_name_(scene_name), field_name_(field_name), new_value_(std::move(new_value)) {}

void set_scene_field_command::apply(context& ctx, const dynamic& value) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  if (!sc)
    return;
  if (!captured_) {
    old_value_[field_name_] = (*sc)[field_name_];
    captured_ = true;
  }
  assign_field_value((*sc)[field_name_], value[field_name_]);
}

void set_scene_field_command::redo(context& ctx) {
  apply(ctx, new_value_);
}

void set_scene_field_command::undo(context& ctx) {
  apply(ctx, old_value_);
}

bool set_scene_field_command::try_merge(editor_command& next) {
  auto* o = dynamic_cast<set_scene_field_command*>(&next);
  if (!o || o->scene_name_.id != scene_name_.id || o->field_name_.id != field_name_.id)
    return false;
  new_value_[field_name_] = o->new_value_[field_name_]; // one entry for a whole drag/typing run
  return true;
}

remove_layer_command::remove_layer_command(key_t scene_name, key_t layer_key)
    : scene_name_(scene_name), layer_key_(layer_key) {}

bool remove_layer_command::edits_locked_layer(context& ctx) const {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  return l && l->locked();
}

std::string remove_layer_command::describe(context& ctx) const {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  return "Delete Layer \"" + (l ? name_of(layer_key_, *l) : name_) + "\"";
}

void remove_layer_command::redo(context& ctx) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  if (!sc)
    return;
  layer* l = layer_by_key(*sc, layer_key_);
  if (!l)
    return;
  name_ = name_of(layer_key_, *l);
  sketch_ = dynamic_cast<sketch_layer*>(l) != nullptr;
  previous_active_ = sc->get_as<std::string>("active_sketch"_key, std::string{});
  if (auto* layers = sc->findField<dynamic_ptr>("layers"_key); layers && *layers)
    if (auto* f = (*layers)->findField<dynamic_ptr>(layer_key_))
      layer_ = *f;
  sc->remove_layer(layer_key_);
  if (sketch_ && previous_active_ == name_) {
    auto remaining = sketch_layers(*sc);
    (*sc)["active_sketch"_key] = remaining.empty() ? std::string{} : remaining.front().first;
  }
}

void remove_layer_command::undo(context& ctx) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  if (!sc || !layer_)
    return;
  register_key_name(layer_key_.id, name_);
  sc->add_layer(layer_key_, dynamic_ptr{layer_});
  if (sketch_)
    (*sc)["active_sketch"_key] = previous_active_;
}

reorder_layer_command::reorder_layer_command(key_t scene_name, key_t layer_key, size_t new_index)
    : scene_name_(scene_name), layer_key_(layer_key), new_index_(new_index) {}

bool reorder_layer_command::edits_locked_layer(context& ctx) const {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  return l && l->locked();
}

std::string reorder_layer_command::describe(context& ctx) const {
  scene_ptr sc = scene_of(ctx, scene_name_);
  layer* l = sc ? layer_by_key(*sc, layer_key_) : nullptr;
  return "Reorder Layer \"" + (l ? name_of(layer_key_, *l) : name_) + "\"";
}

void reorder_layer_command::redo(context& ctx) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  if (!sc)
    return;
  if (after_.empty()) {
    std::vector<std::pair<key_t, int32_t>> current;
    sc->for_each_layer_ordered([&](key_t k, layer& l) {
      current.emplace_back(k, l.get_as<int32_t>("order"_key, 0));
      if (k.id == layer_key_.id)
        name_ = name_of(k, l);
    });
    auto it = std::find_if(current.begin(), current.end(), [&](const auto& p) { return p.first.id == layer_key_.id; });
    if (it == current.end())
      return;
    const size_t from = static_cast<size_t>(it - current.begin());
    const size_t to = std::min(new_index_, current.size() - 1);
    if (from == to)
      return;
    std::vector<key_t> order;
    for (auto& p : current)
      order.push_back(p.first);
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(from));
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(to), layer_key_);
    before_ = current;
    for (size_t i = 0; i < order.size(); ++i)
      after_.emplace_back(order[i], static_cast<int32_t>(i));
  }
  for (auto& [k, order] : after_)
    if (layer* l = layer_by_key(*sc, k))
      (*l)["order"_key] = order;
  sc->refresh_layers_order();
}

void reorder_layer_command::undo(context& ctx) {
  scene_ptr sc = scene_of(ctx, scene_name_);
  if (!sc)
    return;
  for (auto& [k, order] : before_)
    if (layer* l = layer_by_key(*sc, k))
      (*l)["order"_key] = order;
  sc->refresh_layers_order();
}

} // namespace bdg::genie
