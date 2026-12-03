// MIT License © 2026 Binary Dice Games
/// @file animation_session.cpp
#include "src/editor/animation_session.hpp"

#include "src/animation/animatable.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <ui/ui_elements/object_inspector.hpp>

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

animation_asset* find_asset(context& ctx, const std::string& path) {
  if (!ctx.asset_manager || path.empty())
    return nullptr;
  return dynamic_cast<animation_asset*>(ctx.asset_manager->find(path, "AnimationAsset"_key).get());
}

/// @brief The asset path of @p root's AnimationComponent, or empty.
std::string component_asset(context& ctx, const object_ref& root) {
  object* obj = resolve_object(ctx, root);
  component* comp = obj ? obj->find_component("AnimationComponent"_key) : nullptr;
  return comp ? comp->get_as<std::string>("asset"_key, std::string{}) : std::string{};
}

/// @brief The names leading from @p root down to @p obj, or nullopt if @p obj
///        is outside the subtree or a duplicate name hides it from binding.
std::optional<std::vector<std::string>> path_below(object& root, object& obj) {
  std::vector<std::string> path;
  object* current = &obj;
  while (current != &root) {
    path.insert(path.begin(), current->get_as<std::string>("name"_key, std::string{}));
    auto parent = std::dynamic_pointer_cast<object_parent>(current->getUserdata());
    if (!parent || !parent->parent)
      return std::nullopt;
    current = parent->parent;
  }
  if (find_by_path(root, path) != &obj)
    return std::nullopt;
  return path;
}

} // namespace

bool animation_session::set_target(context& ctx, const object_ref& root) {
  const std::string path = component_asset(ctx, root);
  if (path.empty() || !ctx.asset_manager)
    return false;
  try {
    ctx.asset_manager->load(path, "AnimationAsset"_key);
  } catch (const std::runtime_error&) {
    return false;
  }
  animation_asset* asset = find_asset(ctx, path);
  if (!asset)
    return false;
  if (root == root_ && path == path_)
    return true;
  stop(ctx);
  root_ = root;
  path_ = path;
  const auto content = asset->data();
  if (!content->clips.empty())
    clip_ = content->clips.front().name;
  return true;
}

void animation_session::stop(context& ctx) {
  preview_.restore(ctx);
  root_ = {};
  path_.clear();
  clip_.clear();
  frame_ = 0;
  recording_ = false;
  previewing_ = false;
  playing_ = false;
  selected_.clear();
  shown_revision_ = -1;
}

void animation_session::suspend(context& ctx) {
  playing_ = false;
  preview_.restore(ctx);
  shown_revision_ = -1;
}

std::shared_ptr<const animation_data> animation_session::data(context& ctx) const {
  animation_asset* asset = find_asset(ctx, path_);
  return asset ? asset->data() : nullptr;
}

bool animation_session::select_clip(context& ctx, const std::string& name) {
  const auto content = data(ctx);
  if (!content || !content->find(name))
    return false;
  preview_.restore(ctx);
  clip_ = name;
  selected_.clear();
  frame_ = 0;
  if (previewing_)
    show(ctx);
  return true;
}

void animation_session::set_frame(context& ctx, int32_t frame) {
  const auto content = data(ctx);
  const anim_clip* clip = content ? content->find(clip_) : nullptr;
  if (!clip)
    return;
  frame_ = std::clamp(frame, 0, std::max(clip->duration, 0));
  previewing_ = true;
  show(ctx);
}

void animation_session::set_playing(context& ctx, bool playing) {
  const auto content = data(ctx);
  const anim_clip* clip = content ? content->find(clip_) : nullptr;
  playing_ = playing && clip && clip->duration > 0;
  if (!playing_)
    return;
  recording_ = false;
  if (!clip->loop && frame_ >= clip->duration)
    set_frame(ctx, 0);
  play_frame_ = static_cast<float>(frame_);
  play_clock_ = std::chrono::steady_clock::now();
}

