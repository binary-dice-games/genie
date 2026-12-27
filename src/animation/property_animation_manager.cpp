// MIT License © 2026 Binary Dice Games
/// @file property_animation_manager.cpp
#include "src/animation/property_animation_manager.hpp"

#include "src/assets/animation_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/animation_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kMaxDtSeconds = 0.25f;

int depth_of(const object& obj) {
  int depth = 0;
  const object* cur = &obj;
  for (;;) {
    auto ud = std::dynamic_pointer_cast<object_parent>(cur->getUserdata());
    if (!ud || !ud->parent)
      return depth;
    cur = ud->parent;
    ++depth;
  }
}

} // namespace

void property_animation_manager::reset_clock(float preroll_seconds) {
  ++clock_generation_;
  clock_preroll_ = preroll_seconds;
}

void property_animation_manager::release_scene_state() {
  states_.clear();
  clocks_.clear();
}

void property_animation_manager::forget_objects(const std::vector<bison::key_t>& ids) {
  for (bison::key_t id : ids)
    states_.erase(id.id);
}

void property_animation_manager::tick(scene& sc) {
  const auto now = std::chrono::steady_clock::now();
  clock_state& clock = clocks_[&sc];
  if (clock.generation != clock_generation_) {
    clock.generation = clock_generation_;
    clock.last = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                           std::chrono::duration<float>(clock_preroll_));
    clock.has_last = true;
  }
  const float dt = clock.has_last ? std::chrono::duration<float>(now - clock.last).count() : 0.0f;
  clock.last = now;
  clock.has_last = true;
  step(sc, scaled_dt(game_time_, std::clamp(dt, 0.0f, kMaxDtSeconds)));
}

void property_animation_manager::debug_step(scene& sc, float dt_seconds) {
  step(sc, dt_seconds);
}

void property_animation_manager::step(scene& sc, float dt) {
  struct entry {
    object* obj;
    animation_component* comp;
    int depth;
  };
  std::vector<entry> entries;
  sc.for_each_component<animation_component>(
      "AnimationComponent"_key, [&](layer&, object& obj, animation_component& comp) {
        entries.push_back({&obj, &comp, depth_of(obj)});
      });
  // Top-down, so the component nearest to a property wins.
  std::sort(entries.begin(), entries.end(), [](const entry& a, const entry& b) {
    return a.depth != b.depth ? a.depth < b.depth : a.obj->id().id < b.obj->id().id;
  });

  std::set<hash_t> seen;
  for (const entry& e : entries) {
    const hash_t id = e.obj->id().id;
    seen.insert(id);
    state& st = states_[id];
    st.owner = &sc;
    advance(*e.obj, *e.comp, st, dt);
  }
  std::erase_if(states_, [&](const auto& item) { return item.second.owner == &sc && !seen.count(item.first); });

  if (events_)
    events_->dispatch({"animation_start"_key, "animation_end"_key});
}

