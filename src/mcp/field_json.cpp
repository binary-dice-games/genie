// MIT License © 2026 Binary Dice Games
/// @file field_json.cpp
/// @brief Implementation of the bison field <-> JSON bridge.
#include "src/mcp/field_json.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/scene/object_ref.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/game_ui/ui_bindings.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/nested_data.hpp"
#include "src/server/genie_context.hpp"

#include <ui/ui_elements/object_inspector.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>
#include <string_view>
#include <unordered_map>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

const key_t kNs{"genie"};

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

/// @brief Edit distance, for "did you mean" hints.
size_t edit_distance(const std::string& a, const std::string& b) {
  std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
  for (size_t j = 0; j <= b.size(); ++j)
    prev[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    cur[0] = i;
    for (size_t j = 1; j <= b.size(); ++j)
      cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
    std::swap(prev, cur);
  }
  return prev[b.size()];
}

const char* type_name(const field& f) {
  if (f.is<bool>())
    return "bool";
  if (f.is<int32_t>())
    return "int";
  if (f.is<float>())
    return "float";
  if (f.is<std::string>())
    return "string";
  if (f.is<key_t>())
    return "key";
  if (f.is<std::vector<float>>())
    return "float_array";
  if (f.is<std::vector<int32_t>>())
    return "int_array";
  if (f.is<std::vector<bool>>())
    return "bool_array";
  if (f.is<std::vector<uint8_t>>())
    return "bytes";
  if (f.is<dynamic_ptr>())
    return "object";
  return "empty";
}

/// @brief Class an asset path should load as, judged by its extension.
std::optional<key_t> asset_class_for_path(const std::string& path) {
  std::string base = path.substr(0, path.find('#'));
  auto dot = base.rfind('.');
  if (dot == std::string::npos)
    return std::nullopt;
  std::string ext = lower(base.substr(dot + 1));
  if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "tga")
    return key_t{"TextureAsset"};
  if (ext == "atlas")
    return key_t{"AtlasAsset"};
  if (ext == "ttf" || ext == "otf")
    return key_t{"FontAsset"};
  if (ext == "wav" || ext == "mp3" || ext == "ogg" || ext == "flac")
    return key_t{"SoundAsset"};
  if (ext == "ogv")
    return key_t{"VideoAsset"};
  return std::nullopt;
}

/// @brief Whether a field the Inspector draws itself (`Hidden`) is still one
///        a tool can set.
bool settable_by_tools(const field& proto) {
  return proto.findAttribute<AssetRef>() || proto.findAttribute<ObjectRef>() || proto.findAttribute<NestedData>();
}

constexpr std::string_view kBindingSuffix = "_binding";

bool is_binding_name(const std::string& name) {
  return name.size() > kBindingSuffix.size() && name.ends_with(kBindingSuffix);
}

json nested_field_json(const field& f);

/// @brief A nested object as plain JSON: an array when its entries are
///        numbered 0..n-1 (by number or by name), else an object.
json nested_json(const dynamic& d) {
  std::vector<std::pair<std::string, const field*>> entries;
  bool numbered = true;
  d.forEach([&](key_t k, const field& f) {
    if (k == dynamic::CLASS || k == dynamic::PARENT || k == dynamic::NAMESPACE)
      return;
    if (f.is<dynamic_ptr>() && !f.as<dynamic_ptr>())
      return; // how a list marks an entry removed at its end
    entries.emplace_back(codec_key_name(k), &f);
  });
  const std::size_t n = entries.size();
  json by_index = json::array();
  for (std::size_t i = 0; i < n && numbered; ++i) {
    const field* entry = d.findField(key_t{static_cast<hash_t>(i)});
    if (!entry)
      entry = d.findField(key_t{std::to_string(i)});
    numbered = entry != nullptr;
    if (entry)
      by_index.push_back(nested_field_json(*entry));
  }
  if (numbered && n > 0)
    return by_index;
  json out = json::object();
  for (const auto& [name, f] : entries)
    out[name] = nested_field_json(*f);
  return out;
}

