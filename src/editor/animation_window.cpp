// MIT License © 2026 Binary Dice Games
/// @file animation_window.cpp
#include "src/imgui/ui_scale.hpp"
#include "src/editor/animation_window.hpp"
#include "src/events/event_manager.hpp"

#include "src/editor/animation_session.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <context/context.hpp>
#include <ui/forms/form.hpp>
#include <ui/ui_importer.hpp>

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kAnimationWindowLayout = R"json({
  "type": "Window", "title": "Animation", "width": 640, "height": 260,
  "children": {
    "vbox": { "type": "VerticalLayout", "height": -1, "children": {
      "toolbar": { "type": "HorizontalLayout", "spacing": 4.0, "order": 0, "children": {
        "record": { "type": "Button", "label": "", "tooltip": "Record: property edits become keys", "order": 0 },
        "prev": { "type": "Button", "label": "", "tooltip": "Previous key", "order": 1 },
        "play": { "type": "Button", "label": "", "tooltip": "Preview the animation", "order": 2 },
        "next": { "type": "Button", "label": "", "tooltip": "Next key", "order": 3 },
        "frame": { "type": "DragInt", "label": "##frame", "value": 0, "min": 0, "max": 30, "width": 60,
                   "live": true, "order": 4 },
        "clip": { "type": "Combo", "label": "##clip", "items": "", "value": 0, "width": 180, "order": 5 },
        "add": { "type": "Button", "label": "", "tooltip": "New animation", "order": 6 },
        "duplicate": { "type": "Button", "label": "", "tooltip": "Duplicate the animation", "order": 7 },
        "rename": { "type": "Button", "label": "", "tooltip": "Rename the animation", "order": 8 },
        "remove": { "type": "Button", "label": "", "tooltip": "Delete the animation", "order": 9 },
        "to_start": { "type": "Button", "label": "",
          "tooltip": "Close the loop: copy every track's first key to the last frame", "order": 10 },
        "spring": { "type": "Spring", "order": 11 },
        "duration": { "type": "DragInt", "label": "##duration", "value": 30, "min": 1, "max": 100000, "width": 60,
                      "tooltip": "Length in frames", "order": 12 },
        "loop": { "type": "Button", "label": "", "tooltip": "Loop", "order": 13 }
      } },
      "timeline": { "type": "Timeline", "height": -1, "order": 1 }
    } }
  }
})json";

constexpr const char* kRenameLayout = R"json({
  "type": "Window", "title": "Rename Animation", "modal": true, "width": 340, "height": 110,
  "flags": "NoResize|NoCollapse", "closable": true,
  "children": { "vbox": { "type": "VerticalLayout", "spacing": 8, "children": {
    "name": { "type": "InputText", "label": "##name", "value": "", "width": -1, "order": 0 },
    "buttons": { "type": "HorizontalLayout", "spacing": 8, "order": 1, "children": {
      "ok": { "type": "Button", "label": "Rename", "order": 0, "shortcut": "Enter" },
      "cancel": { "type": "Button", "label": "Cancel", "order": 1, "shortcut": "Esc" } } }
  } } }
})json";

/// @brief Every frame holding a key in @p clip, sorted and unique.
std::vector<int32_t> key_frames(const anim_clip& clip) {
  std::vector<int32_t> frames;
  for (const anim_group& group : clip.groups)
    for (const anim_track& track : group.tracks)
      for (const anim_key& key : track.keys)
        frames.push_back(key.frame);
  std::sort(frames.begin(), frames.end());
  frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
  return frames;
}

/// @brief The object holding the AnimationComponent that covers @p ref.
std::optional<object_ref> animated_root(context& gs, const object_ref& ref) {
  for (object* obj = resolve_object(gs, ref); obj;) {
    if (obj->find_component("AnimationComponent"_key))
      return object_ref{ref.scene_name, obj->id()};
    auto parent = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
    obj = parent ? parent->parent : nullptr;
  }
  return std::nullopt;
}

} // namespace

animation_window::animation_window(dynamic&& base) : form(std::move(base)) {}

animation_window::~animation_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(history_sub_);
      gs.event_manager->unsubscribe(select_sub_);
    }
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

void animation_window::on_init() {
  internal_root_key_ = next_available_key("__form_animation_window_");
  auto tree = wish::import_json(kAnimationWindowLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  const std::pair<const char*, std::string> widgets[] = {{"vbox.toolbar.record", genie_icon("record")},
      {"vbox.toolbar.prev", wish_icon("chevron_left")}, {"vbox.toolbar.play", wish_icon("play")},
      {"vbox.toolbar.next", wish_icon("chevron_right")}, {"vbox.toolbar.add", wish_icon("add")},
      {"vbox.toolbar.duplicate", wish_icon("copy")}, {"vbox.toolbar.rename", wish_icon("edit")},
      {"vbox.toolbar.remove", wish_icon("delete")}, {"vbox.toolbar.to_start", wish_icon("sync")},
      {"vbox.toolbar.loop", wish_icon("refresh")}, {"vbox.toolbar.frame", {}}, {"vbox.toolbar.clip", {}},
      {"vbox.toolbar.duration", {}}};
  for (const auto& widget : widgets)
    tree.with(widget.first, [&](const auto& e) {
      elements_[widget.first] = e;
      widgets_[e->template as<key_t>("__wish_id"_key).id] = widget.first;
      if (!widget.second.empty())
        (*e)["icon"_key] = widget.second;
    });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    auto on_change = [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      auto& gs = static_cast<context&>(*sess_lock);
      follow_selection(gs);
      refresh(gs);
    };
    history_sub_ = gs.event_manager->subscribe(editor_manager::kHistoryChannel, on_change);
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, on_change);
  }
  follow_selection(gs);
  refresh(gs);
}

