// MIT License © 2026 Binary Dice Games
/// @file asset_preview.cpp
#include "src/imgui/asset_preview.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/render/deferred_renderer.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr int kPreviewSlot = 8001;           ///< Pass slot, clear of the frame's views.
constexpr uint64_t kOutputId = 0x67656e69'70727677ull;
constexpr float kLongestStep = 1.0f / 15.0f; ///< Seconds; the editor may have been idle.
constexpr float kFramesPerSecond = 60.0f;    ///< That `"camera_velocity"` is meant for.
constexpr float kCameraReach = 60.0f;        ///< World units the camera moves to each side.

template <typename T>
void combine(size_t& seed, const T& value) {
  seed ^= std::hash<T>{}(value) + 0x9e3779b9u + (seed << 6) + (seed >> 2);
}

/// @brief A widget's `"value"` as parameter components; empty for text.
std::vector<float> widget_value(const dynamic& widget) {
  const field* f = widget.findField("value"_key);
  if (!f)
    return {};
  if (f->is<bool>())
    return {f->as<bool>() ? 1.0f : 0.0f};
  if (f->is<int32_t>())
    return {static_cast<float>(f->as<int32_t>())};
  if (f->is<float>())
    return {f->as<float>()};
  if (f->is<std::vector<float>>())
    return f->as<std::vector<float>>();
  return {};
}

/// @brief Goes from 0 to 1, back to -1 and to 0 as @p t goes from 0 to 4.
float back_and_forth(double t) {
  const double at = std::fmod(t + 1.0, 4.0);
  return static_cast<float>(at < 2.0 ? at - 1.0 : 3.0 - at);
}

std::string first_line(const std::string& text) {
  return text.substr(0, text.find('\n'));
}

} // namespace

void register_asset_preview_element() {
  auto proto = dynamic_ptr{"AssetPreview"_rkey, {}};
  proto->addField("asset"_rkey,
      field{std::string{}, attr<DisplayName>("Asset"),
          attr<Description>("Path of the post effect or sprite shader shown."), attr<Category>("Data")});
  proto->addField("height"_rkey,
      field{240.0f, attr<DisplayName>("Height"), attr<Description>("Largest height of the picture in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Asset Preview"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Live picture of a post effect or sprite shader (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "AssetPreview"_key));
}

asset_preview& asset_preview_of(context& gs) {
  if (!gs.asset_preview)
    gs.asset_preview = std::make_shared<asset_preview>();
  return *gs.asset_preview;
}

void asset_preview::set_asset(const std::string& path, std::vector<parameter_row> rows) {
  rows_ = std::move(rows);
  if (path != path_) {
    path_ = path;
    first_rows_.clear();
    shown_ = false;
  }
  for (const auto& [name, value] : row_values())
    first_rows_.try_emplace(name, value);
}

preview_values asset_preview::row_values() {
  preview_values out;
  for (const parameter_row& row : rows_)
    if (const auto widget = row.widget.lock())
      if (auto value = widget_value(*widget); !value.empty())
        out[row.name] = std::move(value);
  return out;
}

ImTextureID asset_preview::fail(const std::string& message) {
  message_ = message;
  still_key_.reset();
  return {};
}

ImTextureID asset_preview::update(wish::imgui_renderer& r, context& gs, const view& v) {
  wants_frames_ = false;
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu)
    return fail("This renderer has no previews.");
  if (drawn_frame_ == gpu->frames_presented() + 1 && message_.empty() && texture_)
    return texture_; // drawn twice in one frame
  drawn_frame_ = gpu->frames_presented() + 1;

  const auto meta_time = write_time_of(asset_preview_meta(gs, path_));
  if (!scene_)
    scene_ = std::make_unique<asset_preview_scene>("__asset_preview", kPreviewSlot);
  if (!shown_ || meta_time != meta_time_) {
    if (!shown_) {
      scene_->release(*gpu);
      restart_ = true;
    }
    scene_->show(gs, path_);
    meta_time_ = meta_time;
    shown_ = true;
    warm_ = false;
  }

  std::string error;
  const auto status = scene_->poll(gs, error);
  if (status == asset_preview_scene::status::failed)
    return fail("No preview: " + error + ".");
  if (status == asset_preview_scene::status::loading) {
    wants_frames_ = true;
    return fail("Loading...");
  }
  if (scene_->revision() != revision_) {
    revision_ = scene_->revision();
    still_key_.reset();
    warm_ = false; // it may have other textures
  }

  // A row that was moved wins over the preview values.
  preview_values values = row_values();
  if (use_settings_)
    std::erase_if(values, [&](const auto& entry) {
      const auto first = first_rows_.find(entry.first);
      return scene_->settings().params.count(entry.first) != 0 && first != first_rows_.end() &&
             first->second == entry.second;
    });
  scene_->set_bare(v.bare);
  scene_->set_values(gs, use_settings_, values);

  if (!warm_) {
    warm_ = scene_->warm_up(r, gs, v.size);
    ++renders_;
    wants_frames_ = true;
    if (!warm_)
      return texture_ && message_.empty() ? texture_ : fail("Loading...");
    restart_ = true;
  }

  asset_preview_scene::target out{v.size, {}, kOutputId, nullptr};
  if (playing_) {
    still_key_.reset();
    if (restart_) {
      scene_->reset(*gpu);
      time_ = 0.0;
      frame_ = 0;
    } else {
      time_ += std::clamp(v.seconds, 0.0f, kLongestStep);
    }
    // The hero goes around a figure of eight; the camera moves at its speed.
    const float t = static_cast<float>(time_);
    const vec2 velocity = scene_->settings().camera_velocity;
    const float speed = std::hypot(velocity.x, velocity.y) * kFramesPerSecond;
    const vec2 camera = speed > 0.0f
                            ? velocity * (kFramesPerSecond / speed * kCameraReach * back_and_forth(time_ * speed / kCameraReach))
                            : vec2{0.0f, 0.0f};
    scene_->set_offsets({48.0f * std::sin(t * 3.0f), 18.0f * std::sin(t * 6.0f)}, camera);
    out.inputs = {1.0 + time_, frame_++, v.pointer};
    if (!scene_->render(r, gs, out))
      return fail("This renderer has no previews.");
    ++renders_;
    wants_frames_ = true;
  } else {
    size_t key = 0;
    combine(key, v.size);
    combine(key, v.bare);
    combine(key, use_settings_);
    for (const auto& [name, value] : values) {
      combine(key, name);
      for (float f : value)
        combine(key, f);
    }
    if (restart_)
      still_key_.reset();
    if (still_key_ == key)
      return texture_;
    for (int i = 0; i < scene_->frames(); ++i) {
      if (!scene_->render_still(r, gs, i, out))
        return fail("This renderer has no previews.");
      ++renders_;
    }
    still_key_ = key;
  }
  restart_ = false;

  if (!v.bare && !scene_->took_part()) {
    const std::string why = first_line(scene_->report().error);
    wants_frames_ = false;
    texture_ = {};
    const auto kept = still_key_;
    fail(why.empty() ? "Drawn with the built-in shader on this renderer: write the source in the new form "
                       "(docs/examples.md) to see it here."
                     : "It does not compile: " + why);
    still_key_ = kept; // no need to try again until something changes
    return {};
  }
  message_.clear();
  texture_ = scene_->report().texture;
  return texture_;
}

void asset_preview::collect(wish::imgui_renderer& r) {
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu || !scene_ || gpu->frames_presented() < drawn_frame_ + kIdleFrames)
    return;
  scene_->release(*gpu);
  scene_.reset();
  gpu->release_gpu_targets(kOutputId);
  texture_ = {};
  still_key_.reset();
  shown_ = false;
  warm_ = false;
}

