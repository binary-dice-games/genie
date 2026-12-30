// MIT License © 2026 Binary Dice Games
/// @file animation_manager.cpp
/// @brief Registers and implements the per-session animation playback
///        driver.
#include "src/animation/animation_manager.hpp"
#include "src/scripting/script_attributes.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <algorithm>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Caps how much wall-clock time one tick() call advances by, so a long
// stall (a debugger pause, a slow frame) doesn't fast-forward playback --
// mirrors physics_manager's kMaxSecondsPerTick spiral-of-death guard, just
// expressed as a flat dt clamp since animation has no fixed sub-step of its
// own to bound.
constexpr float kMaxDtSeconds = 0.25f;

} // namespace

animation_manager_ptr animation_manager::instantiate(event_manager_ptr events, asset_manager_ptr assets) {
  return std::make_shared<animation_manager>(
      dynamic::instantiate("genie"_key, "__GenieAnimationManager"_key), std::move(events), std::move(assets));
}

animation_manager::animation_manager(dynamic&& base, event_manager_ptr events, asset_manager_ptr assets)
    : dynamic(std::move(base)), events_(std::move(events)), assets_(std::move(assets)) {}

void animation_manager::fire_event(object& obj, key_t id, const std::string& animation, bool is_start) {
  key_t method_name = is_start ? "on_animation_start"_key : "on_animation_end"_key;
  key_t channel = is_start ? "animation_start"_key : "animation_end"_key;

  // Direct bison method call -- an object "registers" for this purely by
  // having a method of that name reachable through findMethod(), the same
  // convention trigger_component's on_enter/on_exit follows (see
  // physics_manager.cpp's call_trigger_method()).
  if (obj.findMethod(method_name)) {
    dynamic params;
    params["animation"_key] = animation;
    obj.call(method_name, params);
  }

  if (events_)
    events_->send(channel, id, dynamic_ptr{key_t{0U}, {{"animation"_key, field{animation}}}});
}

namespace {

/// @brief @p obj's SpriteComponent as a shared pointer, or null.
std::shared_ptr<dynamic> mesh_of(object& obj) {
  const auto* comps = obj.findField<dynamic_ptr>("components"_key);
  if (!comps || !*comps)
    return {};
  const auto* mesh = (*comps)->findField<dynamic_ptr>("SpriteComponent"_key);
  return mesh ? std::shared_ptr<dynamic>{*mesh} : std::shared_ptr<dynamic>{};
}

/// @brief Show @p frame of @p source on @p mesh (a SpriteComponent, possibly
///        null), or its own "image" again when @p source has no frames.
void show_frame(const std::shared_ptr<dynamic>& mesh, const atlas_ref& source, int32_t frame) {
  auto* m = dynamic_cast<sprite_component*>(mesh.get());
  if (!m)
    return;
  if (source.frame_count() == 0)
    m->clear_frame_image();
  else
    m->show_frame(source, frame);
}

} // namespace

void animation_manager::advance(key_t id, object& obj, animated_sprite_component& anim, float dt) {
  const std::string& animation = anim.animation();

  auto [it, inserted] = tracks_.try_emplace(id);
  anim_track& track = it->second;

  if (animation.empty()) {
    // Nothing selected -- reset so a later selection starts from frame 0.
    track = anim_track{};
    return;
  }

  bool restarted = inserted || track.animation != animation;
  if (restarted) {
    track = anim_track{};
    track.animation = animation;
  }

  if (assets_)
    if (const atlas_ref& source = anim.source(*assets_); !track.source.same(source))
      track.source = source;
  const int32_t frame_count = track.frame_count = track.source.frame_count();

  if (restarted)
    fire_event(obj, id, std::string{track.animation}, /*is_start=*/true);

  if (frame_count == 0)
    return; // Atlas not resolved yet, or the animation has no frames.

  bool playing = anim.playing();
  if (playing && !track.finished) {
    bool loop = anim.loop();
    int32_t iterations = std::max(anim.iterations(), 1);
    float frame_rate = anim.frame_rate();
    frame_rate = frame_rate > 0.0f ? frame_rate : 5.0f;
    float frame_period = 1.0f / frame_rate;

    track.elapsed += dt;
    while (track.elapsed >= frame_period && !track.finished) {
      track.elapsed -= frame_period;
      track.frame_index += 1;
      if (track.frame_index < frame_count)
        continue;

      if (loop) {
        track.frame_index = 0;
        continue;
      }

      track.iterations_completed += 1;
      if (track.iterations_completed >= iterations) {
        track.frame_index = frame_count - 1; // Hold the last frame.
        track.finished = true;
        fire_event(obj, id, std::string{track.animation}, /*is_start=*/false);
      } else {
        track.frame_index = 0;
      }
    }
  }

  track.frame_index = std::clamp(track.frame_index, 0, frame_count - 1);
}

