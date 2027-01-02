// MIT License © 2026 Binary Dice Games
/// @file audio_manager.cpp
/// @brief Registers and implements the per-session audio playback engine.
//
// The sole translation unit that includes <miniaudio.h> -- see
// audio_manager.hpp's pimpl note. Unlike stb_image (declaration-only header
// needing an *_IMPLEMENTATION define somewhere), miniaudio ships its own
// upstream CMakeLists.txt building miniaudio.c into a proper static library
// target (extern/miniaudio, linked via CMakeLists.txt's add_subdirectory) --
// so this file only needs the declarations; defining
// MINIAUDIO_IMPLEMENTATION here too would double-define every symbol
// against that library at link time.
#include <miniaudio.h>
#include <miniaudio_libvorbis.h>
#include <vorbis/vorbisfile.h>
#include "src/scripting/script_attributes.hpp"

#include "src/audio/audio_manager.hpp"
#include "src/audio/browser_output.hpp"
#include "src/audio/main_thread.hpp"
#include "src/config/config.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/persistence/save_participant.hpp"

#include "src/assets/sound_asset.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

ma_attenuation_model attenuation_model_of(key_t model) {
  if (model.id == "None"_key.id)
    return ma_attenuation_model_none;
  if (model.id == "Linear"_key.id)
    return ma_attenuation_model_linear;
  if (model.id == "Exponential"_key.id)
    return ma_attenuation_model_exponential;
  return ma_attenuation_model_inverse;
}

// Sounds are always loaded async/streamed: tick() runs on the shared render
// thread, and ma_sound_init_from_file() loads synchronously by default,
// which would stall every session's rendering, not just the one playing
// this sound.
constexpr ma_uint32 kSpatialSoundFlags = MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM;
constexpr ma_uint32 kMusicSoundFlags = MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;

ma_format ma_format_of(audio_manager::pcm_sample_format format) {
  switch (format) {
    case audio_manager::pcm_sample_format::s16:
      return ma_format_s16;
    case audio_manager::pcm_sample_format::f32:
      return ma_format_f32;
  }
  return ma_format_f32;
}

// ── video_pcm_data_source: a custom miniaudio data source fed by
// video_manager's decode thread ──────────────────────────────────────────
//
// Per miniaudio's "4.1. Custom Data Sources" documentation, a custom data
// source's struct must have ma_data_source_base as its first member. The
// actual sample storage is miniaudio's own ma_pcm_rb -- a ring buffer
// designed for exactly this single-producer (the decode thread, via
// push_video_audio_frames()) / single-consumer (the engine's internal mixer
// thread, via the onRead vtable function below) handoff, with no locking of
// genie's own needed on either side.
struct video_pcm_data_source {
  ma_data_source_base base{};
  ma_pcm_rb rb{};
  ma_format format = ma_format_f32;
  ma_uint32 channels = 2;
  ma_uint32 sample_rate = 48000;
  // Total frames handed to the mixer so far -- video_manager's AV-sync
  // algorithm reads this as its master clock (audio, when present, is
  // authoritative over a wall-clock fallback). Relaxed ordering is enough:
  // this is a monotonically-increasing progress counter read for rough
  // frame-selection timing, not for any correctness-critical ordering with
  // the PCM data itself (that's the ring buffer's job).
  std::atomic<std::uint64_t> cursor_frames{0};
};

ma_result video_pcm_ds_read(ma_data_source* data_source, void* frames_out, ma_uint64 frame_count,
    ma_uint64* frames_read) {
  auto* ds = static_cast<video_pcm_data_source*>(data_source);
  ma_uint32 bytes_per_frame = ma_get_bytes_per_frame(ds->format, ds->channels);
  auto* out = static_cast<uint8_t*>(frames_out);
  ma_uint64 remaining = frame_count;

  while (remaining > 0) {
    ma_uint32 chunk = static_cast<ma_uint32>(std::min<ma_uint64>(remaining, 0xFFFFFFFFu));
    void* read_buf = nullptr;
    if (ma_pcm_rb_acquire_read(&ds->rb, &chunk, &read_buf) != MA_SUCCESS || chunk == 0)
      break; // Underrun -- the decode thread hasn't produced enough yet.
    std::memcpy(out, read_buf, static_cast<std::size_t>(chunk) * bytes_per_frame);
    ma_pcm_rb_commit_read(&ds->rb, chunk);
    out += static_cast<std::size_t>(chunk) * bytes_per_frame;
    remaining -= chunk;
  }

  // Fill any shortfall with silence rather than reporting fewer frames read:
  // this is a live, never-ending stream, and a short read would be
  // interpreted by the engine as end-of-stream, stopping playback entirely
  // just because the decode thread briefly fell behind.
  if (remaining > 0)
    std::memset(out, 0, static_cast<std::size_t>(remaining) * bytes_per_frame);

  ds->cursor_frames.fetch_add(frame_count, std::memory_order_relaxed);
  *frames_read = frame_count;
  return MA_SUCCESS;
}

ma_result video_pcm_ds_seek(ma_data_source*, ma_uint64) {
  // Arbitrary seeking isn't meaningful for a live push stream -- looping is
  // handled by video_manager re-seeking its own decoder and continuing to
  // push PCM into this same track, not by seeking the data source itself.
  return MA_NOT_IMPLEMENTED;
}

ma_result video_pcm_ds_get_data_format(ma_data_source* data_source, ma_format* format, ma_uint32* channels,
    ma_uint32* sample_rate, ma_channel* channel_map, std::size_t channel_map_cap) {
  auto* ds = static_cast<video_pcm_data_source*>(data_source);
  if (format)
    *format = ds->format;
  if (channels)
    *channels = ds->channels;
  if (sample_rate)
    *sample_rate = ds->sample_rate;
  if (channel_map)
    ma_channel_map_init_standard(ma_standard_channel_map_default, channel_map, channel_map_cap, ds->channels);
  return MA_SUCCESS;
}

ma_result video_pcm_ds_get_cursor(ma_data_source* data_source, ma_uint64* cursor) {
  auto* ds = static_cast<video_pcm_data_source*>(data_source);
  *cursor = ds->cursor_frames.load(std::memory_order_relaxed);
  return MA_SUCCESS;
}

ma_result video_pcm_ds_get_length(ma_data_source*, ma_uint64* length) {
  // Unknown/unbounded -- this is a live stream, not a fixed-length clip.
  *length = 0;
  return MA_NOT_IMPLEMENTED;
}

ma_result video_pcm_ds_set_looping(ma_data_source*, ma_bool32) {
  // Looping is handled at the video level (see video_pcm_ds_seek's doc
  // comment), never through miniaudio's own data-source loop range.
  return MA_NOT_IMPLEMENTED;
}

constexpr ma_data_source_vtable kVideoPcmDataSourceVtable{
    video_pcm_ds_read, video_pcm_ds_seek, video_pcm_ds_get_data_format, video_pcm_ds_get_cursor,
    video_pcm_ds_get_length, video_pcm_ds_set_looping, /*flags=*/0};

} // namespace

// ── engine_impl ───────────────────────────────────────────────────────────────