void animation_session::advance(context& ctx, float seconds) {
  const auto content = data(ctx);
  const anim_clip* clip = content ? content->find(clip_) : nullptr;
  if (!playing_ || !clip)
    return;
  const float length = static_cast<float>(clip->duration);
  play_frame_ += seconds * clip->frame_rate;
  if (play_frame_ >= length) {
    if (clip->loop) {
      play_frame_ = std::fmod(play_frame_, length);
    } else {
      play_frame_ = length;
      playing_ = false;
    }
  }
  set_frame(ctx, static_cast<int32_t>(play_frame_ + 1e-3f));
}

std::vector<track_candidate> animation_session::track_candidates(context& ctx) const {
  std::vector<track_candidate> out;
  const auto selection = ctx.editor_manager ? ctx.editor_manager->current_selection() : std::nullopt;
  object* obj = selection && active() ? resolve_object(ctx, *selection) : nullptr;
  if (!obj)
    return out;
  auto offer = [&](const dynamic& target, key_t component_key) {
    const std::string prefix =
        component_key.id ? lookup_registered_key_name(component_key.id).value_or("?") : std::string{"Object"};
    for (const animatable_field& info : animatable_fields(target))
      if (const auto name = lookup_registered_key_name(info.key.id))
        out.push_back({prefix + "." + *name, selection->object_id, component_key, info.key});
  };
  offer(*obj, key_t{0U});
  if (auto* comps = obj->findField<dynamic_ptr>("components"_key); comps && *comps)
    (*comps)->forEachChild<component>([&](key_t component_key, component& comp) { offer(comp, component_key); });
  return out;
}

bool animation_session::set_recording(context& ctx, bool recording) {
  const auto content = data(ctx);
  if (recording && (!content || !content->find(clip_)))
    return false;
  recording_ = recording;
  if (recording) {
    previewing_ = true;
    show(ctx);
  } else {
    previewing_ = false;
    suspend(ctx);
  }
  return true;
}

void animation_session::show(context& ctx) {
  animation_asset* asset = find_asset(ctx, path_);
  if (!asset || asset->revision() == 0)
    return;
  shown_revision_ = asset->revision();
  const auto content = asset->data();
  if (const anim_clip* clip = content->find(clip_))
    preview_.apply(ctx, root_, *clip, static_cast<float>(frame_));
}

void animation_session::refresh(context& ctx) {
  if (!active())
    return;
  if (playing_) {
    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::chrono::duration<float>(now - play_clock_).count();
    play_clock_ = now;
    advance(ctx, std::min(seconds, 0.25f));
    ctx.dirty.store(2); // keep frames coming
  }
  if (component_asset(ctx, root_) != path_) {
    stop(ctx); // the object, its component or its asset went away
    return;
  }
  animation_asset* asset = find_asset(ctx, path_);
  if (asset && !asset->data()->find(clip_))
    clip_ = asset->data()->clips.empty() ? std::string{} : asset->data()->clips.front().name;
  if (!previewing_ || !asset || asset->revision() == shown_revision_)
    return;
  // Tracks may be gone: start again from the originals.
  preview_.restore(ctx);
  show(ctx);
}

bool animation_session::edit(context& ctx, const std::string& label,
    const std::function<bool(animation_data&)>& change, uint64_t merge_id) {
  const auto before = data(ctx);
  if (!before || !ctx.editor_manager)
    return false;
  animation_data after = *before;
  if (!change(after) || after == *before)
    return false;
  const bool done = ctx.editor_manager->execute(
      ctx, std::make_unique<edit_animation_command>(path_, *before, std::move(after), label), merge_id);
  refresh(ctx);
  return done;
}

// ── Key editing ──────────────────────────────────────────────────────────────

namespace {

/// @brief The track and key @p ref names in @p clip, or nulls.
std::pair<anim_track*, const anim_key*> find_key(anim_clip& clip, const key_ref& ref) {
  anim_group* group = clip.find_group(ref.target, ref.component);
  anim_track* track = group ? group->find_track(ref.field) : nullptr;
  if (track)
    for (const anim_key& key : track->keys)
      if (key.frame == ref.frame)
        return {track, &key};
  return {nullptr, nullptr};
}

} // namespace

