// MIT License © 2026 Binary Dice Games
/// @file animation_data.cpp
#include "src/animation/animation_data.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;
using json = nlohmann::ordered_json;

namespace {

constexpr std::array<const char*, 6> kTypeNames{"float", "int", "vector", "bool", "string", "key"};
constexpr std::array<const char*, 6> kInterpNames{"Step", "Linear", "EaseIn", "EaseOut", "EaseInOut", "Bezier"};
constexpr char kMagic[4] = {'G', 'A', 'N', 'M'};
constexpr size_t kHeaderBytes = 12; // magic, version, payload size

[[noreturn]] void fail(const std::string& what) {
  throw std::runtime_error("animation: " + what);
}

std::string key_text(key_t k) {
  if (auto name = lookup_registered_key_name(k.id))
    return *name;
  return "#" + std::to_string(k.id);
}

/// @brief @p v as the shortest decimal that reads back to the same float.
double tidy(float v) {
  char buffer[48];
  auto end = std::to_chars(buffer, buffer + sizeof(buffer) - 1, v).ptr;
  *end = '\0';
  return std::strtod(buffer, nullptr);
}

bool segment_matches(
    const anim_group& g,
    const std::vector<std::string>& target,
    const std::string& component) {
  return g.target == target && g.component == component;
}

} // namespace

// ── Types ────────────────────────────────────────────────────────────────────

const char* anim_type_name(anim_type type) {
  return kTypeNames[static_cast<size_t>(type)];
}

std::optional<anim_type> anim_type_from_name(const std::string& name) {
  for (size_t i = 0; i < kTypeNames.size(); ++i)
    if (name == kTypeNames[i])
      return static_cast<anim_type>(i);
  return std::nullopt;
}

const char* anim_interp_name(anim_interp interp) {
  return kInterpNames[static_cast<size_t>(interp)];
}

std::optional<anim_interp> anim_interp_from_name(const std::string& name) {
  for (size_t i = 0; i < kInterpNames.size(); ++i)
    if (name == kInterpNames[i])
      return static_cast<anim_interp>(i);
  return std::nullopt;
}

bool anim_value_matches(const anim_value& value, anim_type type) {
  switch (type) {
    case anim_type::Float: return std::holds_alternative<float>(value);
    case anim_type::Int: return std::holds_alternative<int32_t>(value);
    case anim_type::Vector: return std::holds_alternative<std::vector<float>>(value);
    case anim_type::Bool: return std::holds_alternative<bool>(value);
    case anim_type::String: return std::holds_alternative<std::string>(value);
    case anim_type::Key: return std::holds_alternative<key_t>(value) || std::holds_alternative<int32_t>(value);
  }
  return false;
}

std::optional<anim_type> anim_type_of_value(const field& value) {
  if (value.is<float>())
    return anim_type::Float;
  if (value.is<int32_t>())
    return anim_type::Int;
  if (value.is<std::vector<float>>())
    return anim_type::Vector;
  if (value.is<bool>())
    return anim_type::Bool;
  if (value.is<std::string>())
    return anim_type::String;
  if (value.is<key_t>())
    return anim_type::Key;
  return std::nullopt;
}

field anim_value_to_field(const anim_value& value) {
  return std::visit([](const auto& v) { return field{v}; }, value);
}

std::optional<anim_value> anim_value_from_field(const field& f, anim_type type) {
  switch (type) {
    case anim_type::Float:
      if (f.is<float>())
        return anim_value{f.get_as<float>()};
      if (f.is<int32_t>())
        return anim_value{static_cast<float>(f.get_as<int32_t>())};
      break;
    case anim_type::Int:
      if (f.is<int32_t>())
        return anim_value{f.get_as<int32_t>()};
      break;
    case anim_type::Vector:
      if (f.is<std::vector<float>>())
        return anim_value{f.get_as<std::vector<float>>()};
      break;
    case anim_type::Bool:
      if (f.is<bool>())
        return anim_value{f.get_as<bool>()};
      break;
    case anim_type::String:
      if (f.is<std::string>())
        return anim_value{f.get_as<std::string>()};
      break;
    case anim_type::Key:
      if (f.is<key_t>())
        return anim_value{f.get_as<key_t>()};
      if (f.is<int32_t>())
        return anim_value{f.get_as<int32_t>()};
      break;
  }
  return std::nullopt;
}