struct audio_manager::engine_impl {
  // Opens and streams the sound files (init_resource_manager()); the engine
  // uses it, so it goes last.
  ma_resource_manager resources{};
  ma_engine engine{};
  bool resources_initialized = false;
  bool engine_initialized = false;
  bool has_real_device = false;
  // Set when the engine's device came from the default backend list, i.e.
  // possibly Web Audio in the browser build, created on the browser main
  // thread (see run_on_browser_main_thread()); the destructor tears such an
  // engine, but not its sounds, down there too.
  bool created_on_main_thread = false;
  /// Plays the mix in the browser build, where the engine then has no device.
  std::unique_ptr<browser_output> browser;
  // The bus tree (spec/44_game_ui section 9.5): master -> music, sfx.
  // spatial_group (audio sources on Sfx, video audio) and ui sounds feed
  // the sfx bus; music_group (play_music) and spatial_music_group (audio
  // sources on Music) feed the music bus. The listener's master volume is
  // applied to both spatial groups.
  ma_sound_group master_bus{};
  ma_sound_group music_bus{};
  ma_sound_group sfx_bus{};
  ma_sound_group spatial_group{};
  ma_sound_group spatial_music_group{};
  ma_sound_group music_group{};
  bool groups_initialized = false;
  std::array<std::atomic<float>, 3> bus_volumes{1.0f, 1.0f, 1.0f};

  // One live ma_sound per audio_source currently being driven, keyed by the
  // owning object's stable "id" field. A live_sound is default-constructed
  // in place inside the map node (try_emplace) and ma_sound_init_from_file()
  // writes directly into that node's &sound -- never built in a temporary
  // and moved/copied in, since miniaudio wires a sound's own address into
  // its engine node graph; relocating the struct after init would corrupt
  // that wiring.
  struct live_sound {
    ma_sound sound{};
    std::string name; ///< The file, for the memory report.
    std::string asset; ///< The source's `sound_name` it was started with.
    key_t last_play_state{0U};
    std::int32_t last_request_id = 0;
  };
  std::unordered_map<key_t, live_sound, key_t, key_t> live_sources;

  // One live ma_sound + custom push-PCM data source per video_manager
  // track, keyed the same way as live_sources -- see start_video_audio()'s
  // doc comment. Like live_sound, constructed in place inside the map
  // node's own storage and never relocated after ma_data_source_init()/
  // ma_sound_init_from_data_source() wire its address into the engine's
  // node graph and the data source's own vtable calls.
  struct live_video_sound {
    ma_sound sound{};
    video_pcm_data_source data_source{};
    bool playing = false; // Last play/pause state applied, to avoid redundant start()/stop() calls.
  };
  std::unordered_map<key_t, live_video_sound, key_t, key_t> video_sources;

  // The music bus's current and (if crossfading) previous track. Each is a
  // separately heap-allocated music_slot so "handing off" the old track to
  // music_fading_out is a pointer move (std::unique_ptr), never a move of
  // the ma_sound struct itself -- for the same address-stability reason
  // live_sound is never relocated after ma_sound_init_from_file().
  struct music_slot {
    ma_sound sound{};
    std::string name;
  };
  std::unique_ptr<music_slot> music_current;
  /// One-shot sounds (play_ui_sound(), play_sound_at()); reaped by tick() when done.
  struct one_shot : music_slot {
    std::optional<vec3> at; ///< Of play_sound_at().
  };
  std::vector<std::unique_ptr<one_shot>> ui_sounds;
  std::unique_ptr<music_slot> music_fading_out;
  /// The Inspector's preview (start_preview()).
  std::unique_ptr<music_slot> preview;
  /// Above 0 in a vertical-plane scene: sounds are placed at (x, -height).
  float vertical_level_height = 0.0f;
  std::chrono::steady_clock::time_point fading_out_deadline;

  // In the browser, never on its main thread: ma_sound_uninit() waits for the
  // loader thread, whose file reads are proxied to the main thread. That
  // cannot serve them while it runs a proxied call itself (deadlock).
  ~engine_impl() {
    for (auto& slot : ui_sounds)
      ma_sound_uninit(&slot->sound);
    for (auto& [id, live] : live_sources)
      ma_sound_uninit(&live.sound);
    for (auto& [id, live] : video_sources) {
      ma_sound_uninit(&live.sound);
      ma_pcm_rb_uninit(&live.data_source.rb);
      ma_data_source_uninit(&live.data_source.base);
    }
    if (preview)
      ma_sound_uninit(&preview->sound);
    if (music_current)
      ma_sound_uninit(&music_current->sound);
    if (music_fading_out)
      ma_sound_uninit(&music_fading_out->sound);
    if (groups_initialized) {
      ma_sound_group_uninit(&music_group);
      ma_sound_group_uninit(&spatial_music_group);
      ma_sound_group_uninit(&spatial_group);
      ma_sound_group_uninit(&sfx_bus);
      ma_sound_group_uninit(&music_bus);
      ma_sound_group_uninit(&master_bus);
    }
    browser.reset(); // ends its thread, which reads the engine
    if (engine_initialized) {
      if (created_on_main_thread)
        run_on_browser_main_thread([this] { ma_engine_uninit(&engine); });
      else
        ma_engine_uninit(&engine);
    }
    if (resources_initialized)
      ma_resource_manager_uninit(&resources);
  }
};

// ── construction ──────────────────────────────────────────────────────────────

audio_manager_ptr audio_manager::instantiate(asset_manager_ptr assets, std::filesystem::path resource_dir) {
  return std::make_shared<audio_manager>(
      dynamic::instantiate("genie"_key, "__GenieAudioManager"_key), std::move(assets), std::move(resource_dir));
}

// ── miniaudio VFS over genie's virtual file system ──────────────────────────
//
// Every sound miniaudio opens (ma_sound_init_from_file, streamed or not)
// goes through genie::vfs, so packaged sounds play like loose files
// (spec/36_asset_packages section 4.3). A ma_vfs_file is a heap
// genie::file_reader.

namespace {

file_reader* as_reader(ma_vfs_file f) {
  return static_cast<file_reader*>(f);
}

#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
// A file read into memory once.
class memory_reader : public file_reader {
 public:
  explicit memory_reader(std::string bytes) : bytes_(std::move(bytes)) {}
  std::size_t read(void* out, std::size_t n) override {
    n = std::min(n, bytes_.size() - at_);
    std::memcpy(out, bytes_.data() + at_, n);
    at_ += n;
    return n;
  }
  bool seek(std::uint64_t offset) override {
    if (offset > bytes_.size())
      return false;
    at_ = static_cast<std::size_t>(offset);
    return true;
  }
  std::uint64_t tell() const override {
    return at_;
  }
  std::uint64_t size() const override {
    return bytes_.size();
  }