void animation_manager::fire_points(object& obj, key_t id, dynamic_ptr params) {
  if (obj.findMethod("on_sprite_points"_key))
    obj.call("on_sprite_points"_key, *params);
  if (events_)
    events_->send("sprite_points"_key, id, std::move(params));
}

void animation_manager::publish_sprite_points(object& obj, key_t id, anim_track& track) {
  const int32_t frame = track.frame_count > 0 ? track.frame_index : -1;
  if (frame == track.points_frame)
    return;
  track.points_frame = frame;
  auto* mesh = dynamic_cast<sprite_component*>(track.mesh.lock().get());
  if (!mesh || frame < 0)
    return;
  const shown_sprite_image shown = shown_image(obj, *mesh, assets_.get());
  if (!shown || shown.entry->points.empty())
    return;
  // The point on the quad the mesh draws the frame on.
  const transform2d world = obj.world_transform();
  auto points = dynamic_ptr{key_t{0U}, {}};
  for (const atlas_point& pt : shown.entry->points) {
    const vec2 at{shown.mirrored ? 1.0f - pt.pos.x : pt.pos.x, pt.pos.y};
    const vec2 w = world.apply(image_point_local(at, shown.pivot, shown.size));
    (*points)[key_t{pt.name}] = std::vector<float>{w.x, w.y};
  }
  auto params = dynamic_ptr{key_t{0U}, {}};
  (*params)["image"_rkey] = shown.entry->name;
  (*params)["animation"_rkey] = track.animation;
  (*params)["points"_rkey] = points;
  fire_points(obj, id, std::move(params));
}