bool animation_session::move_selected(context& ctx, int32_t delta) {
  for (const key_ref& ref : selected_)
    delta = std::max(delta, -ref.frame);
  if (delta == 0 || selected_.empty())
    return false;
  std::set<key_ref> moved;
  const bool done = edit(ctx, "Move Keys", [&](animation_data& content) {
    anim_clip* clip = content.find(clip_);
    if (!clip)
      return false;
    std::vector<copied_key> lifted;
    for (const key_ref& ref : selected_)
      if (const auto [track, key] = find_key(*clip, ref); key)
        lifted.push_back({ref, track->type, *key});
    // Put the new keys in before removing the old ones would drop a track.
    for (const copied_key& k : lifted)
      content.remove_key(clip_, k.ref.target, k.ref.component, k.ref.field, k.ref.frame);
    for (copied_key k : lifted) {
      k.key.frame += delta;
      content.set_key(clip_, k.ref.target, k.ref.component, k.ref.field, k.type, k.key);
      k.ref.frame = k.key.frame;
      moved.insert(k.ref);
    }
    return !lifted.empty();
  });
  if (done)
    selected_ = std::move(moved);
  return done;
}

bool animation_session::delete_selected(context& ctx) {
  const bool done = edit(ctx, "Delete Keys", [&](animation_data& content) {
    bool changed = false;
    for (const key_ref& ref : selected_)
      changed |= content.remove_key(clip_, ref.target, ref.component, ref.field, ref.frame);
    return changed;
  });
  if (done)
    selected_.clear();
  return done;
}

bool animation_session::set_selected_interp(context& ctx, anim_interp interp) {
  return edit(ctx, "Set Interpolation", [&](animation_data& content) {
    anim_clip* clip = content.find(clip_);
    if (!clip)
      return false;
    for (const key_ref& ref : selected_)
      if (const auto [track, key] = find_key(*clip, ref); key) {
        anim_key changed = *key;
        changed.interp = interp;
        content.set_key(clip_, ref.target, ref.component, ref.field, track->type, changed);
      }
    return true;
  });
}

void animation_session::copy_selected(context& ctx) {
  const auto content = data(ctx);
  if (!content)
    return;
  animation_data copy = *content;
  anim_clip* clip = copy.find(clip_);
  if (!clip)
    return;
  clipboard_.clear();
  for (const key_ref& ref : selected_)
    if (const auto [track, key] = find_key(*clip, ref); key)
      clipboard_.push_back({ref, track->type, *key});
}

bool animation_session::paste(context& ctx) {
  if (clipboard_.empty())
    return false;
  int32_t first = clipboard_.front().key.frame;
  for (const copied_key& k : clipboard_)
    first = std::min(first, k.key.frame);
  return edit(ctx, "Paste Keys", [&](animation_data& content) {
    bool changed = false;
    for (copied_key k : clipboard_) {
      k.key.frame += frame_ - first;
      changed |= content.set_key(clip_, k.ref.target, k.ref.component, k.ref.field, k.type, k.key);
    }
    return changed;
  });
}

bool animation_session::add_track(context& ctx, key_t object_id, key_t component_class, key_t field) {
  object* root = resolve_object(ctx, root_);
  object* obj = resolve_object(ctx, object_ref{root_.scene_name, object_id});
  component* comp = obj && component_class.id ? obj->find_component(component_class) : nullptr;
  if (!root || !obj || (component_class.id && !comp))
    return false;
  const dynamic& target = comp ? static_cast<const dynamic&>(*comp) : static_cast<const dynamic&>(*obj);
  const auto info = find_animatable_field(target, field);
  const auto path = path_below(*root, *obj);
  const auto field_name = lookup_registered_key_name(field.id);
  const auto component_name =
      component_class.id ? lookup_registered_key_name(component_class.id) : std::optional<std::string>{std::string{}};
  if (!info || !path || !field_name || !component_name)
    return false;
  const auto value = property_ref{obj, comp, component_class, field, info->type, false}.read();
  if (!value)
    return false;
  return edit(ctx, "Add Track", [&](animation_data& content) {
    anim_key key;
    key.frame = frame_;
    key.value = *value;
    return content.set_key(clip_, *path, *component_name, *field_name, info->type, key);
  });
}