// ── Model editing ────────────────────────────────────────────────────────────

anim_track* anim_group::find_track(const std::string& field_name) {
  for (auto& t : tracks)
    if (t.field == field_name)
      return &t;
  return nullptr;
}

anim_group* anim_clip::find_group(const std::vector<std::string>& target, const std::string& component) {
  for (auto& g : groups)
    if (segment_matches(g, target, component))
      return &g;
  return nullptr;
}

anim_clip* animation_data::find(const std::string& name) {
  for (auto& c : clips)
    if (c.name == name)
      return &c;
  return nullptr;
}

const anim_clip* animation_data::find(const std::string& name) const {
  return const_cast<animation_data*>(this)->find(name);
}

bool animation_data::add_clip(const std::string& name) {
  if (name.empty() || find(name))
    return false;
  anim_clip clip;
  clip.name = name;
  clips.push_back(std::move(clip));
  return true;
}

bool animation_data::remove_clip(const std::string& name) {
  return std::erase_if(clips, [&](const anim_clip& c) { return c.name == name; }) > 0;
}

bool animation_data::rename_clip(const std::string& from, const std::string& to) {
  anim_clip* clip = find(from);
  if (!clip || to.empty() || find(to))
    return false;
  clip->name = to;
  return true;
}

bool animation_data::set_key(
    const std::string& clip_name,
    const std::vector<std::string>& target,
    const std::string& component,
    const std::string& field_name,
    anim_type type,
    anim_key key) {
  anim_clip* clip = find(clip_name);
  if (!clip || key.frame < 0 || field_name.empty() || !anim_value_matches(key.value, type))
    return false;
  anim_group* group = clip->find_group(target, component);
  if (group) {
    if (anim_track* existing = group->find_track(field_name); existing && existing->type != type)
      return false;
  } else {
    clip->groups.push_back(anim_group{target, component, {}});
    group = &clip->groups.back();
  }
  anim_track* track = group->find_track(field_name);
  if (!track) {
    group->tracks.push_back(anim_track{field_name, type, {}});
    track = &group->tracks.back();
  }
  auto it = std::lower_bound(track->keys.begin(), track->keys.end(), key.frame,
      [](const anim_key& k, int32_t frame) { return k.frame < frame; });
  if (it != track->keys.end() && it->frame == key.frame)
    *it = std::move(key);
  else
    track->keys.insert(it, std::move(key));
  return true;
}

bool animation_data::remove_key(
    const std::string& clip_name,
    const std::vector<std::string>& target,
    const std::string& component,
    const std::string& field_name,
    int32_t frame) {
  anim_clip* clip = find(clip_name);
  anim_group* group = clip ? clip->find_group(target, component) : nullptr;
  anim_track* track = group ? group->find_track(field_name) : nullptr;
  if (!track || std::erase_if(track->keys, [&](const anim_key& k) { return k.frame == frame; }) == 0)
    return false;
  if (track->keys.empty())
    remove_track(clip_name, target, component, field_name);
  return true;
}

bool animation_data::remove_track(
    const std::string& clip_name,
    const std::vector<std::string>& target,
    const std::string& component,
    const std::string& field_name) {
  anim_clip* clip = find(clip_name);
  anim_group* group = clip ? clip->find_group(target, component) : nullptr;
  if (!group || std::erase_if(group->tracks, [&](const anim_track& t) { return t.field == field_name; }) == 0)
    return false;
  if (group->tracks.empty())
    remove_group(clip_name, target, component);
  return true;
}

bool animation_data::remove_group(
    const std::string& clip_name,
    const std::vector<std::string>& target,
    const std::string& component) {
  anim_clip* clip = find(clip_name);
  return clip &&
      std::erase_if(clip->groups, [&](const anim_group& g) { return segment_matches(g, target, component); }) > 0;
}

// ── Sampling ─────────────────────────────────────────────────────────────────