void property_animation_manager::advance(object& obj, animation_component& comp, state& st, float dt) {
  const std::string path = comp.asset_path();
  asset_ptr loaded;
  if (!path.empty() && assets_) {
    const uint64_t epoch = assets_->entries_epoch();
    if (st.asset && st.asset_path == path && st.asset_epoch == epoch) {
      loaded = st.asset;
    } else {
      st.asset.reset();
      try {
        loaded = assets_->load(path, "AnimationAsset"_key);
      } catch (const std::runtime_error&) {
        // Empty or sandbox-escaping path: nothing to play.
      }
      // Until it has content, ask again: a failed load may be retried.
      if (const auto* ready = dynamic_cast<animation_asset*>(loaded.get()); ready && ready->revision() != 0) {
        st.asset = loaded;
        st.asset_path = path;
        st.asset_epoch = epoch;
      }
    }
  }
  auto* asset = dynamic_cast<animation_asset*>(loaded.get());
  // Until the asset has content, requests stay queued on the component.
  if (!asset || asset->revision() == 0)
    return;

  const auto data = asset->data();
  if (const int32_t revision = asset->revision(); revision != st.revision) {
    st.revision = revision;
    st.warned.clear();
    st.dirty = true;
  }

  if (!st.autoplay_checked) {
    st.autoplay_checked = true;
    if (comp.autoplay() && !comp.autoplay_animation().empty() && !st.current)
      start(obj, comp, st, *data, comp.autoplay_animation(), 0.0f, std::nullopt);
  }
  handle_requests(obj, comp, st, *data);

  if (!st.current) {
    comp.set_status({});
    return;
  }
  const anim_clip* clip = data->find(st.current->name);
  if (!clip) {
    warn_once(obj, st, "no animation named \"" + st.current->name + "\" in " + path);
    st.current.reset();
    st.end_fade();
    comp.set_status({});
    return;
  }

  const bool moving = !st.paused && (!st.current->finished || st.fading());
  if (!moving && !st.dirty) {
    comp.set_status({false, st.current->name, st.current->time});
    return;
  }

  const float source_dt = st.paused ? 0.0f : dt * comp.speed();
  const bool just_finished = advance_source(*st.current, *clip, source_dt);
  samples values = sample(obj, st, *clip, *st.current);
  if (st.fading())
    cross_fade(obj, st, *data, values, source_dt, st.paused ? 0.0f : dt);

  for (const auto& [id, entry] : values)
    if (entry.property.write(entry.value))
      st.applied.insert_or_assign(id, entry.value);
  st.dirty = false;

  comp.set_status({!st.paused && !st.current->finished, st.current->name, st.current->time});
  if (just_finished)
    fire(obj, st.current->name, false);
}

void property_animation_manager::cross_fade(
    object& obj,
    state& st,
    const animation_data& data,
    samples& values,
    float source_dt,
    float dt) {
  st.fade_time += dt;
  const float weight = st.fade_length > 0.0f ? std::clamp(st.fade_time / st.fade_length, 0.0f, 1.0f) : 1.0f;

  // The fading-out side: either the outgoing animation, still advancing, or
  // the frozen values of an interrupted fade.
  samples from;
  if (st.outgoing) {
    if (const anim_clip* clip = data.find(st.outgoing->name)) {
      advance_source(*st.outgoing, *clip, source_dt);
      from = sample(obj, st, *clip, *st.outgoing);
    }
  } else {
    for (const std::string& name : st.frozen_clips)
      if (const anim_clip* clip = data.find(name))
        for (const bound_track& bt : bind_clip(obj, *clip, nullptr))
          if (auto it = st.frozen.find(bt.property.id()); it != st.frozen.end())
            from.insert_or_assign(it->first, sample_entry{bt.property, it->second});
  }

  // A property only one side drives blends with its rest value.
  std::set<property_id> incoming;
  for (const auto& [id, entry] : values)
    incoming.insert(id);
  for (const auto& [id, entry] : from)
    if (!values.count(id))
      if (auto rest = st.rest.find(id); rest != st.rest.end())
        values.insert_or_assign(id, sample_entry{entry.property, rest->second});
  for (auto& [id, entry] : values) {
    const anim_value* begin = nullptr;
    if (auto it = from.find(id); it != from.end())
      begin = &it->second.value;
    else if (auto rest = st.rest.find(id); rest != st.rest.end())
      begin = &rest->second;
    if (begin)
      entry.value = blend_anim_values(*begin, entry.value, weight, entry.property.angle);
  }
  if (weight >= 1.0f)
    st.end_fade();
}

bool property_animation_manager::advance_source(source& src, const anim_clip& clip, float dt) {
  const float length = clip.seconds();
  if (src.finished)
    return false;
  src.time += dt;
  if (src.loop.value_or(clip.loop)) {
    if (length > 0.0f) {
      src.time = std::fmod(src.time, length);
      if (src.time < 0.0f)
        src.time += length;
    } else {
      src.time = 0.0f;
    }
    return false;
  }
  const bool at_end = dt >= 0.0f ? src.time >= length : src.time <= 0.0f;
  src.time = std::clamp(src.time, 0.0f, length);
  // A zero step (paused, seek) never finishes an animation.
  src.finished = at_end && dt != 0.0f;
  return src.finished;
}