json nested_field_json(const field& f) {
  if (f.is<dynamic_ptr>())
    return f.as<dynamic_ptr>() ? nested_json(*f.as<dynamic_ptr>()) : json(nullptr);
  if (f.is<key_t>()) {
    // Tagged: a plain string or number would come back as another type.
    if (auto name = lookup_registered_key_name(f.as<key_t>().id))
      return {{"key", *name}};
    return {{"object", f.as<key_t>().id}};
  }
  return field_to_json(f, nullptr);
}

} // namespace

std::string key_name(key_t k) {
  if (auto n = lookup_registered_key_name(k.id))
    return *n;
  char buf[16];
  std::snprintf(buf, sizeof buf, "#%08x", static_cast<unsigned>(k.id));
  return buf;
}

key_t make_key(const std::string& name) {
  register_key_name(hash(name.c_str()), name);
  return key_t{name};
}

dynamic_ptr find_prototype(key_t ns, key_t klass) {
  auto lp = dynamic::getRegistry().rlock();
  // dynamic_ptr{} allocates an empty object rather than being null, so the
  // "not found" results are spelled out.
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end())
    return dynamic_ptr{nullptr};
  auto cls_it = ns_it->second.find(klass);
  return cls_it != ns_it->second.end() ? cls_it->second : dynamic_ptr{nullptr};
}

std::vector<reflected_field> reflect_class(key_t klass, bool include_hidden) {
  std::vector<key_t> order;
  std::unordered_map<key_t, const field*, key_t, key_t> by_key;
  for (key_t cur = klass; cur.id != 0U;) {
    auto proto = find_prototype(kNs, cur);
    if (!proto)
      break;
    proto->forEach([&](key_t fk, const field& f) {
      if (fk == dynamic::CLASS || fk == dynamic::PARENT || fk == dynamic::NAMESPACE)
        return;
      if (!by_key.count(fk))
        order.push_back(fk);
      by_key.emplace(fk, &f); // most-derived (visited first) wins
    });
    cur = proto->as<key_t>(dynamic::PARENT);
  }
  std::vector<std::pair<int32_t, reflected_field>> sorted;
  for (key_t fk : order) {
    const field* f = by_key[fk];
    if (!include_hidden && ((f->findAttribute<Hidden>() && !settable_by_tools(*f)) || f->findAttribute<Obsolete>()))
      continue;
    int32_t prio = 0;
    if (const auto* o = f->findAttribute<Order>())
      prio = o->priority();
    sorted.push_back({prio, reflected_field{fk, f}});
  }
  std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<reflected_field> out;
  for (auto& p : sorted)
    out.push_back(p.second);
  return out;
}

bool class_descends_from(key_t klass, key_t base) {
  for (key_t cur = klass; cur.id != 0U;) {
    if (cur == base)
      return true;
    auto proto = find_prototype(kNs, cur);
    if (!proto)
      return false;
    cur = proto->as<key_t>(dynamic::PARENT);
  }
  return false;
}

std::optional<key_t> resolve_class(const std::string& name) {
  if (find_prototype(kNs, key_t{name}))
    return key_t{name};
  const std::string wanted = lower(name);
  std::optional<key_t> found;
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(kNs);
  if (ns_it == lp->end())
    return std::nullopt;
  for (const auto& [k, proto] : ns_it->second) {
    const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>();
    if ((dn && lower(dn->name()) == wanted) || lower(key_name(k)) == wanted) {
      found = k;
      break;
    }
  }
  return found;
}