 private:
  std::string bytes_;
  std::size_t at_ = 0;
};

// Each file read in the browser build waits for the page's main thread, and
// decoding a second of a stream takes many: slow frames starved the music.
// So up to this size a file is read at once; a larger one streams.
constexpr std::uint64_t kMaxBytesInMemory = 16 * 1024 * 1024;
#endif

file_reader_ptr open_sound(const std::filesystem::path& path) {
  file_reader_ptr reader = vfs::open(path);
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
  if (reader && reader->size() <= kMaxBytesInMemory) {
    std::string bytes(static_cast<std::size_t>(reader->size()), '\0');
    std::size_t got = 0;
    while (const std::size_t n = got < bytes.size() ? reader->read(bytes.data() + got, bytes.size() - got) : 0)
      got += n;
    if (got == bytes.size())
      return std::make_unique<memory_reader>(std::move(bytes));
    reader->seek(0);
  }
#endif
  return reader;
}

ma_result genie_vfs_open(ma_vfs*, const char* path, ma_uint32 mode, ma_vfs_file* out) {
  if (!path || !out || (mode & MA_OPEN_MODE_WRITE) != 0)
    return MA_INVALID_ARGS;
  auto reader = open_sound(std::filesystem::u8path(path));
  if (!reader)
    return MA_DOES_NOT_EXIST;
  *out = reader.release();
  return MA_SUCCESS;
}

ma_result genie_vfs_open_w(ma_vfs*, const wchar_t* path, ma_uint32 mode, ma_vfs_file* out) {
  if (!path || !out || (mode & MA_OPEN_MODE_WRITE) != 0)
    return MA_INVALID_ARGS;
  auto reader = open_sound(std::filesystem::path(path));
  if (!reader)
    return MA_DOES_NOT_EXIST;
  *out = reader.release();
  return MA_SUCCESS;
}

ma_result genie_vfs_close(ma_vfs*, ma_vfs_file f) {
  delete as_reader(f);
  return MA_SUCCESS;
}

ma_result genie_vfs_read(ma_vfs*, ma_vfs_file f, void* dst, size_t n, size_t* got) {
  const size_t read = as_reader(f)->read(dst, n);
  if (got)
    *got = read;
  return read == 0 && n > 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result genie_vfs_write(ma_vfs*, ma_vfs_file, const void*, size_t, size_t*) {
  return MA_NOT_IMPLEMENTED;
}

ma_result genie_vfs_seek(ma_vfs*, ma_vfs_file f, ma_int64 offset, ma_seek_origin origin) {
  auto* r = as_reader(f);
  ma_int64 base = 0;
  if (origin == ma_seek_origin_current)
    base = static_cast<ma_int64>(r->tell());
  else if (origin == ma_seek_origin_end)
    base = static_cast<ma_int64>(r->size());
  const ma_int64 target = base + offset;
  if (target < 0)
    return MA_INVALID_ARGS;
  return r->seek(static_cast<std::uint64_t>(target)) ? MA_SUCCESS : MA_ERROR;
}

ma_result genie_vfs_tell(ma_vfs*, ma_vfs_file f, ma_int64* cursor) {
  *cursor = static_cast<ma_int64>(as_reader(f)->tell());
  return MA_SUCCESS;
}

ma_result genie_vfs_info(ma_vfs*, ma_vfs_file f, ma_file_info* info) {
  info->sizeInBytes = as_reader(f)->size();
  return MA_SUCCESS;
}

ma_vfs_callbacks g_genie_vfs{
    genie_vfs_open,
    genie_vfs_open_w,
    genie_vfs_close,
    genie_vfs_read,
    genie_vfs_write,
    genie_vfs_seek,
    genie_vfs_tell,
    genie_vfs_info};

// ── Ogg Vorbis ──────────────────────────────────────────────────────────────
//
// miniaudio decodes WAV, MP3 and FLAC by itself; Ogg Vorbis goes through its
// upstream libvorbis backend (extern/miniaudio/extras/decoders/libvorbis).
// miniaudio offers every file to a custom backend first, so this wrapper turns
// away anything that is not Ogg before libvorbisfile searches it for a page.

ma_result genie_vorbis_init(void* user, ma_read_proc on_read, ma_seek_proc on_seek, ma_tell_proc on_tell,
    void* stream, const ma_decoding_backend_config* config, const ma_allocation_callbacks* allocation,
    ma_data_source** out) {
  char magic[4] = {};
  size_t got = 0;
  if (on_read(stream, magic, sizeof(magic), &got) != MA_SUCCESS || got != sizeof(magic) ||
      std::memcmp(magic, "OggS", 4) != 0)
    return MA_INVALID_FILE;
  if (on_seek(stream, 0, ma_seek_origin_start) != MA_SUCCESS)
    return MA_ERROR;
  ma_data_source* source = nullptr;
  const ma_result result =
      ma_decoding_backend_libvorbis->onInit(user, on_read, on_seek, on_tell, stream, config, allocation, &source);
  if (result != MA_SUCCESS)
    return result;
  // Chained streams may change their channel count midway, which the backend's
  // read loop does not expect.
  if (ov_streams(static_cast<OggVorbis_File*>(static_cast<ma_libvorbis*>(source)->vf)) != 1) {
    ma_decoding_backend_libvorbis->onUninit(user, source, allocation);
    return MA_INVALID_FILE;
  }
  *out = source;
  return MA_SUCCESS;
}

void genie_vorbis_uninit(void* user, ma_data_source* source, const ma_allocation_callbacks* allocation) {
  ma_decoding_backend_libvorbis->onUninit(user, source, allocation);
}

ma_decoding_backend_vtable g_genie_vorbis{genie_vorbis_init, nullptr, nullptr, nullptr, genie_vorbis_uninit};
ma_decoding_backend_vtable* g_decoding_backends[] = {&g_genie_vorbis};

// Opens @p file for decoding outside the engine, with the formats it plays.
ma_result open_decoder(const std::filesystem::path& file, ma_format format, ma_decoder& out) {
  ma_decoder_config config = ma_decoder_config_init(format, 0, 0); // the file's channels and rate
  config.ppCustomBackendVTables = g_decoding_backends;
  config.customBackendCount = static_cast<ma_uint32>(std::size(g_decoding_backends));
  return ma_decoder_init_vfs(&g_genie_vfs, file.string().c_str(), &config, &out);
}

// The resource manager ma_engine_init() would create by itself, plus genie's
// file system and decoding backends, which an engine config cannot pass on.
// The caller sets config.decodedSampleRate once the engine's rate is known.
ma_result init_resource_manager(ma_resource_manager& out) {
  ma_resource_manager_config config = ma_resource_manager_config_init();
  config.decodedFormat = ma_format_f32;
  config.pVFS = &g_genie_vfs;
  config.ppCustomDecodingBackendVTables = g_decoding_backends;
  config.customDecodingBackendCount = static_cast<ma_uint32>(std::size(g_decoding_backends));
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  config.jobThreadCount = 0;
  config.flags |= MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
#endif
  return ma_resource_manager_init(&config, &out);
}

} // namespace

audio_manager::audio_manager(dynamic&& base, asset_manager_ptr assets, std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      assets_(std::move(assets)),
      resource_dir_(std::move(resource_dir)),
      impl_(std::make_unique<engine_impl>()) {
  ma_result result = init_resource_manager(impl_->resources);
  if (result != MA_SUCCESS)
    throw std::runtime_error("genie::audio_manager: failed to initialize the sound loader");
  impl_->resources_initialized = true;
  ma_engine_config config = ma_engine_config_init();
  config.pResourceManager = &impl_->resources;
  impl_->browser = browser_output::open();
  if (impl_->browser) {
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = impl_->browser->sample_rate();
    result = ma_engine_init(&config, &impl_->engine);
  } else {
    run_on_browser_main_thread([&] { result = ma_engine_init(&config, &impl_->engine); });
    impl_->created_on_main_thread = result == MA_SUCCESS;
  }
  if (result == MA_SUCCESS) {
    impl_->has_real_device = true;
  } else {
    // No real playback device available (headless/CI machine, or a
    // --renderer web session with no audio hardware) -- degrade to a
    // device-less engine instead of throwing. Mixing still runs internally
    // via ma_engine_read_pcm_frames(); it's simply never audible. See the
    // class doc comment's "Device-less degradation" section.
    ma_engine_config fallback = ma_engine_config_init();
    fallback.noDevice = MA_TRUE;
    fallback.pResourceManager = &impl_->resources;
    fallback.channels = 2;
    fallback.sampleRate = 48000;
    result = ma_engine_init(&fallback, &impl_->engine);
    impl_->has_real_device = false;
  }
  if (result != MA_SUCCESS)
    throw std::runtime_error("genie::audio_manager: failed to initialize miniaudio engine");
  impl_->engine_initialized = true;
  // Sounds are resampled while decoding, not by the engine's cheaper pitch
  // resampler. Nothing has been loaded yet, so no job reads this concurrently.
  impl_->resources.config.decodedSampleRate = ma_engine_get_sample_rate(&impl_->engine);
  // Process-wide master volume (genie::config; the genie app's --mute sets
  // "audio.mute"). Applied to the engine's endpoint, so every source and
  // the music path follow it.
  const float master = genie::config::get_as<bool>("audio.mute", false)
      ? 0.0f
      : std::clamp(genie::config::get_as<float>("audio.master_volume", 1.0f), 0.0f, 4.0f);
  ma_engine_set_volume(&impl_->engine, master);

  auto& e = *impl_;
  bool ok = ma_sound_group_init(&e.engine, 0, nullptr, &e.master_bus) == MA_SUCCESS;
  ok = ok && ma_sound_group_init(&e.engine, 0, &e.master_bus, &e.music_bus) == MA_SUCCESS;
  ok = ok && ma_sound_group_init(&e.engine, 0, &e.master_bus, &e.sfx_bus) == MA_SUCCESS;
  ok = ok && ma_sound_group_init(&e.engine, 0, &e.sfx_bus, &e.spatial_group) == MA_SUCCESS;
  ok = ok && ma_sound_group_init(&e.engine, 0, &e.music_bus, &e.spatial_music_group) == MA_SUCCESS;
  ok = ok && ma_sound_group_init(&e.engine, 0, &e.music_bus, &e.music_group) == MA_SUCCESS;
  // Groups are only uninitialized by ~engine_impl once all of them exist.
  if (!ok)
    throw std::runtime_error("genie::audio_manager: failed to initialize sound groups");
  impl_->groups_initialized = true;
  if (impl_->browser)
    impl_->browser->start([&engine = e.engine](float* out, std::uint32_t frames) {
      ma_engine_read_pcm_frames(&engine, out, frames, nullptr);
    });
}

audio_manager::~audio_manager() = default;

void audio_manager::memory_usage(std::vector<perf::memory_item>& out) const {
  auto add = [&](const std::string& name, const char* kind, uint64_t bytes) {
    out.push_back({perf::memory_domain::system, perf::memory_category::audio, name, kind, bytes});
  };
  // Every sound streams: miniaudio keeps two decoded one-second pages.
  auto stream = [&](const ma_sound& sound, const std::string& name, const char* kind) {
    ma_format format = ma_format_unknown;
    ma_uint32 channels = 0, rate = 0;
    // Fails while the sound is still opening.
    if (ma_sound_get_data_format(const_cast<ma_sound*>(&sound), &format, &channels, &rate, nullptr, 0) != MA_SUCCESS)
      return;
    add(name.empty() ? std::string{"UI sound"} : name, kind,
        uint64_t{2} * rate * channels * ma_get_bytes_per_sample(format));
  };
  for (const auto& [id, live] : impl_->live_sources)
    stream(live.sound, live.name, "stream");
  if (impl_->music_current)
    stream(impl_->music_current->sound, impl_->music_current->name, "music stream");
  if (impl_->music_fading_out)
    stream(impl_->music_fading_out->sound, impl_->music_fading_out->name, "music stream (fading out)");
  if (impl_->preview)
    stream(impl_->preview->sound, impl_->preview->name, "preview stream");
  for (const auto& slot : impl_->ui_sounds)
    stream(slot->sound, slot->name, "UI sound stream");
  for (const auto& [id, live] : impl_->video_sources) {
    const auto& src = live.data_source; // a half-second ring buffer
    add("Video soundtrack", "ring buffer",
        uint64_t{src.sample_rate / 2} * src.channels * ma_get_bytes_per_sample(src.format));
  }
}

bool audio_manager::debug_has_real_device() const {
  return impl_->has_real_device;
}

std::size_t audio_manager::debug_live_source_count() const {
  return impl_->live_sources.size();
}

std::pair<std::string, float> audio_manager::current_music() const {
  return {music_name_, music_volume_};
}

namespace {

/// Saves and restores the music track (spec/43_persistence section 6.5).
class music_participant : public save_participant {
 public:
  explicit music_participant(std::weak_ptr<audio_manager> audio)
      : audio_(std::move(audio)) {}

  dynamic_ptr capture() override {
    auto audio = audio_.lock();
    if (!audio)
      return dynamic_ptr{nullptr};
    auto [name, volume] = audio->current_music();
    dynamic_ptr d{key_t{0U}, {}};
    (*d)["sound"_key] = name;
    (*d)["volume"_key] = volume;
    (*d)["loop"_key] = audio->current_music_loops();
    return d;
  }

  void restore(const dynamic_ptr& data) override {
    auto audio = audio_.lock();
    if (!audio)
      return;
    const std::string name = data
        ? data->get_as<std::string>("sound"_key, std::string{})
        : std::string{};
    if (name.empty()) {
      audio->stop_music(0);
      return;
    }
    if (audio->current_music().first != name)
      audio->play_music(name, data->get_as<float>("volume"_key, 1.0f), 0, data->get_as<bool>("loop"_key, true));
  }

 private:
  std::weak_ptr<audio_manager> audio_;
};

} // namespace

std::shared_ptr<save_participant> audio_manager::music_save_participant(
    const std::shared_ptr<audio_manager>& audio) {
  return std::make_shared<music_participant>(audio);
}

bool audio_manager::debug_music_playing() const {
  return impl_->music_current != nullptr;
}

bool audio_manager::debug_music_ended() const {
  return impl_->music_current && ma_sound_at_end(&impl_->music_current->sound);
}

vec2 audio_manager::debug_source_position(key_t id) const {
  auto it = impl_->live_sources.find(id);
  if (it == impl_->live_sources.end())
    return {};
  ma_vec3f pos = ma_sound_get_position(&it->second.sound);
  return vec2{pos.x, pos.y};
}

std::vector<vec2> audio_manager::debug_placed_sounds() const {
  std::vector<vec2> out;
  for (const auto& shot : impl_->ui_sounds) {
    if (!shot->at)
      continue;
    const ma_vec3f pos = ma_sound_get_position(&shot->sound);
    out.push_back(vec2{pos.x, pos.y});
  }
  return out;
}

// ── path resolution ───────────────────────────────────────────────────────────

std::filesystem::path audio_manager::resolve_sound_path(sound_asset& sa) {
  auto path = sa.get_as<std::string>("path"_key, "");
  if (path.empty())
    return {};
  return wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
}

std::filesystem::path audio_manager::load_sound_file(const std::string& sound_name) {
  try {
    auto sound = std::dynamic_pointer_cast<sound_asset>(assets_->load(sound_name, "SoundAsset"_key));
    const std::filesystem::path file = sound ? resolve_sound_path(*sound) : std::filesystem::path{};
    // load() reports a missing file.
    return !file.empty() && vfs::exists(file) ? file : std::filesystem::path{};
  } catch (const std::runtime_error& e) {
    log_warning(kLogAudio, "cannot play '" + sound_name + "': " + e.what());
    return {};
  }
}

// ── tick() ────────────────────────────────────────────────────────────────────

void audio_manager::release_scene_state() {
  for (auto& [id, live] : impl_->live_sources)
    ma_sound_uninit(&live.sound);
  impl_->live_sources.clear();
  auto& shots = impl_->ui_sounds;
  for (auto it = shots.begin(); it != shots.end();) {
    if ((*it)->at) {
      ma_sound_uninit(&(*it)->sound);
      it = shots.erase(it);
    } else {
      ++it;
    }
  }
}

void audio_manager::forget_objects(const std::vector<key_t>& ids) {
  for (key_t id : ids) {
    if (auto it = impl_->live_sources.find(id); it != impl_->live_sources.end()) {
      ma_sound_uninit(&it->second.sound);
      impl_->live_sources.erase(it);
    }
  }
}

void audio_manager::tick(scene& sc) {
  // Finished one-shot sounds.
  auto& ui = impl_->ui_sounds;
  for (auto it = ui.begin(); it != ui.end();) {
    if (ma_sound_at_end(&(*it)->sound)) {
      ma_sound_uninit(&(*it)->sound);
      it = ui.erase(it);
    } else {
      ++it;
    }
  }
  object* listener_obj = nullptr;
  audio_listener* listener_comp = nullptr;
  // With several listeners the first one found (in layer/traversal order)
  // wins; extras are silently ignored -- see spec/10_audio/DESIGN.md's
  // "`audio_listener`" section.
  sc.for_each_component<audio_listener>("AudioListenerComponent"_key, [&](layer&, object& obj, audio_listener& al) {
    if (!listener_obj) {
      listener_obj = &obj;
      listener_comp = &al;
    }
  });

  // In a vertical-plane scene panning and distance are measured there:
  // (x, -height), whatever the depth (spec/55_side_view 3.6).
  impl_->vertical_level_height = sc.vertical_physics() ? sc.cell_size() : 0.0f;
  const auto heard_at = [&](const object& obj) {
    transform2d at = obj.world_transform();
    if (impl_->vertical_level_height > 0.0f)
      at.ty = -height_of(obj);
    return at;
  };
  // Again each tick: the first ones may be played before the plane is known.
  for (const auto& shot : impl_->ui_sounds) {
    if (shot->at)
      ma_sound_set_position(
          &shot->sound, shot->at->x, impl_->vertical_level_height > 0.0f ? -shot->at->z : shot->at->y, 0.0f);
  }

  if (listener_obj) {
    transform2d world = heard_at(*listener_obj);
    vec2 fwd = audio_listener::forward(world);
    // Panning follows the screen: a turned view (spec/53_view_directions)
    // turns the listener with it, so left on screen stays left.
    view_2d view;
    bool found = false;
    int32_t best = 0;
    sc.for_each_component<camera_component>("CameraComponent"_key, [&](layer&, object&, camera_component& cam) {
      if (!cam.enabled() || (found && cam.priority() <= best))
        return;
      found = true;
      best = cam.priority();
      view.heading = heading_for(cam.heading(), cam.pitch());
    });
    fwd = view.unturn_vector(fwd);
    ma_engine_listener_set_position(&impl_->engine, 0, world.tx, world.ty, 0.0f);
    ma_engine_listener_set_direction(&impl_->engine, 0, fwd.x, fwd.y, 0.0f);
    ma_sound_group_set_volume(&impl_->spatial_group, listener_comp->master_volume());
    ma_sound_group_set_volume(&impl_->spatial_music_group, listener_comp->master_volume());
  }

  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_component<audio_source>("AudioSourceComponent"_key, [&](layer&, object& obj, audio_source& src) {
    key_t id = obj.id();
    seen_ids.insert(id);
    start_or_update_source(id, obj, src);
  });

  // Evict anything tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its AudioSourceComponent
  // detached) -- self-healing, no cooperation needed from removal code.
  for (auto it = impl_->live_sources.begin(); it != impl_->live_sources.end();) {
    if (!seen_ids.count(it->first)) {
      ma_sound_uninit(&it->second.sound);
      it = impl_->live_sources.erase(it);
    } else {
      ++it;
    }
  }

  // Music crossfade cleanup: miniaudio ramps the fade-out volume on its own
  // mixing thread with no help from genie -- the only remaining job here is
  // to free the old track once its fade has actually finished playing out.
  if (impl_->music_fading_out && std::chrono::steady_clock::now() >= impl_->fading_out_deadline) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
}

void audio_manager::start_or_update_source(key_t id, object& obj, audio_source& src) {
  key_t play_state = src.play_state();
  auto request_id = src.play_request_id();
  bool autoplay = src.autoplay();
  bool loop = src.loop();
  float volume = src.volume();

  auto it = impl_->live_sources.find(id);

  // play() after another sound was assigned: the running one gives way.
  if (it != impl_->live_sources.end() && play_state.id == "playing"_key.id &&
      request_id != it->second.last_request_id && src.sound_name() != it->second.asset) {
    ma_sound_uninit(&it->second.sound);
    impl_->live_sources.erase(it);
    it = impl_->live_sources.end();
  }

  if (it == impl_->live_sources.end()) {
    bool never_seen_autoplay = autoplay && play_state.id == "stopped"_key.id && request_id == 0;
    if (play_state.id != "playing"_key.id && !never_seen_autoplay)
      return;

    sound_asset* sa = src.resolved_sound(*assets_);
    if (!sa)
      return;
    auto path = resolve_sound_path(*sa);
    if (path.empty())
      return;

    // Constructed directly inside the map node's own storage (see
    // engine_impl::live_sound's doc comment) -- never in a local temporary.
    auto [inserted_it, inserted] = impl_->live_sources.try_emplace(id);
    engine_impl::live_sound& live = inserted_it->second;
    ma_sound_group* group =
        src.bus().id == "Music"_key.id ? &impl_->spatial_music_group : &impl_->spatial_group;
    ma_result result =
        ma_sound_init_from_file(&impl_->engine, path.string().c_str(), kSpatialSoundFlags, group, nullptr, &live.sound);
    if (result != MA_SUCCESS) {
      impl_->live_sources.erase(inserted_it);
      return;
    }
    live.name = path.filename().string();
    live.asset = src.sound_name();

    ma_sound_set_attenuation_model(&live.sound, attenuation_model_of(src.attenuation_model()));
    ma_sound_set_min_distance(&live.sound, src.min_distance());
    ma_sound_set_max_distance(&live.sound, src.max_distance());
    ma_sound_set_volume(&live.sound, volume);
    ma_sound_set_looping(&live.sound, loop);
    transform2d world = obj.world_transform();
    if (impl_->vertical_level_height > 0.0f)
      world.ty = -height_of(obj);
    ma_sound_set_position(&live.sound, world.tx, world.ty, 0.0f);
    ma_sound_start(&live.sound);

    live.last_play_state = "playing"_key;
    live.last_request_id = request_id;

    if (never_seen_autoplay)
      src.set_play_state("playing"_key);
    return;
  }

  engine_impl::live_sound& live = it->second;

  if (play_state.id == "stopped"_key.id) {
    ma_sound_uninit(&live.sound);
    impl_->live_sources.erase(it);
    return;
  }

  bool request_changed = request_id != live.last_request_id;

  if (play_state.id == "paused"_key.id) {
    if (live.last_play_state.id != "paused"_key.id)
      ma_sound_stop(&live.sound);
    live.last_play_state = play_state;
    live.last_request_id = request_id;
    return;
  }

  // "playing"
  if (request_changed) {
    ma_sound_seek_to_pcm_frame(&live.sound, 0);
    ma_sound_start(&live.sound);
  } else if (live.last_play_state.id == "paused"_key.id) {
    ma_sound_start(&live.sound);
  }

  ma_sound_set_volume(&live.sound, volume);
  ma_sound_set_looping(&live.sound, loop);
  ma_sound_set_attenuation_model(&live.sound, attenuation_model_of(src.attenuation_model()));
  ma_sound_set_min_distance(&live.sound, src.min_distance());
  ma_sound_set_max_distance(&live.sound, src.max_distance());
  transform2d world = obj.world_transform();
  if (impl_->vertical_level_height > 0.0f)
    world.ty = -height_of(obj);
  ma_sound_set_position(&live.sound, world.tx, world.ty, 0.0f);

  live.last_play_state = play_state;
  live.last_request_id = request_id;

  if (!loop && ma_sound_at_end(&live.sound)) {
    ma_sound_uninit(&live.sound);
    impl_->live_sources.erase(it);
    src.set_play_state("stopped"_key);
  }
}

// ── video playback support (spec/16_video/DESIGN.md) ────────────────────────

audio_manager::video_audio_handle audio_manager::start_video_audio(
    key_t id, pcm_sample_format format, std::uint32_t channels, std::uint32_t sample_rate) {
  // Guard against a stale entry from a previous instance of this id (should
  // not normally happen -- video_manager calls this once per decode-thread
  // lifetime -- but mirrors start_or_update_source()'s general carefulness
  // about not leaking a live_sound).
  stop_video_audio(id);

  // Constructed directly inside the map node's own storage (see
  // engine_impl::live_video_sound's doc comment) -- never in a local
  // temporary.
  auto [it, inserted] = impl_->video_sources.try_emplace(id);
  engine_impl::live_video_sound& live = it->second;
  live.data_source.format = ma_format_of(format);
  live.data_source.channels = channels;
  live.data_source.sample_rate = sample_rate;

  ma_data_source_config ds_config = ma_data_source_config_init();
  ds_config.vtable = &kVideoPcmDataSourceVtable;
  if (ma_data_source_init(&ds_config, &live.data_source.base) != MA_SUCCESS) {
    impl_->video_sources.erase(it);
    return nullptr;
  }

  // ~500ms of buffering: enough to smooth over decode-thread jitter without
  // adding much audible latency relative to the video frame it's paired
  // with.
  ma_uint32 ring_frames = std::max<ma_uint32>(sample_rate / 2, 1);
  if (ma_pcm_rb_init(live.data_source.format, channels, ring_frames, nullptr, nullptr, &live.data_source.rb) !=
      MA_SUCCESS) {
    ma_data_source_uninit(&live.data_source.base);
    impl_->video_sources.erase(it);
    return nullptr;
  }

  ma_result result =
      ma_sound_init_from_data_source(&impl_->engine, &live.data_source.base, 0, &impl_->spatial_group, &live.sound);
  if (result != MA_SUCCESS) {
    ma_pcm_rb_uninit(&live.data_source.rb);
    ma_data_source_uninit(&live.data_source.base);
    impl_->video_sources.erase(it);
    return nullptr;
  }

  return &live.data_source;
}

std::size_t audio_manager::push_video_audio_frames(
    video_audio_handle handle, const void* interleaved_frames, std::size_t frame_count) {
  if (!handle || frame_count == 0)
    return 0;

  auto* ds = static_cast<video_pcm_data_source*>(handle);
  ma_uint32 bytes_per_frame = ma_get_bytes_per_frame(ds->format, ds->channels);
  const auto* in = static_cast<const uint8_t*>(interleaved_frames);
  std::size_t written = 0;

  while (written < frame_count) {
    ma_uint32 chunk = static_cast<ma_uint32>(std::min<std::size_t>(frame_count - written, 0xFFFFFFFFu));
    void* write_buf = nullptr;
    if (ma_pcm_rb_acquire_write(&ds->rb, &chunk, &write_buf) != MA_SUCCESS || chunk == 0)
      break; // Ring buffer full -- the decode thread should back off/retry.
    std::memcpy(write_buf, in + written * bytes_per_frame, static_cast<std::size_t>(chunk) * bytes_per_frame);
    ma_pcm_rb_commit_write(&ds->rb, chunk);
    written += chunk;
  }

  return written;
}

std::optional<std::uint64_t> audio_manager::video_audio_cursor_pcm_frames(video_audio_handle handle) const {
  if (!handle)
    return std::nullopt;
  auto* ds = static_cast<video_pcm_data_source*>(handle);
  return ds->cursor_frames.load(std::memory_order_relaxed);
}

void audio_manager::sync_video_audio(key_t id, bool playing, float world_x, float world_y, float volume, bool muted,
    key_t attenuation_model, float min_distance, float max_distance) {
  auto it = impl_->video_sources.find(id);
  if (it == impl_->video_sources.end())
    return;
  engine_impl::live_video_sound& live = it->second;

  ma_sound_set_attenuation_model(&live.sound, attenuation_model_of(attenuation_model));
  ma_sound_set_min_distance(&live.sound, min_distance);
  ma_sound_set_max_distance(&live.sound, max_distance);
  ma_sound_set_volume(&live.sound, muted ? 0.0f : volume);
  ma_sound_set_position(&live.sound, world_x, world_y, 0.0f);

  if (playing != live.playing) {
    if (playing)
      ma_sound_start(&live.sound);
    else
      ma_sound_stop(&live.sound);
    live.playing = playing;
  }
}

void audio_manager::set_video_audio_spatialized(key_t id, bool spatialized) {
  if (auto it = impl_->video_sources.find(id); it != impl_->video_sources.end())
    ma_sound_set_spatialization_enabled(&it->second.sound, spatialized ? MA_TRUE : MA_FALSE);
}

void audio_manager::stop_video_audio(key_t id) {
  auto it = impl_->video_sources.find(id);
  if (it == impl_->video_sources.end())
    return;
  ma_sound_uninit(&it->second.sound);
  ma_pcm_rb_uninit(&it->second.data_source.rb);
  ma_data_source_uninit(&it->second.data_source.base);
  impl_->video_sources.erase(it);
}

// ── asset preview ─────────────────────────────────────────────────────────────

bool audio_manager::start_preview(const std::filesystem::path& file, double seconds) {
  stop_preview();
  // Tried out first: miniaudio frees a stream that fails to open while its job
  // thread still counts the job in it, and the next stream at that address then
  // waits for its own job forever.
  ma_decoder probe;
  if (open_decoder(file, ma_format_unknown, probe) != MA_SUCCESS)
    return false;
  ma_decoder_uninit(&probe);
  // Not async: its format, which seeking needs, is known at once.
  constexpr ma_uint32 kFlags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
  auto slot = std::make_unique<engine_impl::music_slot>();
  if (ma_sound_init_from_file(
          &impl_->engine, file.string().c_str(), kFlags, &impl_->master_bus, nullptr, &slot->sound) != MA_SUCCESS)
    return false;
  slot->name = file.filename().string();
  impl_->preview = std::move(slot);
  if (seconds > 0.0)
    seek_preview(seconds);
  ma_sound_start(&impl_->preview->sound);
  return true;
}

void audio_manager::pause_preview(bool paused) {
  if (!impl_->preview)
    return;
  if (paused)
    ma_sound_stop(&impl_->preview->sound);
  else
    ma_sound_start(&impl_->preview->sound); // from the start again if it ended
}

void audio_manager::seek_preview(double seconds) {
  if (impl_->preview)
    ma_sound_seek_to_second(&impl_->preview->sound, static_cast<float>(std::max(seconds, 0.0)));
}

void audio_manager::stop_preview() {
  if (!impl_->preview)
    return;
  ma_sound_uninit(&impl_->preview->sound);
  impl_->preview.reset();
}

std::optional<audio_manager::preview_position> audio_manager::preview() const {
  if (!impl_->preview)
    return std::nullopt;
  const ma_sound& sound = impl_->preview->sound;
  preview_position out;
  float seconds = 0.0f;
  if (ma_sound_get_cursor_in_seconds(&sound, &seconds) == MA_SUCCESS)
    out.seconds = seconds;
  out.ended = ma_sound_at_end(&sound) == MA_TRUE;
  out.playing = !out.ended && ma_sound_is_playing(&sound) == MA_TRUE;
  return out;
}

std::optional<waveform> read_waveform(
    const std::filesystem::path& file, std::size_t max_peaks, const std::atomic<bool>* cancel) {
  ma_decoder decoder;
  if (open_decoder(file, ma_format_f32, decoder) != MA_SUCCESS)
    return std::nullopt;
  max_peaks = std::max<std::size_t>(max_peaks & ~std::size_t{1}, 2);

  // The length may be unknown until the end: when the list is full, each two
  // peaks become one and later ones cover twice as much.
  waveform out;
  out.sample_rate = decoder.outputSampleRate;
  out.channels = decoder.outputChannels;
  std::uint64_t frames_per_peak = 1, frames_in_peak = 0, total = 0;
  waveform::peak current;
  const auto halve = [&] {
    for (std::size_t i = 0; i < max_peaks / 2; ++i)
      out.peaks[i] = {std::min(out.peaks[2 * i].low, out.peaks[2 * i + 1].low),
          std::max(out.peaks[2 * i].high, out.peaks[2 * i + 1].high)};
    out.peaks.resize(max_peaks / 2);
    frames_per_peak *= 2;
  };
  const auto finish_peak = [&] {
    out.peaks.push_back(current);
    frames_in_peak = 0;
  };

  constexpr ma_uint64 kChunkFrames = 4096;
  std::vector<float> chunk(static_cast<std::size_t>(kChunkFrames) * out.channels);
  bool cancelled = false;
  for (;;) {
    if (cancel && cancel->load(std::memory_order_relaxed)) {
      cancelled = true;
      break;
    }
    ma_uint64 got = 0;
    const ma_result result = ma_decoder_read_pcm_frames(&decoder, chunk.data(), kChunkFrames, &got);
    for (ma_uint64 f = 0; f < got; ++f) {
      const float* frame = chunk.data() + f * out.channels;
      const auto [low, high] = std::minmax_element(frame, frame + out.channels);
      current = frames_in_peak == 0 ? waveform::peak{*low, *high}
                                    : waveform::peak{std::min(current.low, *low), std::max(current.high, *high)};
      if (++frames_in_peak < frames_per_peak)
        continue;
      if (out.peaks.size() == max_peaks)
        halve(); // this peak is then only half done
      else
        finish_peak();
    }
    total += got;
    if (result != MA_SUCCESS || got == 0)
      break;
  }
  ma_decoder_uninit(&decoder);
  if (cancelled || total == 0 || out.sample_rate == 0)
    return std::nullopt;
  if (frames_in_peak > 0) {
    if (out.peaks.size() == max_peaks)
      halve();
    finish_peak();
  }
  out.seconds = static_cast<double>(total) / out.sample_rate;
  return out;
}

// ── music / crossfade ─────────────────────────────────────────────────────────

void audio_manager::start_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms) {
  const std::filesystem::path path = load_sound_file(sound_name);
  if (path.empty())
    return;

  impl_->music_current = std::make_unique<engine_impl::music_slot>();
  ma_result result = ma_sound_init_from_file(
      &impl_->engine, path.string().c_str(), kMusicSoundFlags, &impl_->music_group, nullptr,
      &impl_->music_current->sound);
  if (result != MA_SUCCESS) {
    impl_->music_current.reset();
    log_warning(kLogAudio, "cannot play '" + sound_name + "': not a sound file genie can decode");
    return;
  }
  impl_->music_current->name = path.filename().string();
  ma_sound_set_looping(&impl_->music_current->sound, music_loop_);

  if (fade_in_ms > 0)
    ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, 0.0f, volume, fade_in_ms);
  else
    ma_sound_set_volume(&impl_->music_current->sound, volume);
  ma_sound_start(&impl_->music_current->sound);
}

