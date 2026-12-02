// MIT License © 2026 Binary Dice Games
/// @file tools_postfx.cpp
/// @brief MCP tools listing and describing post-processing effects
///        (spec/34_post_processing/DESIGN.md section 5.6). Camera slots are
///        edited with the generic property/method tools.
#include "src/assets/asset_manager.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/post_effect_library.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/server/genie_context.hpp"

#include <string>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

json entry_json(const post_effect_entry& e) {
  json j = {{"path", e.path}, {"name", e.display_name}, {"category", e.category}, {"stage", e.stage},
      {"description", e.description}, {"builtin", e.builtin}};
  if (!e.base.empty())
    j["preset_of"] = e.base;
  return j;
}

json list_effects(tool_context& tc, const json&) {
  json effects = json::array();
  for (const post_effect_entry& e : list_post_effects(tc.ctx.resource_dir))
    effects.push_back(entry_json(e));
  return {{"effects", effects},
      {"usage", "Add one to a camera with call_method(CameraComponent, \"add_effect\", {path}); override "
                "parameters with \"set_effect_param\" {index, name, value}."}};
}

json describe_effect(tool_context& tc, const json& a) {
  const std::string path = require_string(a, "path");
  if (!tc.ctx.asset_manager)
    throw tool_error("internal", "no asset manager");
  asset_ptr loaded;
  try {
    loaded = tc.ctx.asset_manager->load_sync(path, "PostEffectAsset"_key);
  } catch (const std::exception& e) {
    throw tool_error("invalid_argument", e.what());
  }
  auto* fx = dynamic_cast<post_effect_asset*>(loaded.get());
  if (!fx || fx->state().id != "loaded"_key.id)
    throw tool_error("not_found", "cannot load effect " + path);
  if (fx->is_preset()) // the base must be loaded for the merged declaration
    tc.ctx.asset_manager->load_sync(fx->base_path(), "PostEffectAsset"_key);
  auto def = fx->resolved_definition(*tc.ctx.asset_manager);
  if (!def)
    throw tool_error("not_found", "cannot resolve effect " + path + " (its base failed to load?)");

  json params = json::array();
  for (const post::param_def& p : def->params) {
    json j = {{"name", p.name}, {"display_name", p.display_name}, {"components", p.components},
        {"default", std::vector<float>(p.default_value.begin(), p.default_value.begin() + p.components)},
        {"kind", p.kind}, {"description", p.description}};
    if (p.has_range)
      j["range"] = {p.min, p.max};
    if (!p.options.empty())
      j["options"] = p.options;
    params.push_back(j);
  }
  json textures = json::array();
  for (const post::texture_def& t : def->textures)
    textures.push_back({{"name", t.name}, {"default", t.default_path}});
  json passes = json::array();
  for (const post::pass_def& p : def->passes) {
    json j = {{"name", p.name}, {"inputs", p.inputs}};
    j["scale"] = p.viewport_scale ? json("viewport") : json(p.scale);
    passes.push_back(j);
  }
  return {{"path", path}, {"name", def->display_name}, {"category", def->category},
      {"stage", def->stage == post::effect_stage::Scene ? "Scene" : "Final"}, {"description", def->description},
      {"history", def->history}, {"feedback", def->feedback}, {"params", params}, {"textures", textures},
      {"passes", passes}, {"preset_of", fx->base_path()}};
}

} // namespace

void register_postfx_tools(tool_registry& reg) {
  tool_def list;
  list.name = "list_post_effects";
  list.description =
      "Post-processing effects a camera can stack: the built-in library (genie:postfx/...) and the project's own "
      "baked .postfx.json effects, with category, stage (Scene: before tone mapping, Final: after) and description.";
  list.input_schema = {{"type", "object"}, {"properties", json::object()}};
  list.kind = tool_kind::query;
  list.fn = list_effects;
  reg.add(std::move(list));

  tool_def describe;
  describe.name = "describe_post_effect";
  describe.description =
      "Full declaration of one effect (a path from list_post_effects): its parameters (name, size, default, range, "
      "kind, enum options), textures, passes and frame inputs. A preset shows its base with the preset's defaults.";
  describe.input_schema = {{"type", "object"},
      {"properties", {{"path", {{"type", "string"}, {"description", "Effect path, e.g. genie:postfx/crt.postfx.json"}}}}},
      {"required", json::array({"path"})}};
  describe.kind = tool_kind::query;
  describe.fn = describe_effect;
  reg.add(std::move(describe));
}

} // namespace bdg::genie::mcp