wish::ui_element_ptr animation_window::element(const std::string& path) const {
  auto it = elements_.find(path);
  return it == elements_.end() ? wish::ui_element_ptr{} : it->second;
}

void animation_window::follow_selection(context& gs) {
  if (!gs.animation_session || !gs.editor_manager || gs.animation_session->recording())
    return;
  const auto selection = gs.editor_manager->current_selection();
  if (!selection || gs.editor_manager->in_play_session())
    return;
  if (const auto root = animated_root(gs, *selection))
    if (gs.animation_session->set_target(gs, *root))
      return;
  gs.animation_session->stop(gs);
}

void animation_window::refresh(context& gs) {
  if (!gs.animation_session)
    return;
  animation_session& session = *gs.animation_session;
  session.refresh(gs);
  const auto content = session.active() ? session.data(gs) : nullptr;
  const anim_clip* clip = content ? content->find(session.clip()) : nullptr;

  std::string items;
  int32_t selected = 0;
  clip_names_.clear();
  if (content)
    for (const anim_clip& c : content->clips) {
      if (c.name == session.clip())
        selected = static_cast<int32_t>(clip_names_.size());
      items += (clip_names_.empty() ? "" : "\n") + c.name;
      clip_names_.push_back(c.name);
    }
  (*element("vbox.toolbar.clip"))["items"_key] = items;
  (*element("vbox.toolbar.clip"))["value"_key] = selected;
  (*element("vbox.toolbar.record"))["checked"_key] = session.recording();
  (*element("vbox.toolbar.record"))["icon_color"_key] = std::string{"#EB5050"};
  (*element("vbox.toolbar.play"))["checked"_key] = session.playing();
  (*element("vbox.toolbar.play"))["icon"_key] = wish_icon(session.playing() ? "pause" : "play");
  (*element("vbox.toolbar.frame"))["value"_key] = session.frame();
  (*element("vbox.toolbar.frame"))["max"_key] = clip ? clip->duration : 0;
  (*element("vbox.toolbar.duration"))["value"_key] = clip ? clip->duration : 0;
  (*element("vbox.toolbar.loop"))["checked"_key] = clip && clip->loop;
  for (const char* name : {"record", "prev", "play", "next", "add", "duplicate", "rename", "remove", "to_start", "loop"})
    (*element(std::string{"vbox.toolbar."} + name))["enabled"_key] = session.active();
}

// ── Rename modal ─────────────────────────────────────────────────────────────

void animation_window::open_rename(const std::string& clip) {
  if (!rename_root_.empty())
    return;
  rename_root_ = next_available_key("__genie_animation_rename_");
  auto tree = wish::import_json(kRenameLayout);
  rename_ids_.clear();
  for (auto& [path, elem] : tree) {
    const key_t id = bison::rmi::shared::generate_id();
    ctx().put_object(id, elem);
    elem["__wish_id"_key] = id;
    rename_ids_[path] = id;
  }
  auto root = tree[""];
  (*tree["vbox.name"])["value"_key] = clip;
  rename_from_ = clip;
  rename_to_ = clip;
  sess().ui_objects.merge(std::move(tree), rename_root_);
  (*root)["__path__"_key] = rename_root_;
  sess().top_level_objects[key_t{rename_root_}] = root;
  sess().top_level_handlers[key_t{rename_root_}] = this;
}

bool animation_window::on_rename_event(
    context& gs, key_t widget_id, key_t event_name, const dynamic& payload) {
  auto is = [&](const char* path) {
    auto it = rename_ids_.find(path);
    return it != rename_ids_.end() && it->second.id == widget_id.id;
  };
  const bool clicked = event_name == "clicked"_key || event_name == "pressed"_key;
  if (is("") && event_name == "closed"_key) {
    // The modal really closed: only now drop its objects.
    for (const auto& [path, id] : rename_ids_)
      ctx().objects.erase(id.id);
    rename_ids_.clear();
    remove_objects_at(rename_root_);
    rename_root_.clear();
  } else if (is("vbox.name") && event_name == "changed"_key) {
    rename_to_ = payload.get_as<std::string>("value"_key, std::string{});
  } else if (is("vbox.buttons.ok") && clicked) {
    gs.animation_session->select_clip(gs, rename_from_);
    if (gs.animation_session->edit(gs, "Rename Animation",
            [&](animation_data& data) { return data.rename_clip(rename_from_, rename_to_); }))
      gs.animation_session->select_clip(gs, rename_to_);
    refresh(gs);
    request_close_at(rename_root_);
  } else if (is("vbox.buttons.cancel") && clicked) {
    request_close_at(rename_root_);
  } else {
    return is("") || is("vbox") || is("vbox.name") || is("vbox.buttons");
  }
  return true;
}