float anim_ease(const anim_key& key, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  switch (key.interp) {
    case anim_interp::Step: return 0.0f;
    case anim_interp::Linear: return t;
    case anim_interp::EaseIn: return t * t;
    case anim_interp::EaseOut: return 1.0f - (1.0f - t) * (1.0f - t);
    case anim_interp::EaseInOut: return t * t * (3.0f - 2.0f * t);
    case anim_interp::Bezier: break;
  }
  // CSS cubic-bezier: find the parameter whose x is t (x is monotonic for
  // control x values in 0..1), then return its y.
  auto cubic = [](float a, float b, float u) {
    const float v = 1.0f - u;
    return 3.0f * v * v * u * a + 3.0f * v * u * u * b + u * u * u;
  };
  const float x1 = std::clamp(key.bezier[0], 0.0f, 1.0f);
  const float x2 = std::clamp(key.bezier[2], 0.0f, 1.0f);
  float lo = 0.0f;
  float hi = 1.0f;
  for (int i = 0; i < 24; ++i) {
    const float mid = 0.5f * (lo + hi);
    (cubic(x1, x2, mid) < t ? lo : hi) = mid;
  }
  return cubic(key.bezier[1], key.bezier[3], 0.5f * (lo + hi));
}

namespace {

/// @brief Interpolate by an already-eased @p w, or nullopt for a pair that
///        cannot be interpolated.
std::optional<anim_value> mix(const anim_value& a, const anim_value& b, float w, bool angle) {
  if (const auto* fa = std::get_if<float>(&a)) {
    if (const auto* fb = std::get_if<float>(&b)) {
      float delta = *fb - *fa;
      if (angle)
        delta = std::remainder(delta, 6.28318530717958647692f);
      return anim_value{*fa + delta * w};
    }
  } else if (const auto* ia = std::get_if<int32_t>(&a)) {
    if (const auto* ib = std::get_if<int32_t>(&b))
      return anim_value{static_cast<int32_t>(std::lround(*ia + (static_cast<double>(*ib) - *ia) * w))};
  } else if (const auto* va = std::get_if<std::vector<float>>(&a)) {
    const auto* vb = std::get_if<std::vector<float>>(&b);
    if (vb && vb->size() == va->size()) {
      std::vector<float> out(va->size());
      for (size_t i = 0; i < out.size(); ++i)
        out[i] = (*va)[i] + ((*vb)[i] - (*va)[i]) * w;
      return anim_value{std::move(out)};
    }
  }
  return std::nullopt;
}

} // namespace

std::optional<anim_value> sample_track(const anim_track& track, float frame) {
  if (track.keys.empty())
    return std::nullopt;
  auto next = std::upper_bound(track.keys.begin(), track.keys.end(), frame,
      [](float f, const anim_key& k) { return f < static_cast<float>(k.frame); });
  if (next == track.keys.begin())
    return next->value;
  const anim_key& prev = *(next - 1);
  if (next == track.keys.end() || prev.interp == anim_interp::Step || track.type == anim_type::Key)
    return prev.value;
  const float t = (frame - static_cast<float>(prev.frame)) / static_cast<float>(next->frame - prev.frame);
  if (auto mixed = mix(prev.value, next->value, anim_ease(prev, t), false))
    return mixed;
  return prev.value;
}

anim_value blend_anim_values(const anim_value& from, const anim_value& to, float weight, bool angle) {
  if (weight <= 0.0f)
    return from;
  if (weight >= 1.0f)
    return to;
  if (auto mixed = mix(from, to, weight, angle))
    return *mixed;
  return weight < 0.5f ? from : to;
}

// ── JSON source ──────────────────────────────────────────────────────────────

namespace {

json value_to_json(const anim_value& value) {
  return std::visit(
      [](const auto& v) -> json {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, float>) {
          return tidy(v);
        } else if constexpr (std::is_same_v<T, std::vector<float>>) {
          json out = json::array();
          for (float f : v)
            out.push_back(tidy(f));
          return out;
        } else if constexpr (std::is_same_v<T, key_t>) {
          return key_text(v);
        } else {
          return v;
        }
      },
      value);
}