void animation_manager::publish_tile_points(object& obj, key_t id, tilemap_component& map, tilemap_track& track) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!ts || ts->state() != "loaded"_key || !atlas || atlas->state() != "loaded"_key)
    return;
  const double time = map.tile_time(map.drawn_time());
  if (track.atlas_generation != atlas->generation()) {
    track.atlas_generation = atlas->generation();
    track.tile_frames.clear(); // the images were renumbered
  }
  // A turn shows other tiles in the same frame: that is no new frame, so the
  // page is taken over as it stood the last time.
  const std::string& page = map.active_page();
  if (map.directional() && track.points_set == map.page() && track.points_page != page && !track.tile_frames.empty()) {
    track.tile_frames.clear();
    map.for_each_chunk([&](tile_coord, const int32_t* values) {
      for (int32_t i = 0; i < kTileChunkCells; ++i)
        if (const tile_def* tile = values[i] ? ts->tile(values[i]) : nullptr; tile && !tile->animation.empty())
          track.tile_frames.try_emplace(values[i], ts->image_at(*tile, *atlas, track.points_time, map.loop()));
    });
  }
  track.points_page = page;
  track.points_set = map.page();
  track.points_time = time;
  // Animated tiles whose frame changed to one with points.
  std::unordered_map<int32_t, const atlas_image_entry*> changed;
  std::unordered_set<int32_t> seen;
  map.for_each_chunk([&](tile_coord, const int32_t* values) {
    for (int32_t i = 0; i < kTileChunkCells; ++i) {
      const int32_t tile_id = values[i];
      if (!tile_id || !seen.insert(tile_id).second)
        continue;
      const tile_def* tile = ts->tile(tile_id);
      if (!tile || tile->animation.empty())
        continue;
      const int32_t image = ts->image_at(*tile, *atlas, time, map.loop());
      int32_t& last = track.tile_frames.try_emplace(tile_id, -1).first->second;
      if (last == image)
        continue;
      last = image;
      if (image >= 0 && !atlas->image(image).points.empty())
        changed.emplace(tile_id, &atlas->image(image));
    }
  });
  if (changed.empty())
    return;
  const tile_grid grid = map.grid(ts);
  const vec2 tile_size = ts->definition().grid.tile_size;
  const transform2d world = map.world_transform(ts);
  map.for_each_chunk([&](tile_coord chunk, const int32_t* values) {
    for (int32_t i = 0; i < kTileChunkCells; ++i) {
      auto it = changed.find(values[i]);
      if (it == changed.end())
        continue;
      const tile_coord cell{chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
      const atlas_image_entry* entry = it->second;
      const rect local = tile_image_rect(grid, tile_size, cell, entry->pixel_size);
      auto points = dynamic_ptr{key_t{0U}, {}};
      for (const atlas_point& pt : entry->points) {
        const vec2 w = world.apply(
            {local.min.x + pt.pos.x * (local.max.x - local.min.x), local.min.y + pt.pos.y * (local.max.y - local.min.y)});
        (*points)[key_t{pt.name}] = std::vector<float>{w.x, w.y};
      }
      auto params = dynamic_ptr{key_t{0U}, {}};
      (*params)["image"_rkey] = entry->name;
      (*params)["animation"_rkey] = ts->tile(values[i])->animation;
      (*params)["cell"_rkey] = std::vector<int32_t>{cell.x, cell.y};
      (*params)["points"_rkey] = points;
      fire_points(obj, id, std::move(params));
    }
  });
}

double animation_manager::page_duration(tilemap_component& map) {
  tileset_asset* ts = assets_ ? map.resolved_tileset(*assets_) : map.cached_tileset();
  atlas_asset* atlas = assets_ ? map.resolved_atlas(*assets_) : map.cached_atlas();
  // use_assets() holders (tests, in-process callers) keep their own atlas.
  if (!atlas)
    atlas = map.cached_atlas();
  if (!ts || ts->state() != "loaded"_key || !atlas || atlas->state() != "loaded"_key)
    return 0.0;
  std::unordered_set<int32_t> ids;
  for (const std::string& page : map.shown_pages())
    map.for_each_chunk(
        [&](tile_coord, const int32_t* values) {
          for (int32_t i = 0; i < kTileChunkCells; ++i)
            if (values[i])
              ids.insert(values[i]);
        },
        page);
  double longest = 0.0;
  for (int32_t id : ids) {
    const tile_def* tile = ts->tile(id);
    if (!tile || tile->animation.empty())
      continue;
    const double rate = tile->frame_rate > 0 ? tile->frame_rate : 8.0;
    longest = std::max(longest, static_cast<double>(ts->frame_count(*tile, *atlas)) / rate);
  }
  return longest;
}