void animation_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (!gs.animation_session || !gs.animation_session->active())
    return;
  animation_session& session = *gs.animation_session;
  const std::string clip_name = session.clip();
  const bool clicked = event_name == "clicked"_key;
  const bool changed = event_name == "changed"_key;

  if (on_rename_event(gs, widget_id, event_name, payload))
    return;
  auto widget = widgets_.find(widget_id.id);
  if (widget == widgets_.end())
    return;
  const std::string& path = widget->second;
  if (path == "vbox.toolbar.clip" && changed) {
    const int32_t index = payload.get_as<int32_t>("value"_key, 0);
    if (index >= 0 && index < static_cast<int32_t>(clip_names_.size()))
      session.select_clip(gs, clip_names_[static_cast<size_t>(index)]);
  } else if (path == "vbox.toolbar.add" && clicked) {
    std::string name;
    const auto content = session.data(gs);
    for (int n = 1; name.empty() || (content && content->find(name)); ++n)
      name = "animation" + std::to_string(n);
    if (session.edit(gs, "Add Animation", [&](animation_data& data) { return data.add_clip(name); }))
      session.select_clip(gs, name);
  } else if (path == "vbox.toolbar.remove" && clicked) {
    session.edit(gs, "Delete Animation", [&](animation_data& data) { return data.remove_clip(clip_name); });
  } else if (path == "vbox.toolbar.duplicate" && clicked) {
    const auto content = session.data(gs);
    std::string name = clip_name + " copy";
    for (int n = 2; content && content->find(name); ++n)
      name = clip_name + " copy " + std::to_string(n);
    if (session.edit(gs, "Duplicate Animation", [&](animation_data& data) {
          const anim_clip* source = data.find(clip_name);
          if (!source)
            return false;
          anim_clip copy = *source;
          copy.name = name;
          data.clips.push_back(std::move(copy));
          return true;
        }))
      session.select_clip(gs, name);
  } else if (path == "vbox.toolbar.rename" && clicked) {
    open_rename(clip_name);
  } else if (path == "vbox.toolbar.to_start" && clicked) {
    session.edit(gs, "Copy First Key to End", [&](animation_data& data) {
      anim_clip* clip = data.find(clip_name);
      if (!clip)
        return false;
      for (anim_group& group : clip->groups)
        for (anim_track& track : group.tracks) {
          if (track.keys.empty())
            continue;
          anim_key key = track.keys.front();
          key.frame = clip->duration;
          data.set_key(clip_name, group.target, group.component, track.field, track.type, key);
        }
      return true;
    });
  } else if (path == "vbox.toolbar.play" && clicked) {
    session.set_playing(gs, !session.playing());
  } else if (path == "vbox.toolbar.record" && clicked) {
    session.set_playing(gs, false);
    session.set_recording(gs, !session.recording());
  } else if (path == "vbox.toolbar.frame" && changed) {
    session.set_frame(gs, payload.get_as<int32_t>("value"_key, 0));
  } else if ((path == "vbox.toolbar.prev" || path == "vbox.toolbar.next") && clicked) {
    const auto content = session.data(gs);
    if (const anim_clip* clip = content ? content->find(clip_name) : nullptr) {
      const auto frames = key_frames(*clip);
      if (path == "vbox.toolbar.next") {
        const auto it = std::upper_bound(frames.begin(), frames.end(), session.frame());
        if (it != frames.end())
          session.set_frame(gs, *it);
      } else {
        const auto it = std::lower_bound(frames.begin(), frames.end(), session.frame());
        if (it != frames.begin())
          session.set_frame(gs, *std::prev(it));
      }
    }
  } else if (path == "vbox.toolbar.duration" && changed) {
    const int32_t duration = std::max(payload.get_as<int32_t>("value"_key, 1), 1);
    // One drag of the field is one undo step.
    session.edit(
        gs, "Set Animation Length",
        [&](animation_data& data) {
          anim_clip* clip = data.find(clip_name);
          if (clip)
            clip->duration = duration;
          return clip != nullptr;
        },
        widget_id.id);
  } else if (path == "vbox.toolbar.loop" && clicked) {
    session.edit(gs, "Set Animation Loop", [&](animation_data& data) {
      anim_clip* clip = data.find(clip_name);
      if (clip)
        clip->loop = !clip->loop;
      return clip != nullptr;
    });
  }
  refresh(gs);
}

void register_animation_window() {
  auto proto = dynamic_ptr{"AnimationWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("AnimationWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Record and edit the animations of the selected Animation Component. See "
      "spec/37_animation_system/DESIGN.md."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
                    dynamic::make_factory<animation_window>("genie"_key, "AnimationWindow"_key));
}

} // namespace bdg::genie
