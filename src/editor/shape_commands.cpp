// MIT License © 2026 Binary Dice Games
/// @file shape_commands.cpp
/// @brief Undoable shape edits (see shape_commands.hpp).
#include "src/editor/shape_commands.hpp"

#include "src/editor/editor_command.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bool same_value(const field& a, const field& b) {
  if (a.is<key_t>() && b.is<key_t>())
    return a.as<key_t>().id == b.as<key_t>().id;
  if (a.is<float>() && b.is<float>())
    return a.as<float>() == b.as<float>();
  if (a.is<bool>() && b.is<bool>())
    return a.as<bool>() == b.as<bool>();
  if (a.is<std::vector<float>>() && b.is<std::vector<float>>())
    return a.as<std::vector<float>>() == b.as<std::vector<float>>();
  return false;
}

/// @brief The fields of @p params that @p comp has.
std::vector<std::pair<key_t, field>> values_for(const shaped_component& comp, const shape_params& params) {
  std::vector<std::pair<key_t, field>> out;
  for (auto& value : shape_field_values(params))
    if (comp.findField(value.first))
      out.push_back(std::move(value));
  return out;
}

} // namespace

void write_shape(shaped_component& comp, const shape_params& params) {
  for (const auto& [name, value] : values_for(comp, params))
    assign_field_value(comp[name], value);
}

bool edit_shape(
    context& gs,
    const object_ref& target,
    key_t klass,
    const shape_params& from,
    const shape_params& to,
    const std::string& label) {
  object* obj = resolve_object(gs, target);
  auto* comp = obj ? dynamic_cast<shaped_component*>(obj->find_component(klass)) : nullptr;
  if (!comp || !gs.editor_manager)
    return false;
  // The commands record what they find as their undo state.
  write_shape(*comp, from);
  std::vector<std::pair<key_t, field>> changes;
  for (auto& [name, value] : values_for(*comp, to))
    if (!same_value((*comp)[name], value))
      changes.emplace_back(name, std::move(value));
  if (changes.empty())
    return false;
  editor_manager& em = *gs.editor_manager;
  const bool grouped = em.begin_group(label);
  for (auto& [name, value] : changes) {
    dynamic wrapped;
    wrapped[name] = std::move(value);
    em.execute(gs, std::make_unique<set_field_command>(target, name, std::move(wrapped), klass));
  }
  if (grouped)
    em.end_group();
  return true;
}

shape_kind fitting_kind(const ShapeFields& fields, shape_kind kind) {
  const auto first = [&](std::initializer_list<shape_kind> kinds) {
    for (shape_kind k : kinds)
      if (fields.offers(k))
        return k;
    return shape_kind::none;
  };
  switch (kind) {
    case shape_kind::point:
      return first({shape_kind::point});
    case shape_kind::box:
      return first({shape_kind::box, shape_kind::polygon, shape_kind::circle});
    case shape_kind::circle:
      return first({shape_kind::circle, shape_kind::polygon, shape_kind::box});
    case shape_kind::line:
      return first({shape_kind::line, shape_kind::spline});
    case shape_kind::polygon:
      return first({shape_kind::polygon, shape_kind::spline, shape_kind::box});
    case shape_kind::spline:
      return first({shape_kind::spline, shape_kind::polygon, shape_kind::line, shape_kind::box});
    case shape_kind::none:
      break;
  }
  return shape_kind::none;
}

} // namespace bdg::genie