bool animation_session::retarget(context& ctx, const std::vector<std::string>& target, const std::string& component_name,
    key_t object_id) {
  object* root = resolve_object(ctx, root_);
  object* obj = resolve_object(ctx, object_ref{root_.scene_name, object_id});
  const auto path = root && obj ? path_below(*root, *obj) : std::nullopt;
  if (!path || *path == target)
    return false;
  return edit(ctx, "Retarget Tracks", [&](animation_data& content) {
    anim_clip* clip = content.find(clip_);
    // Refuse to merge into a group that already exists.
    if (!clip || clip->find_group(*path, component_name))
      return false;
    anim_group* group = clip->find_group(target, component_name);
    if (!group)
      return false;
    group->target = *path;
    return true;
  });
}

bool animation_session::record(context& ctx, editor_command& cmd, uint64_t merge_id) {
  if (!recording_)
    return false;
  const std::vector<edited_property> edits = cmd.edited_properties(ctx);
  object* root = resolve_object(ctx, root_);
  if (edits.empty() || !root)
    return false;

  struct pending {
    property_ref property;
    std::vector<std::string> target;
    std::string component;
    std::string field;
    anim_value before;
  };
  std::vector<pending> keys;
  cmd.revert_live(ctx); // so "before" is the value from before the gesture
  for (const edited_property& e : edits) {
    object* obj = e.target.scene_name.id == root_.scene_name.id ? resolve_object(ctx, e.target) : nullptr;
    component* comp = obj && e.component.id ? obj->find_component(e.component) : nullptr;
    if (!obj || (e.component.id && !comp))
      return cmd.redo(ctx), false;
    const dynamic& target = comp ? static_cast<const dynamic&>(*comp) : static_cast<const dynamic&>(*obj);
    const auto info = find_animatable_field(target, e.field);
    const auto path = path_below(*root, *obj);
    const auto field_name = lookup_registered_key_name(e.field.id);
    const auto component_name =
        e.component.id ? lookup_registered_key_name(e.component.id) : std::optional<std::string>{std::string{}};
    if (!info || !path || !field_name || !component_name)
      return cmd.redo(ctx), false;
    property_ref property{obj, comp, e.component, e.field, info->type, false};
    auto before = property.read();
    if (!before)
      return cmd.redo(ctx), false;
    keys.push_back({property, *path, *component_name, *field_name, std::move(*before)});
  }

  for (const pending& k : keys)
    preview_.remember(root_, k.property);
  cmd.redo(ctx);

  edit(
      ctx, cmd.label() + " (key)",
      [&](animation_data& content) {
        bool changed = false;
        for (const pending& k : keys) {
          const auto value = k.property.read();
          anim_clip* clip = content.find(clip_);
          if (!value || !clip)
            continue;
          const anim_group* group = clip->find_group(k.target, k.component);
          const bool new_track = !group || std::none_of(group->tracks.begin(), group->tracks.end(),
                                                [&](const anim_track& t) { return t.field == k.field; });
          anim_key key;
          // The first key of a track also pins where it started from.
          if (new_track && frame_ > 0) {
            key.value = k.before;
            content.set_key(clip_, k.target, k.component, k.field, k.property.type, key);
          }
          key.frame = frame_;
          key.value = *value;
          // Keep the interpolation of a key being replaced.
          if (anim_clip* now = content.find(clip_))
            if (anim_group* g = now->find_group(k.target, k.component))
              if (anim_track* track = g->find_track(k.field))
                for (const anim_key& old : track->keys)
                  if (old.frame == frame_) {
                    key.interp = old.interp;
                    key.bezier = old.bezier;
                  }
          changed |= content.set_key(clip_, k.target, k.component, k.field, k.property.type, key);
        }
        return changed;
      },
      merge_id);
  return true;
}

} // namespace bdg::genie