json describe_class(key_t klass, bool include_hidden) {
  json out;
  auto proto = find_prototype(kNs, klass);
  out["class"] = key_name(klass);
  if (!proto)
    return out;
  const field& cf = (*proto)[dynamic::CLASS];
  if (const auto* dn = cf.findAttribute<DisplayName>())
    out["display_name"] = dn->name();
  if (const auto* cat = cf.findAttribute<Category>())
    out["category"] = cat->name();
  if (const auto* d = cf.findAttribute<Description>())
    out["description"] = d->text();
  out["parent"] = key_name(proto->as<key_t>(dynamic::PARENT));

  json fields = json::array();
  for (const auto& rf : reflect_class(klass, include_hidden)) {
    const field& pf = *rf.proto;
    json f = {{"name", key_name(rf.key)}, {"type", type_name(pf)}};
    if (const auto* dn = pf.findAttribute<DisplayName>())
      f["display_name"] = dn->name();
    if (const auto* d = pf.findAttribute<Description>())
      f["description"] = d->text();
    if (const auto* r = pf.findAttribute<Range>())
      f["range"] = {r->min(), r->max()};
    if (const auto* e = pf.findAttribute<Enum>()) {
      json names = json::array();
      for (const auto& [n, v] : e->entries())
        names.push_back(n);
      f["enum"] = names;
    }
    if (pf.findAttribute<wish::Angle>())
      f["unit"] = "radians";
    if (pf.findAttribute<ColorField>())
      f["color"] = true;
    if (pf.findAttribute<DropTarget>() || pf.findAttribute<AssetRef>())
      f["asset_reference"] = true;
    if (pf.findAttribute<ObjectRef>())
      f["object_ref"] = true;
    if (const auto* nested = pf.findAttribute<NestedData>())
      f["type"] = nested->get_shape() == NestedData::shape::dict ? "dict" : "list";
    if (pf.findAttribute<Hidden>() && !settable_by_tools(pf))
      f["hidden"] = true;
    f["default"] = field_to_json(pf, &pf);
    fields.push_back(std::move(f));
  }
  out["fields"] = std::move(fields);

  json methods = json::array();
  for (key_t cur = klass; cur.id != 0U;) {
    auto p = find_prototype(kNs, cur);
    if (!p)
      break;
    p->forEachMethod([&](key_t mk, const method&) { methods.push_back(key_name(mk)); });
    cur = p->as<key_t>(dynamic::PARENT);
  }
  out["methods"] = std::move(methods);
  return out;
}

json field_to_json(const field& value, const field* proto) {
  if (value.is<bool>())
    return value.as<bool>();
  if (value.is<int32_t>()) {
    const int32_t v = value.as<int32_t>();
    if (proto) {
      if (const auto* e = proto->findAttribute<Enum>())
        return e->format(v);
      if (const auto* ef = proto->findAttribute<EnumFlags>())
        return ef->format(v);
    }
    return v;
  }
  if (value.is<float>())
    return value.as<float>();
  if (value.is<std::string>())
    return value.as<std::string>();
  if (value.is<key_t>()) {
    if (proto && proto->findAttribute<ObjectRef>())
      return value.as<key_t>().id; // an object id, as every tool reports it
    return key_name(value.as<key_t>());
  }
  if (value.is<hash_t>())
    return value.as<hash_t>();
  if (value.is<std::vector<float>>())
    return value.as<std::vector<float>>();
  if (value.is<std::vector<int32_t>>())
    return value.as<std::vector<int32_t>>();
  if (value.is<std::vector<bool>>()) {
    json arr = json::array();
    for (bool b : value.as<std::vector<bool>>())
      arr.push_back(b);
    return arr;
  }
  if (value.is<std::vector<uint8_t>>())
    return "<" + std::to_string(value.as<std::vector<uint8_t>>().size()) + " bytes>";
  if (value.is<dynamic_ptr>()) {
    const auto& p = value.as<dynamic_ptr>();
    if (const auto* nested = proto ? proto->findAttribute<NestedData>() : nullptr) {
      json out = p ? nested_json(*p) : json::object();
      if (nested->get_shape() != NestedData::shape::dict && out.empty())
        return json::array();
      return out;
    }
    if (!p)
      return nullptr;
    if (const auto* path = p->findField<std::string>("path"_key); path && !path->empty())
      return json{{"asset", *path}};
    if (const auto* name = p->findField<std::string>("name"_key); name && !name->empty())
      return json{{"asset", *name}};
    return "<object>";
  }
  return nullptr;
}