void audio_manager::play_ui_sound(const std::string& sound_name, float volume, float pitch) {
  const std::filesystem::path path = load_sound_file(sound_name);
  if (path.empty())
    return;
  auto slot = std::make_unique<engine_impl::one_shot>();
  if (ma_sound_init_from_file(&impl_->engine, path.string().c_str(), MA_SOUND_FLAG_NO_SPATIALIZATION,
          &impl_->sfx_bus, nullptr, &slot->sound) != MA_SUCCESS) {
    log_warning(kLogAudio, "cannot play '" + sound_name + "': not a sound file genie can decode");
    return;
  }
  slot->name = path.filename().string();
  ma_sound_set_volume(&slot->sound, volume);
  ma_sound_set_pitch(&slot->sound, pitch);
  ma_sound_start(&slot->sound);
  impl_->ui_sounds.push_back(std::move(slot));
}

void audio_manager::play_sound_at(
    const std::string& sound_name,
    const vec3& at,
    float volume,
    float pitch,
    float min_distance,
    float max_distance) {
  const std::filesystem::path path = load_sound_file(sound_name);
  if (path.empty())
    return;
  auto slot = std::make_unique<engine_impl::one_shot>();
  if (ma_sound_init_from_file(&impl_->engine, path.string().c_str(), 0, &impl_->spatial_group, nullptr, &slot->sound) !=
      MA_SUCCESS) {
    log_warning(kLogAudio, "cannot play '" + sound_name + "': not a sound file genie can decode");
    return;
  }
  slot->name = path.filename().string();
  slot->at = at;
  ma_sound_set_attenuation_model(&slot->sound, ma_attenuation_model_linear);
  ma_sound_set_min_distance(&slot->sound, min_distance);
  ma_sound_set_max_distance(&slot->sound, max_distance);
  ma_sound_set_position(&slot->sound, at.x, impl_->vertical_level_height > 0.0f ? -at.z : at.y, 0.0f);
  ma_sound_set_volume(&slot->sound, volume);
  ma_sound_set_pitch(&slot->sound, pitch);
  ma_sound_start(&slot->sound);
  impl_->ui_sounds.push_back(std::move(slot));
}