std::optional<anim_value> value_from_json(const json& j, anim_type type) {
  switch (type) {
    case anim_type::Float:
      if (j.is_number())
        return anim_value{j.get<float>()};
      break;
    case anim_type::Int:
      if (j.is_number_integer())
        return anim_value{j.get<int32_t>()};
      break;
    case anim_type::Vector:
      if (j.is_array()) {
        std::vector<float> v;
        for (const auto& e : j) {
          if (!e.is_number())
            return std::nullopt;
          v.push_back(e.get<float>());
        }
        return anim_value{std::move(v)};
      }
      break;
    case anim_type::Bool:
      if (j.is_boolean())
        return anim_value{j.get<bool>()};
      break;
    case anim_type::String:
      if (j.is_string())
        return anim_value{j.get<std::string>()};
      break;
    case anim_type::Key:
      if (j.is_number_integer())
        return anim_value{j.get<int32_t>()};
      if (j.is_string()) {
        const std::string name = j.get<std::string>();
        if (!name.empty() && name[0] == '#')
          return anim_value{key_t{static_cast<hash_t>(std::stoul(name.substr(1)))}};
        register_key_name(hash(name.c_str()), name);
        return anim_value{key_t{name}};
      }
      break;
  }
  return std::nullopt;
}

/// @brief Cross-checks shared by both parsers.
void validate(const animation_data& data) {
  for (size_t i = 0; i < data.clips.size(); ++i) {
    const anim_clip& clip = data.clips[i];
    const std::string where = "animation \"" + clip.name + "\"";
    if (clip.name.empty())
      fail("an animation has no name");
    for (size_t j = 0; j < i; ++j)
      if (data.clips[j].name == clip.name)
        fail("duplicate animation name \"" + clip.name + "\"");
    if (!(clip.frame_rate > 0.0f))
      fail(where + ": frame_rate must be positive");
    if (clip.duration < 0)
      fail(where + ": duration must not be negative");
    for (const anim_group& group : clip.groups) {
      for (const anim_track& track : group.tracks) {
        const std::string at = where + ", track \"" + track.field + "\"";
        if (track.field.empty())
          fail(where + ": a track has no field name");
        int32_t last = -1;
        for (const anim_key& key : track.keys) {
          const std::string key_at = at + ", frame " + std::to_string(key.frame);
          if (key.frame < 0)
            fail(key_at + ": negative frame");
          if (key.frame <= last)
            fail(key_at + ": keys must be in frame order, one per frame");
          if (!anim_value_matches(key.value, track.type))
            fail(key_at + ": value does not match type " + anim_type_name(track.type));
          last = key.frame;
        }
      }
    }
  }
}

} // namespace

std::string animation_to_json(const animation_data& data) {
  json root;
  root["version"] = kAnimationFormatVersion;
  root["animations"] = json::array();
  for (const anim_clip& clip : data.clips) {
    json c;
    c["name"] = clip.name;
    c["frame_rate"] = tidy(clip.frame_rate);
    c["duration"] = clip.duration;
    c["loop"] = clip.loop;
    c["groups"] = json::array();
    for (const anim_group& group : clip.groups) {
      json g;
      g["target"] = group.target;
      g["component"] = group.component;
      g["tracks"] = json::array();
      for (const anim_track& track : group.tracks) {
        json t;
        t["field"] = track.field;
        t["type"] = anim_type_name(track.type);
        t["keys"] = json::array();
        for (const anim_key& key : track.keys) {
          json k;
          k["frame"] = key.frame;
          k["value"] = value_to_json(key.value);
          k["interp"] = anim_interp_name(key.interp);
          if (key.interp == anim_interp::Bezier) {
            json b = json::array();
            for (float f : key.bezier)
              b.push_back(tidy(f));
            k["bezier"] = b;
          }
          t["keys"].push_back(std::move(k));
        }
        g["tracks"].push_back(std::move(t));
      }
      c["groups"].push_back(std::move(g));
    }
    root["animations"].push_back(std::move(c));
  }
  return root.dump(2) + "\n";
}