property_animation_manager::samples property_animation_manager::sample(
    object& obj,
    state& st,
    const anim_clip& clip,
    const source& src) {
  std::vector<std::string> problems;
  samples out;
  for (const bound_track& bt : bind_clip(obj, clip, &problems)) {
    auto value = sample_track(*bt.track, src.time * clip.frame_rate);
    if (!value)
      continue;
    // A float field driven by an int track blends as a float.
    if (bt.property.type == anim_type::Float && std::holds_alternative<int32_t>(*value))
      value = static_cast<float>(std::get<int32_t>(*value));
    const property_id id = bt.property.id();
    if (!st.rest.count(id))
      if (auto current = bt.property.read())
        st.rest.emplace(id, std::move(*current));
    out.insert_or_assign(id, sample_entry{bt.property, std::move(*value)});
  }
  for (const std::string& problem : problems)
    warn_once(obj, st, problem);
  return out;
}

void property_animation_manager::handle_requests(
    object& obj,
    animation_component& comp,
    state& st,
    const animation_data& data) {
  for (const animation_request& request : comp.take_requests()) {
    switch (request.kind) {
      case animation_request::kind_t::play:
        start(obj, comp, st, data, request.name, request.seconds < 0.0f ? comp.blend_time() : request.seconds,
            request.loop);
        break;
      case animation_request::kind_t::pause:
        st.paused = true;
        break;
      case animation_request::kind_t::resume:
        st.paused = false;
        break;
      case animation_request::kind_t::seek:
        if (st.current) {
          const anim_clip* clip = data.find(st.current->name);
          st.current->time = std::clamp(request.seconds, 0.0f, clip ? clip->seconds() : 0.0f);
          st.current->finished = false;
          st.dirty = true;
        }
        break;
      case animation_request::kind_t::stop:
        if (request.restore)
          restore(obj, st, data);
        st.current.reset();
        st.end_fade();
        st.applied.clear();
        st.paused = false;
        break;
    }
  }
}

void property_animation_manager::restore(object& obj, state& st, const animation_data& data) {
  // Every animation of the asset may have written something since the rest
  // values were captured.
  for (const anim_clip& clip : data.clips)
    for (const bound_track& bt : bind_clip(obj, clip, nullptr))
      if (auto rest = st.rest.find(bt.property.id()); rest != st.rest.end())
        bt.property.write(rest->second);
  st.rest.clear();
}

void property_animation_manager::start(
    object& obj,
    animation_component& comp,
    state& st,
    const animation_data& data,
    const std::string& name,
    float fade,
    std::optional<bool> loop) {
  const anim_clip* clip = data.find(name);
  if (!clip) {
    warn_once(obj, st, "no animation named \"" + name + "\" in " + comp.asset_path());
    return;
  }
  if (fade > 0.0f && st.current) {
    if (st.fading()) {
      // A fade interrupted a fade: freeze what is on screen.
      if (st.outgoing)
        st.frozen_clips.push_back(st.outgoing->name);
      st.frozen_clips.push_back(st.current->name);
      st.frozen = st.applied;
      st.outgoing.reset();
    } else {
      st.outgoing = st.current;
    }
    st.fade_time = 0.0f;
    st.fade_length = fade;
  } else {
    st.end_fade();
  }
  source src;
  src.name = name;
  src.loop = loop;
  src.time = comp.speed() < 0.0f ? clip->seconds() : 0.0f;
  st.current = std::move(src);
  st.paused = false;
  st.dirty = true;
  fire(obj, name, true);
}

void property_animation_manager::warn_once(object& obj, state& st, const std::string& message) {
  if (st.warned.insert(message).second)
    log_warning(kLogScene,
        "AnimationComponent on \"" + obj.get_as<std::string>("name"_key, std::string{}) + "\": " + message);
}

void property_animation_manager::fire(object& obj, const std::string& animation, bool is_start) {
  const key_t method_name = is_start ? "on_animation_start"_key : "on_animation_end"_key;
  if (obj.findMethod(method_name)) {
    dynamic params;
    params["animation"_key] = animation;
    params["component"_key] = std::string{"AnimationComponent"};
    obj.call(method_name, params);
  }
  if (events_)
    events_->send(is_start ? "animation_start"_key : "animation_end"_key, obj.id(),
        dynamic_ptr{key_t{0U},
            {{"animation"_key, field{animation}}, {"component"_key, field{std::string{"AnimationComponent"}}}}});
}

} // namespace bdg::genie