std::optional<audio_bus> parse_audio_bus(std::string_view name) {
  if (name == "master" || name == "Master")
    return audio_bus::master;
  if (name == "music" || name == "Music")
    return audio_bus::music;
  if (name == "sfx" || name == "Sfx")
    return audio_bus::sfx;
  return std::nullopt;
}

void audio_manager::set_bus_volume(audio_bus bus, float volume) {
  volume = std::clamp(volume, 0.0f, 4.0f);
  impl_->bus_volumes[static_cast<std::size_t>(bus)].store(volume, std::memory_order_relaxed);
  ma_sound_group* group = bus == audio_bus::master ? &impl_->master_bus
      : bus == audio_bus::music                    ? &impl_->music_bus
                                                   : &impl_->sfx_bus;
  ma_sound_group_set_volume(group, volume);
}

float audio_manager::bus_volume(audio_bus bus) const {
  return impl_->bus_volumes[static_cast<std::size_t>(bus)].load(std::memory_order_relaxed);
}

float audio_manager::debug_bus_gain(audio_bus bus) const {
  ma_sound_group* group = bus == audio_bus::master ? &impl_->master_bus
      : bus == audio_bus::music                    ? &impl_->music_bus
                                                   : &impl_->sfx_bus;
  return ma_sound_group_get_volume(group);
}