void animation_manager::step_tilemap(key_t id, object& obj, tilemap_component& map, float dt) {
  auto [it, inserted] = tilemap_tracks_.try_emplace(id);
  tilemap_track& track = it->second;
  if (inserted) {
    track.page = map.page();
    track.restarts = map.restart_count();
    // A tile sprite is an animated thing of its own, a map is background.
    track.own_clock = map.tile_sprite();
    track.start_pending = map.tile_sprite();
  }
  const bool restarted = track.restarts != map.restart_count();
  if (restarted || track.page != map.page()) {
    track.page = map.page();
    track.restarts = map.restart_count();
    track.elapsed = 0.0;
    track.iterations_completed = 0;
    track.finished = false;
    track.own_clock = track.own_clock || restarted;
    track.start_pending = map.tile_sprite();
  }
  if (track.start_pending && map.playing()) {
    // Wait for the assets: only they tell whether the page is animated.
    const double duration = page_duration(map);
    const tileset_asset* ts = map.cached_tileset();
    const atlas_asset* atlas = map.cached_atlas();
    if (ts && ts->state() == "loaded"_key && atlas && atlas->state() == "loaded"_key) {
      track.start_pending = false;
      if (duration > 0.0)
        fire_event(obj, id, track.page, /*is_start=*/true);
    }
  }
  const bool loop = map.loop();
  const bool playing = map.playing();
  if (!track.own_clock && (!loop || !playing)) {
    track.own_clock = true;
    // A pause freezes what is on screen; playing once starts at frame 0.
    track.elapsed = playing ? 0.0 : map.drawn_time();
  }
  if (!track.own_clock) {
    map.set_playback_time(std::nullopt);
    map.set_playback_finished(false);
    return;
  }
  if (loop) {
    track.finished = false;
    track.iterations_completed = 0;
  }
  const auto* sprite = dynamic_cast<const tile_sprite_component*>(&map);
  if (playing && !track.finished)
    track.elapsed += sprite ? dt * std::max(0.0f, sprite->speed()) : dt;
  if (!loop && !track.finished && playing) {
    const double duration = page_duration(map);
    const int32_t iterations = sprite ? std::max(sprite->iterations(), 1) : 1;
    // The tolerance absorbs the float steps summed into `elapsed`.
    const auto played = [&] { return duration > 0.0 && track.elapsed >= duration - 1e-4; };
    // The whole page starts over together: its shorter tile animations hold
    // their last frame until the longest one ends.
    while (played() && track.iterations_completed + 1 < iterations) {
      ++track.iterations_completed;
      track.elapsed = std::max(0.0, track.elapsed - duration);
    }
    map.set_playback_time(track.elapsed);
    if (played()) {
      track.finished = true;
      map.set_playback_finished(true);
      fire_event(obj, id, track.page, /*is_start=*/false);
      return; // the handler may have called play()
    }
  }
  map.set_playback_time(track.elapsed);
  map.set_playback_finished(track.finished);
}

void animation_manager::step_scene(scene& sc, float dt) {
  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_component<animated_sprite_component>(
      "AnimatedSpriteComponent"_key, [&](layer&, object& obj, animated_sprite_component& anim) {
        key_t id = obj.id();
        seen_ids.insert(id);
        advance(id, obj, anim, dt);
        const auto it = tracks_.find(id);
        if (it == tracks_.end())
          return; // an event handler dropped it
        anim_track& track = it->second;
        track.owner = &sc;
        // The mesh shows the current frame as a runtime-only override
        // (spec/42_sprite_surface/DESIGN.md section 3.3).
        auto mesh = mesh_of(obj);
        if (auto old = track.mesh.lock(); old != mesh) {
          show_frame(old, {}, 0); // the mesh was replaced
          track.mesh = mesh;
        }
        show_frame(mesh, track.source, track.frame_index);
        publish_sprite_points(obj, id, track);
      });

  // Evict anything tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its
  // AnimatedSpriteComponent detached) -- mirrors audio_manager::tick()'s
  // identical self-healing eviction. Only this scene's own tracks: another
  // loaded scene's (or the editor's offscreen thumbnail scene's) tick must not
  // wipe them.
  for (auto it = tracks_.begin(); it != tracks_.end();) {
    if (it->second.owner == &sc && !seen_ids.count(it->first)) {
      // The animated sprite was detached: its mesh shows its own image again.
      show_frame(it->second.mesh.lock(), {}, 0);
      it = tracks_.erase(it);
    } else
      ++it;
  }

  std::unordered_set<key_t, key_t, key_t> seen_maps;
  sc.for_each_component<tilemap_component>(
      "TilemapComponent"_key, [&](layer&, object& obj, tilemap_component& map) {
        const key_t id = obj.id();
        seen_maps.insert(id);
        map.bind_owner(obj);
        step_tilemap(id, obj, map, dt);
        if (auto t = tilemap_tracks_.find(id); t != tilemap_tracks_.end()) {
          t->second.owner = &sc;
          publish_tile_points(obj, id, map, t->second);
        }
      });
  std::erase_if(tilemap_tracks_, [&](const auto& entry) {
    return entry.second.owner == &sc && !seen_maps.count(entry.first);
  });

  if (events_)
    events_->dispatch({"animation_start"_key, "animation_end"_key, "sprite_points"_key});
}