json fields_to_json(const dynamic& target, key_t klass, bool include_hidden) {
  json out = json::object();
  for (const auto& rf : reflect_class(klass, include_hidden)) {
    const field* live = target.findField(rf.key);
    out[key_name(rf.key)] = field_to_json(live ? *live : *rf.proto, rf.proto);
  }
  target.forEach([&](key_t k, const field& f) {
    const std::string name = key_name(k);
    if (is_binding_name(name) && f.is<std::string>() && !f.as<std::string>().empty())
      out[name] = f.as<std::string>();
  });
  return out;
}

namespace {

[[noreturn]] void bad(const std::string& name, const std::string& why) {
  throw tool_error("invalid_argument", "field '" + name + "': " + why);
}

float number(const std::string& name, const json& v) {
  if (!v.is_number())
    bad(name, "expected a number");
  return v.get<float>();
}

void check_range(const std::string& name, const field& proto, double v) {
  if (const auto* r = proto.findAttribute<Range>())
    if (v < r->min() || v > r->max())
      throw tool_error(
          "out_of_range",
          "field '" + name + "': " + std::to_string(v) + " is outside [" + std::to_string(r->min()) + ", " +
              std::to_string(r->max()) + "]");
}

/// @brief "#RRGGBB" / "#RRGGBBAA" -> 4 floats; empty on a bad string.
std::vector<float> parse_hex_color(const std::string& s) {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#')
    return {};
  std::vector<float> out;
  for (size_t i = 1; i + 1 < s.size() + 1; i += 2) {
    unsigned v = 0;
    if (std::sscanf(s.substr(i, 2).c_str(), "%2x", &v) != 1)
      return {};
    out.push_back(static_cast<float>(v) / 255.0f);
  }
  if (out.size() == 3)
    out.push_back(1.0f);
  return out;
}

field nested_value(const std::string& name, const json& value, const field* current, bool vectors);

/// @brief A nested object from a JSON object, or a list from a JSON array.
dynamic_ptr nested_object(const std::string& name, const json& value, bool named_list, bool vectors) {
  auto out = std::make_shared<dynamic>();
  if (value.is_array()) {
    for (std::size_t i = 0; i < value.size(); ++i) {
      const key_t k = named_list ? key_t{std::to_string(i)} : key_t{static_cast<hash_t>(i)};
      (*out)[k] = nested_value(name + "." + std::to_string(i), value[i], nullptr, vectors);
    }
  } else {
    for (const auto& [entry, v] : value.items())
      (*out)[codec_parse_key(entry)] = nested_value(name + "." + entry, v, nullptr, vectors);
  }
  return dynamic_ptr{out};
}

/// @brief One value inside a nested field. There is no prototype to go by:
///        the type is @p current's when there is one, else the JSON's (an
///        array of numbers is a float vector, any other a list).
field nested_value(const std::string& name, const json& value, const field* current, bool vectors) {
  if (value.is_boolean())
    return field{value.get<bool>()};
  if (value.is_string())
    return field{value.get<std::string>()};
  if (value.is_number()) {
    if (vectors || (current && current->is<std::vector<float>>()))
      return field{std::vector<float>{value.get<float>()}};
    if (value.is_number_float() || (current && current->is<float>()))
      return field{value.get<float>()};
    return field{value.get<int32_t>()};
  }
  if (value.is_array()) {
    const bool numbers =
        !value.empty() && std::all_of(value.begin(), value.end(), [](const json& e) { return e.is_number(); });
    if (numbers)
      return field{value.get<std::vector<float>>()};
    return field{nested_object(name, value, false, vectors)};
  }
  if (value.is_object()) {
    if (value.size() == 1 && value.contains("object") && value["object"].is_number_unsigned())
      return field{key_t{value["object"].get<hash_t>()}};
    if (value.size() == 1 && value.contains("key") && value["key"].is_string())
      return field{make_key(value["key"].get<std::string>())};
    return field{nested_object(name, value, false, vectors)};
  }
  bad(name, "null is not a value; set the whole list or dict without the entry instead");
}

} // namespace