void audio_manager::play_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms, bool loop) {
  music_name_ = sound_name;
  music_volume_ = volume;
  music_loop_ = loop;
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
  if (impl_->music_current) {
    ma_sound_uninit(&impl_->music_current->sound);
    impl_->music_current.reset();
  }
  start_music(sound_name, volume, fade_in_ms);
}

void audio_manager::crossfade_to(const std::string& sound_name, float volume, std::uint32_t duration_ms, bool loop) {
  music_name_ = sound_name;
  music_volume_ = volume;
  music_loop_ = loop;
  // A crossfade already in progress is torn down immediately rather than
  // queued -- a deliberate simplification (spec/10_audio/DESIGN.md's
  // "`audio_manager`" section), not a requirement this design couldn't
  // otherwise meet.
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }

  if (impl_->music_current) {
    // ma_sound_set_fade_in_milliseconds() has no "-1 means current volume"
    // special case (that shorthand only exists in the lower-level
    // ma_fader_set_fade_ex()) -- read the actual current fade volume
    // explicitly so the fade-out starts from wherever the track's volume
    // actually is right now, not a hardcoded 1.0.
    float current_volume = ma_sound_get_current_fade_volume(&impl_->music_current->sound);
    ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, current_volume, 0.0f, duration_ms);
    // Pointer move only -- the ma_sound struct itself never relocates (see
    // engine_impl::music_slot's doc comment).
    impl_->music_fading_out = std::move(impl_->music_current);
    impl_->fading_out_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
  }

  start_music(sound_name, volume, duration_ms);
}

