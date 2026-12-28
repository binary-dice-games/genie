// MIT License © 2026 Binary Dice Games
/// @file media_preview.cpp
#include "src/imgui/media_preview.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/assets/asset_manager.hpp"
#include "src/imgui/ui_scale.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/video_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/video/ogg_video_decoder.hpp"
#include "src/video/video_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

const char* const kDefaultFontSample =
    "The quick brown fox jumps over the lazy dog.\n"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ\n"
    "abcdefghijklmnopqrstuvwxyz\n"
    "0123456789 .,:;!?'\"()[]{}&@#%+-=*/";

namespace {

constexpr ImU32 kBackColor = IM_COL32(30, 33, 40, 255);
constexpr ImU32 kTextColor = IM_COL32(220, 224, 232, 255);
constexpr ImU32 kAxisColor = IM_COL32(255, 255, 255, 40);
constexpr ImU32 kWaveColor = IM_COL32(96, 163, 214, 255);
constexpr ImU32 kPlayedColor = IM_COL32(255, 196, 64, 255);
constexpr float kMinFontSize = 8.0f, kMaxFontSize = 128.0f;

void register_element(key_t name, const char* title, const char* help, float height) {
  auto proto = dynamic_ptr{name, {}};
  proto->addField("asset"_rkey,
      field{std::string{}, attr<DisplayName>("Asset"), attr<Description>("Resource path of the file shown."),
          attr<Category>("Data")});
  proto->addField("height"_rkey,
      field{height, attr<DisplayName>("Height"), attr<Description>("Largest height of the picture in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>(title));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(help));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key, dynamic::make_factory<wish::ui_element>("wish"_key, name));
}

context& context_of(const wish::context& s) {
  return const_cast<context&>(static_cast<const context&>(s));
}

std::string asset_of(const wish::ui_element& node) {
  return node.get_as<std::string>("asset"_key, std::string{});
}

/// @brief The editor draws only when something changes: ask for more frames.
void keep_drawing(context& gs) {
  gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
}

/// @brief Loads the asset @p path; whether its file is good, or nullopt while
///        it is loading.
std::optional<bool> loaded(context& gs, const std::string& path, key_t klass) {
  try {
    const asset_ptr a = gs.asset_manager ? gs.asset_manager->load(path, klass) : nullptr;
    if (a && a->state() == "loading"_key)
      return std::nullopt;
    return a && a->state() == "loaded"_key;
  } catch (const std::exception&) {
    return false;
  }
}

void centered_text(ImDrawList* dl, ImVec2 at, ImVec2 size, const char* text) {
  const float wrap = std::max(size.x - 16.0f, 16.0f);
  const ImVec2 extent = ImGui::CalcTextSize(text, nullptr, false, wrap);
  dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
      {at.x + (size.x - extent.x) * 0.5f, at.y + std::max(0.0f, (size.y - extent.y) * 0.5f)}, kTextColor, text, nullptr,
      wrap);
}

std::string clock_text(double seconds) {
  const int tenths = static_cast<int>(std::max(seconds, 0.0) * 10.0);
  char out[32];
  std::snprintf(out, sizeof out, "%d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
  return out;
}

/// @brief The wave in the box at @p at, up to @p played (0 to 1) highlighted.
void draw_wave(ImDrawList* dl, ImVec2 at, ImVec2 size, const waveform& wave, float played) {
  const float middle = at.y + size.y * 0.5f, reach = size.y * 0.5f - 2.0f;
  dl->AddLine({at.x, middle}, {at.x + size.x, middle}, kAxisColor);
  const int columns = std::max(static_cast<int>(size.x), 1);
  const size_t count = wave.peaks.size();
  for (int x = 0; x < columns; ++x) {
    const size_t from = count * static_cast<size_t>(x) / static_cast<size_t>(columns);
    const size_t to = std::max(from + 1, count * static_cast<size_t>(x + 1) / static_cast<size_t>(columns));
    waveform::peak p = wave.peaks[from];
    for (size_t i = from + 1; i < to; ++i)
      p = {std::min(p.low, wave.peaks[i].low), std::max(p.high, wave.peaks[i].high)};
    const float top = middle - std::clamp(p.high, -1.0f, 1.0f) * reach;
    const float bottom = middle - std::clamp(p.low, -1.0f, 1.0f) * reach;
    const float left = at.x + static_cast<float>(x);
    dl->AddRectFilled({left, top}, {left + 1.0f, std::max(bottom, top + 1.0f)},
        static_cast<float>(x) < played * size.x ? kPlayedColor : kWaveColor);
  }
}

} // namespace

// ── media_preview ────────────────────────────────────────────────────────────

/// A video_manager of its own, playing one object of a scene nobody else
/// knows: the edited scene's manager only keeps what is in that scene.
struct media_preview::video_player {
  video_manager_ptr manager;
  std::shared_ptr<scene> stage;
  std::shared_ptr<object> actor;
  video_component* video = nullptr;
  bool priming = true; ///< Running, muted, until the first frame is there.
};

media_preview::media_preview() = default;

media_preview::~media_preview() {
  if (wave_cancel_)
    wave_cancel_->store(true);
  if (duration_cancel_)
    duration_cancel_->store(true);
}

media_preview& media_preview_of(context& gs) {
  if (!gs.media_preview)
    gs.media_preview = std::make_shared<media_preview>();
  return *gs.media_preview;
}

void media_preview::show_audio(context& gs, const std::string& path) {
  audio_frame_ = ImGui::GetFrameCount();
  std::error_code ec;
  const std::filesystem::path file = gs.resource_dir / path;
  const auto time = std::filesystem::last_write_time(file, ec);
  if (path != audio_path_ || time != audio_time_) {
    end_audio(gs);
    audio_frame_ = ImGui::GetFrameCount();
    audio_path_ = path;
    audio_time_ = time;
    wave_cancel_ = std::make_shared<std::atomic<bool>>(false);
    wave_job_ = std::async(std::launch::async,
        [file, cancel = wave_cancel_] { return read_waveform(file, 4096, cancel.get()); });
  }
  if (wave_job_.valid() && wave_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    wave_ = wave_job_.get();
    wave_state_ = wave_ ? wave_state::ready : wave_state::failed;
  }
}

void media_preview::toggle_audio(context& gs) {
  if (!gs.audio_manager || wave_state_ != wave_state::ready)
    return;
  const auto at = gs.audio_manager->preview();
  if (!at || at->ended)
    gs.audio_manager->start_preview(gs.resource_dir / audio_path_);
  else
    gs.audio_manager->pause_preview(at->playing);
}

void media_preview::seek_audio(context& gs, double seconds) {
  if (!gs.audio_manager || wave_state_ != wave_state::ready)
    return;
  const auto at = gs.audio_manager->preview();
  if (!at || at->ended)
    gs.audio_manager->start_preview(gs.resource_dir / audio_path_, seconds);
  else
    gs.audio_manager->seek_preview(seconds);
}

void media_preview::end_audio(context& gs) {
  if (gs.audio_manager)
    gs.audio_manager->stop_preview();
  if (wave_cancel_)
    wave_cancel_->store(true);
  wave_job_ = {}; // waits for the job, which stops within a chunk
  wave_cancel_.reset();
  wave_.reset();
  wave_state_ = wave_state::loading;
  audio_path_.clear();
  audio_frame_ = -1;
}

void media_preview::show_video(wish::imgui_renderer& r, context& gs, const std::string& path) {
  if (path != video_path_) {
    end_video(r);
    video_path_ = path;
    duration_cancel_ = std::make_shared<std::atomic<bool>>(false);
    duration_job_ = std::async(std::launch::async, [file = gs.resource_dir / path, cancel = duration_cancel_] {
      ogg_video_decoder decoder;
      return decoder.open(file) ? decoder.scan_duration(cancel.get()) : 0.0;
    });
  }
  video_frame_ = ImGui::GetFrameCount();
  if (duration_job_.valid()) {
    if (duration_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
      video_duration_ = duration_job_.get();
    else
      keep_drawing(gs);
  }
  if (video_failed_ || !gs.audio_manager)
    return;
  if (!video_) {
    const auto good = loaded(gs, path, "VideoAsset"_key);
    if (!good) {
      keep_drawing(gs);
      return;
    }
    video_failed_ = !*good;
    if (video_failed_)
      return;
    auto player = std::make_unique<video_player>();
    player->manager = video_manager::instantiate(gs.asset_manager, gs.audio_manager, gs.resource_dir);
    player->stage = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    player->actor = object::create("Preview");
    auto video = dynamic::instantiate<video_component>("genie"_key, "VideoComponent"_key);
    player->video = video.get();
    player->actor->set_component("VideoComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(video)});
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    lyr->add_object("Preview"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(player->actor)});
    player->stage->add_layer("Preview"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    player->video->set_video_name(path);
    player->video->play();
    video_ = std::move(player);
  }

  video_component& video = *video_->video;
  if (video_seek_ && !video_->priming) {
    // A new track, begun there and primed like the first one.
    video_->manager->set_start_time(video_->actor->id(), *video_seek_);
    video.play();
    video_->priming = true;
    video_position_ = *video_seek_;
    video_seek_.reset();
    video_version_ = 0;
  } else if (video_resume_ && !video_scrubbing_ && !video_->priming) {
    video_resume_ = false;
    if (video.play_state() == "paused"_key)
      video.set_play_state("playing"_key);
  }
  video["muted"_key] = video_muted_ || video_->priming;
  video_->manager->tick(*video_->stage);
  gs.audio_manager->set_video_audio_spatialized(video_->actor->id(), false);
  const auto frame = video_->manager->current_frame(video_->actor->id());
  if (video_->priming) {
    if (frame.rgba_pixels) {
      video_->priming = false;
      if (video.play_state() == "playing"_key)
        video.pause();
      video_->manager->tick(*video_->stage); // before any more of it is heard
    } else if (video.play_state() == "stopped"_key) {
      video_failed_ = true; // it ended without a frame
      video_.reset();
      return;
    }
  }
  if (video_playing() || video_->priming || video_seek_ || video_resume_)
    keep_drawing(gs);
  if (!video_->priming && !video_seek_) {
    if (video.play_state() == "stopped"_key && video_duration_ > 0.0)
      video_position_ = video_duration_; // it has ended
    else if (frame.rgba_pixels)
      video_position_ = frame.pts_seconds;
  }

  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu || !frame.rgba_pixels)
    return; // after a restart the last picture stays until there is a new one
  const ImVec2 size{static_cast<float>(frame.width), static_cast<float>(frame.height)};
  if (video_texture_ && (size.x != video_size_.x || size.y != video_size_.y)) {
    gpu->destroy_dynamic_texture(video_texture_);
    video_texture_ = nullptr;
  }
  video_size_ = size;
  const bool fresh = !video_texture_;
  if (fresh)
    video_texture_ = gpu->create_dynamic_texture(frame.width, frame.height);
  if (fresh || frame.version != video_version_) {
    gpu->update_dynamic_texture(video_texture_, frame.rgba_pixels);
    video_version_ = frame.version;
  }
  video_picture_ = gpu->dynamic_texture_handle(video_texture_);
  if (!video_picture_)
    keep_drawing(gs); // some backends have it a few frames later
}

bool media_preview::video_playing() const {
  return video_ && !video_->priming && video_->video->play_state() == "playing"_key;
}

void media_preview::seek_video(double seconds, bool held) {
  if (!video_ || video_duration_ <= 0.0)
    return;
  seconds = std::clamp(seconds, 0.0, video_duration_);
  if (held) {
    if (video_scrubbing_ && seconds == video_last_seek_)
      return; // the slider is held still
    if (!video_scrubbing_)
      video_resume_ = video_resume_ || video_playing();
    video_last_seek_ = seconds;
  } else {
    video_resume_ = video_resume_ || video_playing();
  }
  video_scrubbing_ = held;
  video_seek_ = seconds;
}

void media_preview::toggle_video() {
  if (!video_ || video_->priming)
    return;
  if (video_playing())
    video_->video->pause();
  else if (video_->video->play_state() == "paused"_key)
    video_->video->set_play_state("playing"_key);
  else
    restart_video(); // it has ended
}

void media_preview::restart_video() {
  if (!video_ || video_->priming)
    return;
  video_seek_.reset();
  video_resume_ = false;
  video_position_ = 0.0;
  video_->video->play();
  video_version_ = 0; // the new track counts its frames from the start
}

void media_preview::end_video(wish::imgui_renderer& r) {
  video_.reset(); // joins the decode thread and ends its audio
  if (duration_cancel_)
    duration_cancel_->store(true);
  duration_job_ = {}; // waits for the job, which stops at its next frame
  duration_cancel_.reset();
  video_duration_ = 0.0;
  video_position_ = 0.0;
  video_seek_.reset();
  video_scrubbing_ = false;
  video_resume_ = false;
  if (video_texture_)
    if (auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r))
      gpu->destroy_dynamic_texture(video_texture_);
  video_texture_ = nullptr;
  video_picture_ = {};
  video_size_ = {0.0f, 0.0f};
  video_version_ = 0;
  video_failed_ = false;
  video_path_.clear();
  video_frame_ = -1;
}

void media_preview::collect(wish::imgui_renderer& r, context& gs) {
  if (audio_path_.empty() && video_path_.empty())
    return;
  // Elements of this frame are drawn later: the last ones were a frame ago.
  const int frame = ImGui::GetFrameCount();
  if (!audio_path_.empty() && frame > audio_frame_ + 1)
    end_audio(gs);
  if (!video_path_.empty() && frame > video_frame_ + 1)
    end_video(r);
}

// ── Elements ─────────────────────────────────────────────────────────────────

void register_media_preview_elements() {
  register_element("FontPreview"_rkey, "Font Preview", "Sample text in a font (Inspector).", 0.0f);
  register_element("AudioPreview"_rkey, "Audio Preview", "The wave of a sound file, to play (Inspector).", 96.0f);
  register_element("VideoPreview"_rkey, "Video Preview", "A video file, to play (Inspector).", 240.0f);
}

void render_font_preview(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  context& gs = context_of(s);
  media_preview& preview = media_preview_of(gs);
  const std::string path = asset_of(node);
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::InputTextWithHint("##text", "Type a text to see it in this font", preview.font_text.data(),
      preview.font_text.size());
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::SliderFloat("##size", &preview.font_size, kMinFontSize, kMaxFontSize, "Size %.0f px",
      ImGuiSliderFlags_AlwaysClamp);

  const auto good = loaded(gs, path, "FontAsset"_key);
  if (good && !*good) {
    ImGui::TextWrapped("This font cannot be read.");
    return;
  }
  // One entry in the renderer's cache for every size: ImGui makes the glyphs
  // of a size when they are first drawn.
  ImFont* font = good ? r.get_or_load_font((gs.resource_dir / path).string(), kMaxFontSize) : nullptr;
  if (!font) {
    ImGui::TextDisabled("Loading...");
    keep_drawing(gs); // it is there from the next frame on
    return;
  }
  ImGui::PushFont(font, preview.font_size);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(preview.font_sample());
  ImGui::PopTextWrapPos();
  ImGui::PopFont();
}

void render_audio_preview(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  context& gs = context_of(s);
  media_preview& preview = media_preview_of(gs);
  preview.show_audio(gs, asset_of(node));

  const ImVec2 size{std::max(ImGui::GetContentRegionAvail().x, 32.0f),
      std::max(node.get_as<float>("height"_key, 96.0f), 16.0f)};
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##wave", size);
  const bool held = ImGui::IsItemActive();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, {at.x + size.x, at.y + size.y}, kBackColor);
  if (preview.audio_state() != media_preview::wave_state::ready) {
    const bool loading = preview.audio_state() == media_preview::wave_state::loading;
    centered_text(dl, at, size, loading ? "Loading..." : "This file cannot be decoded. Sounds are WAV, MP3, FLAC or Ogg Vorbis.");
    if (loading)
      keep_drawing(gs);
    return;
  }
  const waveform& wave = *preview.wave();
  const float mouse = std::clamp((ImGui::GetIO().MousePos.x - at.x) / size.x, 0.0f, 1.0f);
  if (ImGui::IsItemActivated() || (held && ImGui::GetIO().MouseDelta.x != 0.0f))
    preview.seek_audio(gs, mouse * wave.seconds);
  if (ImGui::IsItemHovered() && !held)
    ImGui::SetItemTooltip("Play from %s", clock_text(mouse * wave.seconds).c_str());

  std::optional<audio_manager::preview_position> now;
  if (gs.audio_manager)
    now = gs.audio_manager->preview();
  const bool playing = now && now->playing;
  const double seconds = now && !now->ended ? std::min(now->seconds, wave.seconds) : 0.0;
  const float played = static_cast<float>(seconds / wave.seconds);
  draw_wave(dl, at, size, wave, played);
  if (now && !now->ended) {
    const float x = at.x + played * size.x;
    dl->AddLine({x, at.y}, {x, at.y + size.y}, kTextColor);
  }

  if (ImGui::Button(playing ? "Pause###play" : "Play###play"))
    preview.toggle_audio(gs);
  ImGui::SameLine();
  ImGui::BeginDisabled(!now);
  if (ImGui::Button("Stop") && gs.audio_manager)
    gs.audio_manager->stop_preview();
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::Text("%s / %s", clock_text(seconds).c_str(), clock_text(wave.seconds).c_str());
  ImGui::TextDisabled("%.4g kHz, %s", wave.sample_rate / 1000.0,
      wave.channels == 1       ? "mono"
          : wave.channels == 2 ? "stereo"
                               : (std::to_string(wave.channels) + " channels").c_str());
  if (gs.audio_manager)
    now = gs.audio_manager->preview(); // as the buttons left it
  if (now && now->playing)
    keep_drawing(gs);
}

void render_video_preview(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  context& gs = context_of(s);
  media_preview& preview = media_preview_of(gs);
  preview.show_video(r, gs, asset_of(node));

  const float width = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
  const float most = std::max(node.get_as<float>("height"_key, 240.0f), 32.0f);
  const ImVec2 picture = preview.video_size();
  const float fit = picture.x > 0.0f ? std::min(width / picture.x, most / picture.y) : 0.0f;
  const ImVec2 size{width, fit > 0.0f ? picture.y * fit : most * 0.5f};
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::Dummy(size);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, {at.x + size.x, at.y + size.y}, kBackColor);
  if (preview.video_failed()) {
    centered_text(dl, at, size, "This file cannot be decoded. Videos are Ogg Theora (.ogv).");
    return;
  }
  if (const ImTextureID texture = preview.video_picture()) {
    const float left = at.x + (size.x - picture.x * fit) * 0.5f;
    dl->AddImage(texture, {left, at.y}, {left + picture.x * fit, at.y + size.y});
  } else {
    centered_text(dl, at, size, "Loading...");
  }

  bool changed = false;
  const double duration = preview.video_duration();
  ImGui::BeginDisabled(duration <= 0.0);
  float seconds = static_cast<float>(preview.video_position());
  const std::string times = clock_text(seconds) + " / " + clock_text(duration);
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::SliderFloat("##position", &seconds, 0.0f, static_cast<float>(duration), times.c_str(),
      ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
  if (ImGui::IsItemActive()) {
    preview.seek_video(seconds, /*held=*/true);
    changed = true;
  }
  if (ImGui::IsItemDeactivated()) {
    preview.end_video_seek();
    changed = true;
  }
  ImGui::EndDisabled();
  if (ImGui::Button(preview.video_playing() ? "Pause###play" : "Play###play")) {
    preview.toggle_video();
    changed = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Restart")) {
    preview.restart_video();
    changed = true;
  }
  ImGui::SameLine();
  bool muted = preview.video_muted();
  if (ImGui::Checkbox("Mute", &muted)) {
    preview.set_video_muted(muted);
    changed = true;
  }
  if (picture.x > 0.0f)
    ImGui::TextDisabled("%.0f x %.0f", picture.x, picture.y);
  if (changed)
    keep_drawing(gs); // the video is advanced on the next frame
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