void render_asset_preview(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  asset_preview& preview = asset_preview_of(gs);
  const std::string path = node.get_as<std::string>("asset"_key, std::string{});
  if (path != preview.path())
    preview.set_asset(path, {});

  const float width = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
  const float side = std::max(std::min(width, node.get_as<float>("height"_key, 240.0f)), 32.0f);
  const ImVec2 corner = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##asset_preview", ImVec2(width, side));
  const bool visible = ImGui::IsItemVisible();
  const bool held = ImGui::IsItemActive();
  const bool hovered = ImGui::IsItemHovered();
  if (hovered && !held)
    ImGui::SetItemTooltip("Hold the mouse button to see the scene without it.");
  if (visible) {
    const ImVec2 at{corner.x + (width - side) * 0.5f, corner.y};
    const ImVec2 end{at.x + side, at.y + side};
    asset_preview::view v;
    // Steps, or resizing the panel would make new targets on every frame.
    v.size = std::max(32, static_cast<int>(std::ceil(side / 32.0f)) * 32);
    const ImGuiIO& io = ImGui::GetIO();
    v.seconds = io.DeltaTime;
    v.bare = held;
    const float u = (io.MousePos.x - at.x) / side, w = (io.MousePos.y - at.y) / side;
    if (hovered && u >= 0.0f && u <= 1.0f && w >= 0.0f && w <= 1.0f)
      v.pointer = {u, w, 0.0f, 1.0f};
    const ImTextureID picture = preview.update(r, gs, v);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, end, IM_COL32(30, 33, 40, 255));
    if (picture) {
      dl->AddImage(picture, at, end);
    } else {
      const float wrap = side - 16.0f;
      const char* text = preview.message().c_str();
      const ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, wrap);
      dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
          {at.x + (side - size.x) * 0.5f, at.y + std::max(8.0f, (side - size.y) * 0.5f)}, IM_COL32(220, 224, 232, 255),
          text, nullptr, wrap);
    }
    // The editor draws only when something changes.
    if (preview.wants_frames())
      gs.dirty.store(std::max(gs.dirty.load(std::memory_order_acquire), 2), std::memory_order_release);
  }

  if (ImGui::Button(preview.playing() ? "Pause###play" : "Play###play"))
    preview.set_playing(!preview.playing());
  ImGui::SetItemTooltip(preview.playing() ? "Show a still picture, as in the Assets panel." : "Run the clock.");
  ImGui::SameLine();
  if (ImGui::Button("Restart"))
    preview.restart();
  if (preview.has_settings()) {
    ImGui::SameLine();
    bool use = preview.use_settings();
    if (ImGui::Checkbox("Preview values", &use))
      preview.set_use_settings(use);
    ImGui::SetItemTooltip("Use the values its .meta has for previews. A parameter you change shows your value.");
  }
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