void json_to_nested_wrapper(const reflected_field& rf, const std::string& path, const field* current,
    const json& value, dynamic& out) {
  const auto* nested = rf.proto->findAttribute<NestedData>();
  if (!nested)
    throw tool_error("invalid_argument", "field '" + key_name(rf.key) + "' has no entries to set",
        "only fields of type \"list\" or \"dict\" take a dotted path");
  std::vector<std::string> steps;
  for (std::size_t at = path.find('.'); at != std::string::npos;) {
    const std::size_t next = path.find('.', at + 1);
    steps.push_back(path.substr(at + 1, next == std::string::npos ? next : next - at - 1));
    if (steps.back().empty())
      bad(path, "empty step in the path");
    at = next;
  }
  dynamic_ptr root = current && current->is<dynamic_ptr>() && current->as<dynamic_ptr>()
      ? current->as<dynamic_ptr>()->clone_ptr()
      : dynamic_ptr{std::make_shared<dynamic>()};
  dynamic* at = root.get();
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const std::string& step = steps[i];
    const bool index = step.size() < 6 && std::all_of(step.begin(), step.end(), [](unsigned char c) { return std::isdigit(c); });
    key_t k = index ? key_t{static_cast<hash_t>(std::stoul(step))} : codec_parse_key(step);
    if (index) {
      const key_t named{step};
      const bool root_list = i == 0 && nested->get_shape() != NestedData::shape::dict;
      if (at->findField(named) || (root_list && nested->get_shape() == NestedData::shape::named_list))
        k = named;
      if (root_list) {
        // Lists stay without holes: replace an entry or append one.
        const std::size_t count = field_to_json(field{root}, rf.proto).size();
        if (std::stoul(step) > count)
          throw tool_error("out_of_range", "field '" + path + "': the list has " + std::to_string(count) + " entries",
              "index " + std::to_string(count) + " appends one");
      }
    }
    const field* old = at->findField(k);
    if (i + 1 == steps.size()) {
      (*at)[k] = nested_value(path, value, old, nested->vectors());
      break;
    }
    if (old && !old->is<dynamic_ptr>())
      bad(path, "'" + step + "' is a single value, not a list or dict");
    if (!old || !old->as<dynamic_ptr>())
      (*at)[k] = dynamic_ptr{std::make_shared<dynamic>()};
    at = (*at)[k].as<dynamic_ptr>().get();
  }
  out[rf.key] = root;
}

bool json_to_binding_wrapper(
    const std::vector<reflected_field>& fields, const std::string& name, const json& value, dynamic& out) {
  if (!is_binding_name(name))
    return false;
  const std::string bound = name.substr(0, name.size() - kBindingSuffix.size());
  const auto rf =
      std::find_if(fields.begin(), fields.end(), [&](const reflected_field& f) { return key_name(f.key) == bound; });
  if (rf == fields.end())
    return false;
  if (rf->proto->is<dynamic_ptr>())
    bad(name, "a list, dict or asset cannot be bound");
  if (!value.is_string())
    bad(name, "expected a string such as \"{{settings:audio.music_volume}}\"");
  const auto text = value.get<std::string>();
  if (!text.empty() && !parse_ui_binding(text))
    throw tool_error("invalid_argument", "field '" + name + "': '" + text + "' is not a binding source",
        "use \"{{settings:<key>}}\", \"{{storage:<key>}}\", \"{{engine:<name>}}\", \"{{loading:progress}}\" or "
        "\"{{scene|global|self:<path>.<Component>.<field>}}\"");
  out[make_key(name)] = text;
  return true;
}

