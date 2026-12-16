// MIT License © 2026 Binary Dice Games
/// @file agent_info_component.cpp
#include "src/scene/agent_info_component.hpp"
#include "src/animation/animatable.hpp"

#include "src/metadata/tags.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

bool agent_info_component::read_only() const {
  return get_as<key_t>("agent_access"_key, "Editable"_key).id == "ReadOnly"_key.id;
}

std::vector<std::string> agent_info_component::tags() const {
  return metadata::split_tags(get_as<std::string>("tags"_key, std::string{}));
}

void add_agent_text_fields(dynamic& proto) {
  proto.addField("description"_rkey,
      field{std::string{}, attr<DisplayName>("Description"),
          attr<Description>("What this is and what it is for, written for someone (or an AI agent) who cannot see it."),
          attr<Category>("Agent"), attr<Order>(0), attr<Multiline>(3)});
  proto.addField("tags"_rkey,
      field{std::string{}, attr<DisplayName>("Tags"),
          attr<Description>("Comma-separated classification tags, e.g. theme:pirate, biome:coast."),
          attr<Category>("Agent"), attr<Order>(1)});
  proto.addField("notes"_rkey,
      field{std::string{}, attr<DisplayName>("Notes"),
          attr<Description>("Guidance for whoever edits this: how to use it, constraints, pitfalls."),
          attr<Category>("Agent"), attr<Order>(2), attr<Multiline>(3)});
}

void register_agent_info_component() {
  auto proto = dynamic_ptr{"AgentInfoComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("agent_info"));
  add_agent_text_fields(*proto);
  proto->addField("role"_rkey,
      field{std::string{}, attr<DisplayName>("Role"),
          attr<Description>("Semantic role in the level: spawn_point, goal, hazard, waypoint, zone, decoration, npc, "
                            "camera_anchor ... Free text."),
          attr<Category>("Agent"), attr<Order>(3)});
  proto->addField("agent_access"_rkey,
      field{"Editable"_rkey, attr<DisplayName>("Agent Access"),
          attr<Description>("ReadOnly freezes this object and everything under it against AI agent edits (MCP "
                            "tools refuse); you can still edit it yourself."),
          attr<Enum>(Enum::table{{"Editable", 0}, {"ReadOnly", 1}}), attr<Category>("Agent"), attr<Order>(4)});
  proto->addField("authored_by"_rkey,
      field{"human"_rkey, attr<DisplayName>("Authored By"),
          attr<Description>("Who last wrote the text: a person or an AI agent (so AI text can be reviewed)."),
          attr<Enum>(Enum::table{{"human", 0}, {"ai", 1}}), attr<Category>("Agent"), attr<Order>(5)});
  (*proto)[dynamic::CLASS].addAttribute(attr<NotAnimatable>());
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Agent Info"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Agent"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component"), 20));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Tells an AI agent what this object means (description, tags, role, notes) and can protect "
                        "it from agent edits (Agent Access: ReadOnly)."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<agent_info_component>("genie"_key, "AgentInfoComponent"_key));
}

} // namespace bdg::genie