animation_data animation_from_json(const std::string& text) {
  animation_data data;
  try {
    const json root = json::parse(text);
    if (root.at("version").get<uint32_t>() != kAnimationFormatVersion)
      fail("unsupported version");
    for (const json& c : root.at("animations")) {
      anim_clip clip;
      clip.name = c.at("name").get<std::string>();
      clip.frame_rate = c.value("frame_rate", 30.0f);
      clip.duration = c.value("duration", 30);
      clip.loop = c.value("loop", true);
      for (const json& g : c.value("groups", json::array())) {
        anim_group group;
        group.target = g.value("target", std::vector<std::string>{});
        group.component = g.value("component", std::string{});
        for (const json& t : g.value("tracks", json::array())) {
          anim_track track;
          track.field = t.at("field").get<std::string>();
          const std::string at = "animation \"" + clip.name + "\", track \"" + track.field + "\"";
          const auto type = anim_type_from_name(t.at("type").get<std::string>());
          if (!type)
            fail(at + ": unknown type");
          track.type = *type;
          for (const json& k : t.value("keys", json::array())) {
            anim_key key;
            key.frame = k.at("frame").get<int32_t>();
            const std::string key_at = at + ", frame " + std::to_string(key.frame);
            auto value = value_from_json(k.at("value"), track.type);
            if (!value)
              fail(key_at + ": value does not match type " + anim_type_name(track.type));
            key.value = std::move(*value);
            const auto interp = anim_interp_from_name(k.value("interp", std::string{"Linear"}));
            if (!interp)
              fail(key_at + ": unknown interpolation");
            key.interp = *interp;
            if (k.contains("bezier"))
              key.bezier = k.at("bezier").get<std::array<float, 4>>();
            track.keys.push_back(std::move(key));
          }
          group.tracks.push_back(std::move(track));
        }
        clip.groups.push_back(std::move(group));
      }
      data.clips.push_back(std::move(clip));
    }
  } catch (const json::exception& e) {
    fail(e.what());
  }
  validate(data);
  return data;
}

// ── Bison tree ───────────────────────────────────────────────────────────────

namespace {

dynamic_ptr make(const char* klass) {
  return dynamic::create_instance("genie"_key, key_t{klass});
}

key_t item_key(size_t i) {
  const std::string name = "i" + std::to_string(i);
  register_key_name(hash(name.c_str()), name);
  return key_t{name};
}

template <typename T, typename Convert>
dynamic_ptr make_list(const std::vector<T>& items, Convert&& convert) {
  auto list = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < items.size(); ++i)
    (*list)[item_key(i)] = dynamic_ptr{convert(items[i])};
  (*list)["count"_key] = static_cast<int32_t>(items.size());
  return list;
}

template <typename Visit>
void read_list(const dynamic& owner, key_t key, Visit&& visit) {
  const auto* list = owner.findField<dynamic_ptr>(key);
  if (!list || !*list)
    fail("malformed tree");
  const int32_t count = (*list)->get_as<int32_t>("count"_key, 0);
  for (int32_t i = 0; i < count; ++i) {
    const auto* item = (*list)->findField<dynamic_ptr>(item_key(static_cast<size_t>(i)));
    if (!item || !*item)
      fail("malformed tree");
    visit(**item);
  }
}

const field& required(const dynamic& d, key_t key) {
  const field* f = d.findField(key);
  if (!f)
    fail("malformed tree");
  return *f;
}

template <typename T>
T read_as(const dynamic& d, key_t key) {
  const field& f = required(d, key);
  if (!f.is<T>())
    fail("malformed tree");
  return f.get_as<T>();
}

} // namespace

dynamic_ptr animation_to_dynamic(const animation_data& data) {
  register_animation_data_classes();
  auto root = dynamic_ptr{key_t{0U}, {}};
  (*root)["animations"_key] = make_list(data.clips, [](const anim_clip& clip) {
    auto c = make("Animation");
    (*c)["name"_key] = clip.name;
    (*c)["frame_rate"_key] = clip.frame_rate;
    (*c)["duration"_key] = clip.duration;
    (*c)["loop"_key] = clip.loop;
    (*c)["groups"_key] = make_list(clip.groups, [](const anim_group& group) {
      auto g = make("AnimationGroup");
      auto target = dynamic_ptr{key_t{0U}, {}};
      for (size_t i = 0; i < group.target.size(); ++i)
        (*target)[item_key(i)] = group.target[i];
      (*target)["count"_key] = static_cast<int32_t>(group.target.size());
      (*g)["target"_key] = target;
      (*g)["component"_key] = group.component;
      (*g)["tracks"_key] = make_list(group.tracks, [](const anim_track& track) {
        auto t = make("AnimationTrack");
        (*t)["field"_key] = track.field;
        (*t)["type"_key] = std::string{anim_type_name(track.type)};
        (*t)["keys"_key] = make_list(track.keys, [](const anim_key& key) {
          auto k = make("AnimationKey");
          (*k)["frame"_key] = key.frame;
          std::visit([&](const auto& v) { (*k)["value"_key] = v; }, key.value);
          (*k)["interp"_key] = std::string{anim_interp_name(key.interp)};
          (*k)["bezier"_key] = std::vector<float>(key.bezier.begin(), key.bezier.end());
          return k;
        });
        return t;
      });
      return g;
    });
    return c;
  });
  return root;
}