void json_to_field_wrapper(context& ctx, key_t key, const std::string& name, const field& proto, const json& value, dynamic& out) {
  if (proto.is<bool>()) {
    if (!value.is_boolean())
      bad(name, "expected true or false");
    out[key] = value.get<bool>();
  } else if (proto.is<int32_t>()) {
    if (value.is_string()) {
      const auto s = value.get<std::string>();
      try {
        if (const auto* e = proto.findAttribute<Enum>())
          out[key] = e->parse(s);
        else if (const auto* ef = proto.findAttribute<EnumFlags>())
          out[key] = ef->parse(s);
        else
          bad(name, "expected an integer");
      } catch (const tool_error&) {
        throw;
      } catch (const std::exception&) {
        std::string options;
        if (const auto* e = proto.findAttribute<Enum>())
          for (const auto& [n, v] : e->entries())
            options += (options.empty() ? "" : ", ") + n;
        throw tool_error("invalid_argument", "field '" + name + "': unknown value '" + s + "'", "valid values: " + options);
      }
    } else if (value.is_number_integer()) {
      check_range(name, proto, value.get<double>());
      out[key] = value.get<int32_t>();
    } else {
      bad(name, "expected an integer or an enum name");
    }
  } else if (proto.is<float>()) {
    const float f = number(name, value);
    check_range(name, proto, f);
    out[key] = f;
  } else if (proto.is<std::string>()) {
    if (!value.is_string())
      bad(name, "expected a string");
    out[key] = value.get<std::string>();
  } else if (proto.is<key_t>()) {
    if (value.is_string())
      out[key] = make_key(value.get<std::string>());
    else if (value.is_number_unsigned())
      out[key] = key_t{value.get<hash_t>()};
    else
      bad(name, "expected a name");
  } else if (proto.is<std::vector<float>>()) {
    if (value.is_string()) {
      auto c = parse_hex_color(value.get<std::string>());
      if (c.empty())
        bad(name, "expected an array of numbers or a \"#RRGGBB[AA]\" color");
      out[key] = std::move(c);
    } else if (value.is_array()) {
      std::vector<float> v;
      for (const auto& e : value)
        v.push_back(number(name, e));
      out[key] = std::move(v);
    } else {
      bad(name, "expected an array of numbers");
    }
  } else if (proto.is<std::vector<int32_t>>()) {
    if (!value.is_array())
      bad(name, "expected an array of integers");
    std::vector<int32_t> v;
    for (const auto& e : value) {
      if (!e.is_number_integer())
        bad(name, "expected integers");
      v.push_back(e.get<int32_t>());
    }
    out[key] = std::move(v);
  } else if (const auto* nested = proto.findAttribute<NestedData>(); nested && proto.is<dynamic_ptr>()) {
    const bool dict = nested->get_shape() == NestedData::shape::dict;
    if (dict ? !value.is_object() : !value.is_array())
      bad(name, dict ? "expected an object of values by name" : "expected an array of entries");
    out[key] = nested_object(name, value, nested->get_shape() == NestedData::shape::named_list, nested->vectors());
  } else if (proto.is<dynamic_ptr>()) {
    if (value.is_null()) {
      out[key] = dynamic_ptr{nullptr};
      return;
    }
    if (!proto.findAttribute<DropTarget>())
      bad(name, "this nested object is the engine's own and cannot be set with a tool");
    if (!value.is_string())
      bad(name, "expected an asset path string");
    const auto path = value.get<std::string>();
    auto klass = asset_class_for_path(path);
    if (!klass)
      bad(name, "cannot tell the asset type of '" + path + "' from its extension");
    if (!ctx.asset_manager)
      bad(name, "no asset manager");
    asset_ptr a;
    try {
      a = ctx.asset_manager->load(path.substr(0, path.find('#')), *klass);
    } catch (const std::exception& e) {
      bad(name, std::string("cannot load asset '") + path + "': " + e.what());
    }
    out[key] = dynamic_ptr{std::static_pointer_cast<dynamic>(a)};
  } else {
    bad(name, "this field type cannot be set with a tool");
  }
}

std::string suggest_fields(const std::vector<reflected_field>& fields, const std::string& wanted) {
  std::vector<std::pair<size_t, std::string>> scored;
  for (const auto& f : fields) {
    auto n = key_name(f.key);
    scored.push_back({edit_distance(lower(n), lower(wanted)), n});
  }
  std::sort(scored.begin(), scored.end());
  std::string out = "valid fields: ";
  for (size_t i = 0; i < scored.size() && i < 8; ++i)
    out += (i ? ", " : "") + scored[i].second;
  return out;
}

} // namespace bdg::genie::mcp