void animation_manager::reset_clock(float preroll_seconds) {
  // Applied lazily by tick(), so a scene first ticked after the reset (or
  // not tracked yet) honors it too.
  ++clock_generation_;
  clock_preroll_ = preroll_seconds;
}

void animation_manager::release_scene_state() {
  tracks_.clear();
  tilemap_tracks_.clear();
  scene_tick_state_.clear();
}

void animation_manager::forget_objects(const std::vector<key_t>& ids) {
  for (key_t id : ids) {
    tracks_.erase(id);
    tilemap_tracks_.erase(id);
  }
}

void animation_manager::tick(scene& sc) {
  auto now = std::chrono::steady_clock::now();
  scene_tick_state& state = scene_tick_state_[key_t{sc.get_as<std::string>("name"_key, "")}];
  if (state.clock_generation != clock_generation_) {
    state.clock_generation = clock_generation_;
    state.last_tick = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<float>(clock_preroll_));
    state.has_last_tick = true;
  }
  float dt = 0.0f;
  if (state.has_last_tick)
    dt = std::chrono::duration<float>(now - state.last_tick).count();
  state.last_tick = now;
  state.has_last_tick = true;
  dt = scaled_dt(game_time_, std::clamp(dt, 0.0f, kMaxDtSeconds));

  step_scene(sc, dt);
}

void animation_manager::debug_step(scene& sc, float dt_seconds) {
  step_scene(sc, dt_seconds);
}

std::string animation_manager::current_frame_image_name(key_t object_id) const {
  auto it = tracks_.find(object_id);
  if (it == tracks_.end())
    return {};
  const atlas_image_entry* image = it->second.source.image(it->second.frame_index);
  return image ? image->name : std::string{};
}

int32_t animation_manager::debug_current_frame_index(key_t object_id) const {
  auto it = tracks_.find(object_id);
  return it == tracks_.end() ? 0 : it->second.frame_index;
}

int32_t animation_manager::debug_iterations_completed(key_t object_id) const {
  auto it = tracks_.find(object_id);
  return it == tracks_.end() ? 0 : it->second.iterations_completed;
}

bool animation_manager::debug_is_finished(key_t object_id) const {
  auto it = tracks_.find(object_id);
  return it == tracks_.end() ? false : it->second.finished;
}

void register_animation_manager() {
  auto proto = dynamic_ptr{"__GenieAnimationManager"_rkey, {}};
  proto->addMethod(
      "current_frame_image_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] =
                static_cast<animation_manager&>(self).current_frame_image_name(p.as<key_t>("object_id"_key));
            return result;
          },
          attr<DisplayName>("current_frame_image_name"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"object_id:key"}),
          attr<Description>("Atlas image name of the frame currently displayed for an object's "
                            "animated_sprite_component, as of the most recent tick(). Params: "
                            "\"object_id\" (key_t). Returns \"value\" (string), empty if not tracked or "
                            "no frames resolve.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animation Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session driver of every animated_sprite_component's playback state: "
                        "advances the current frame, loops or stops per its iterations setting, and "
                        "fires on_animation_start/on_animation_end (bison method calling) plus "
                        "animation_start/animation_end (event_manager) as playback starts and ends."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