animation_data animation_from_dynamic(const dynamic& root) {
  animation_data data;
  read_list(root, "animations"_key, [&](const dynamic& c) {
    anim_clip clip;
    clip.name = read_as<std::string>(c, "name"_key);
    clip.frame_rate = read_as<float>(c, "frame_rate"_key);
    clip.duration = read_as<int32_t>(c, "duration"_key);
    clip.loop = read_as<bool>(c, "loop"_key);
    read_list(c, "groups"_key, [&](const dynamic& g) {
      anim_group group;
      const auto target = read_as<dynamic_ptr>(g, "target"_key);
      if (!target)
        fail("malformed tree");
      const int32_t count = target->get_as<int32_t>("count"_key, 0);
      for (int32_t i = 0; i < count; ++i)
        group.target.push_back(read_as<std::string>(*target, item_key(static_cast<size_t>(i))));
      group.component = read_as<std::string>(g, "component"_key);
      read_list(g, "tracks"_key, [&](const dynamic& t) {
        anim_track track;
        track.field = read_as<std::string>(t, "field"_key);
        const auto type = anim_type_from_name(read_as<std::string>(t, "type"_key));
        if (!type)
          fail("unknown track type");
        track.type = *type;
        read_list(t, "keys"_key, [&](const dynamic& k) {
          anim_key key;
          key.frame = read_as<int32_t>(k, "frame"_key);
          auto value = anim_value_from_field(required(k, "value"_key), track.type);
          const auto interp = anim_interp_from_name(read_as<std::string>(k, "interp"_key));
          if (!value || !interp)
            fail("malformed key");
          key.value = std::move(*value);
          key.interp = *interp;
          const auto bezier = read_as<std::vector<float>>(k, "bezier"_key);
          for (size_t i = 0; i < key.bezier.size() && i < bezier.size(); ++i)
            key.bezier[i] = bezier[i];
          track.keys.push_back(std::move(key));
        });
        group.tracks.push_back(std::move(track));
      });
      clip.groups.push_back(std::move(group));
    });
    data.clips.push_back(std::move(clip));
  });
  validate(data);
  return data;
}

// ── Binary ───────────────────────────────────────────────────────────────────

std::vector<uint8_t> animation_to_binary(const animation_data& data) {
  buffer_serializer serializer;
  animation_to_dynamic(data)->serialize(serializer);
  const auto& payload = serializer.buffer();
  std::vector<uint8_t> out(kHeaderBytes);
  std::memcpy(out.data(), kMagic, 4);
  auto put = [&](size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i)
      out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
  };
  put(4, kAnimationFormatVersion);
  put(8, static_cast<uint32_t>(payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

animation_data animation_from_binary(const uint8_t* bytes, size_t size) {
  if (size < kHeaderBytes || std::memcmp(bytes, kMagic, 4) != 0)
    fail("not a baked animation");
  auto get = [&](size_t at) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v |= static_cast<uint32_t>(bytes[at + static_cast<size_t>(i)]) << (8 * i);
    return v;
  };
  if (get(4) != kAnimationFormatVersion)
    fail("unsupported version (rebuild the assets)");
  if (get(8) != size - kHeaderBytes)
    fail("truncated file");
  register_animation_data_classes();
  try {
    buffer_deserializer deserializer{bytes + kHeaderBytes, size - kHeaderBytes};
    const dynamic root = dynamic::deserialize(deserializer);
    return animation_from_dynamic(root);
  } catch (const std::runtime_error&) {
    throw;
  } catch (const std::exception& e) {
    fail(e.what());
  }
}

void register_animation_data_classes() {
  static const bool registered = [] {
    auto add = [](const char* name) {
      const key_t klass{name};
      register_key_name(hash(name), name);
      auto proto = dynamic_ptr{klass, {}};
      dynamic::addClass("genie"_key, std::move(proto), key_t{0U});
    };
    add("Animation");
    add("AnimationGroup");
    add("AnimationTrack");
    add("AnimationKey");
    return true;
  }();
  (void)registered;
}

} // namespace bdg::genie