void audio_manager::stop_music(std::uint32_t fade_out_ms) {
  music_name_.clear();
  if (!impl_->music_current)
    return;

  if (fade_out_ms == 0) {
    ma_sound_uninit(&impl_->music_current->sound);
    impl_->music_current.reset();
    return;
  }

  float current_volume = ma_sound_get_current_fade_volume(&impl_->music_current->sound);
  ma_sound_set_fade_in_milliseconds(&impl_->music_current->sound, current_volume, 0.0f, fade_out_ms);
  if (impl_->music_fading_out) {
    ma_sound_uninit(&impl_->music_fading_out->sound);
    impl_->music_fading_out.reset();
  }
  impl_->music_fading_out = std::move(impl_->music_current);
  impl_->fading_out_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(fade_out_ms);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_audio_manager() {
  auto proto = dynamic_ptr{"__GenieAudioManager"_rkey, {}};
  proto->addMethod(
      "set_bus_volume"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const auto name = p.get_as<std::string>("bus"_key, std::string{});
            const auto bus = parse_audio_bus(name);
            if (!bus)
              throw std::runtime_error("set_bus_volume: unknown bus '" + name + "' (master, music, sfx)");
            static_cast<audio_manager&>(self).set_bus_volume(*bus, p.get_as<float>("volume"_key, 1.0f));
            return dynamic{};
          },
          attr<DisplayName>("set_bus_volume"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"bus:str", "volume:float"}),
          attr<Description>("Set an audio bus volume. Params: \"bus\" (\"master\", \"music\" or \"sfx\"), "
                            "\"volume\" (float, 0..4).")});
  proto->addMethod(
      "bus_volume"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const auto name = p.get_as<std::string>("bus"_key, std::string{});
            const auto bus = parse_audio_bus(name);
            if (!bus)
              throw std::runtime_error("bus_volume: unknown bus '" + name + "' (master, music, sfx)");
            dynamic result;
            result["value"_key] = static_cast<audio_manager&>(self).bus_volume(*bus);
            return result;
          },
          attr<DisplayName>("bus_volume"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"bus:str"}),
          attr<Description>("An audio bus volume. Params: \"bus\" (\"master\", \"music\" or \"sfx\").")});
  proto->addMethod(
      "play_music"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).play_music(
                p.as<std::string>("sound_name"_key), p.get_as<float>("volume"_key, 1.0f),
                static_cast<std::uint32_t>(p.get_as<std::int32_t>("fade_in_ms"_key, 0)),
                p.get_as<bool>("loop"_key, true));
            return dynamic{};
          },
          attr<DisplayName>("play_music"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(),
          attr<ScriptArgs>(std::vector<std::string>{"sound_name:str", "volume:float", "fade_in_ms:int", "loop:bool"}),
          attr<Description>("Start a non-spatialized background music track, replacing whatever was "
                            "playing with no fade. Params: \"sound_name\" (string), \"volume\" "
                            "(float, default 1.0), \"fade_in_ms\" (int, default 0), "
                            "\"loop\" (bool, default true: repeat it; false plays it once).")});
  proto->addMethod(
      "crossfade_to"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).crossfade_to(
                p.as<std::string>("sound_name"_key), p.get_as<float>("volume"_key, 1.0f),
                static_cast<std::uint32_t>(p.get_as<std::int32_t>("duration_ms"_key, 1000)),
                p.get_as<bool>("loop"_key, true));
            return dynamic{};
          },
          attr<DisplayName>("crossfade_to"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(),
          attr<ScriptArgs>(std::vector<std::string>{"sound_name:str", "volume:float", "duration_ms:int", "loop:bool"}),
          attr<Description>("Fade out the current music track (if any) while fading in a new one. "
                            "Params: \"sound_name\" (string), \"volume\" (float, default 1.0), "
                            "\"duration_ms\" (int, default 1000), "
                            "\"loop\" (bool, default true: repeat it; false plays it once).")});
  proto->addMethod(
      "play_sound"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).play_ui_sound(
                p.as<std::string>("sound_name"_key),
                p.get_as<float>("volume"_key, 1.0f),
                p.get_as<float>("pitch"_key, 1.0f));
            return dynamic{};
          },
          attr<DisplayName>("play_sound"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(),
          attr<ScriptArgs>(std::vector<std::string>{"sound_name:str", "volume:float", "pitch:float"}),
          attr<Description>("Play a sound once on the sfx bus, without a position and beside the sounds already "
                            "playing. Params: \"sound_name\" (string), \"volume\" (float, default 1.0), \"pitch\" "
                            "(float, default 1.0: above it higher and faster).")});
  proto->addMethod(
      "play_sound_at"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).play_sound_at(
                p.as<std::string>("sound_name"_key),
                vec3{p.as<float>("x"_key), p.as<float>("y"_key), p.get_as<float>("z"_key, 0.0f)},
                p.get_as<float>("volume"_key, 1.0f),
                p.get_as<float>("pitch"_key, 1.0f),
                p.get_as<float>("min_distance"_key, 1.0f),
                p.get_as<float>("max_distance"_key, 1000.0f));
            return dynamic{};
          },
          attr<DisplayName>("play_sound_at"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(),
          attr<ScriptArgs>(std::vector<std::string>{
              "sound_name:str",
              "x:float",
              "y:float",
              "z:float",
              "volume:float",
              "pitch:float",
              "min_distance:float",
              "max_distance:float"}),
          attr<Description>("Play a sound once at a place of the scene, without an object; it ends with the scene. "
                            "Params: \"sound_name\" (string), \"x\", \"y\", \"z\" (float, \"z\" default 0: the height, "
                            "heard in a side view), \"volume\" and \"pitch\" (float, default 1.0), \"min_distance\" "
                            "(float, default 1.0: full up to there) and \"max_distance\" (float, default 1000.0: "
                            "silent from there).")});
  proto->addMethod(
      "stop_music"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<audio_manager&>(self).stop_music(
                static_cast<std::uint32_t>(p.get_as<std::int32_t>("fade_out_ms"_key, 0)));
            return dynamic{};
          },
          attr<DisplayName>("stop_music"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"fade_out_ms:int"}),
          attr<Description>("Fade out and stop the music bus. Params: \"fade_out_ms\" (int, default 0).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Audio Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session audio playback engine: spatializes every audio_source relative "
                        "to the scene's audio_listener, and drives an independent music/crossfade "
                        "bus via play_music()/crossfade_to()/stop_music()."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
