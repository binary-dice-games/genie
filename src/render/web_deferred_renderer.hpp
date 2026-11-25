// MIT License © 2026 Binary Dice Games
/**
 * @file web_deferred_renderer.hpp
 * @brief genie::web_deferred_renderer -- a browser-backed renderer backend
 *        implementing deferred_capable_renderer via WebGL2 multi-render-target
 *        (MRT) + depth-stencil support (spec/07_rendering/DESIGN.md's
 *        "`web_deferred_renderer`" section).
 *
 * Lives entirely in genie, not wish, mirroring sdl3_gpu_renderer's own
 * precedent (see that file's header comment): `bdg::wish::imgui_renderer` is
 * already a generic, publicly-virtual base with no backend-specific
 * assumptions, and `wish::web_renderer`'s civetweb HTTP/WebSocket wrapper
 * (`web/civetweb_server.hpp`) and wire-format codec (`web/draw_protocol.hpp`)
 * are both ordinary public wish headers, not private to web_renderer -- so
 * this class can reuse them directly for ordinary widget streaming without
 * any wish-level change, while adding its own G-buffer pass protocol
 * extension (web_gbuffer_protocol.hpp) and browser client
 * (resources/embedded/web_deferred/) entirely in genie's own tree.
 *
 * wish's existing `web_renderer` (forward rendering only, per
 * spec/07_rendering/DESIGN.md's "`web_deferred_renderer`" section) is untouched
 * and remains the default `--renderer web` backend; this is an additional,
 * separate backend selected via `--renderer web_deferred`.
 *
 * Only compiled when GENIE_ENABLE_WEB_DEFERRED is ON (src/CMakeLists.txt) --
 * requires WISH_ENABLE_WEB=ON (wish's own web renderer must be built, since
 * this class links the same civetweb/draw_protocol machinery).
 *
 * Scope cuts relative to wish::web_renderer, deliberate for this v1 (this is
 * a debugging/automation-focused backend, not a production interactive one):
 *   - No persistent browser resource cache (TEX_CHECK/CACHE_RESPONSE) -- every
 *     texture is always fully (re)uploaded. A pure performance optimization,
 *     not a correctness requirement.
 *   - No OS clipboard bridging -- ImGui falls back to its own session-local
 *     clipboard (copy/paste works within one running app, just not against
 *     the real OS clipboard). See web_renderer.hpp's identical fallback note.
 *   - No ordinary (`imgui_renderer::begin_render_target`/`end_render_target`/
 *     `flush_draw_list`) offscreen-target support -- left at the base no-op,
 *     mirroring sdl3_gpu_renderer's identical choice ("only needed if a
 *     Forward-mode Viewport is ever pointed at this backend; not required
 *     for deferred rendering to work").
 */
#pragma once

#ifdef GENIE_WEB_DEFERRED_ENABLED

#include "src/render/deferred_renderer.hpp"
#include "src/render/web_input_source.hpp"

#include <imgui/imgui_renderer.hpp>
#include <web/civetweb_server.hpp>
#include <web/draw_protocol.hpp>

#ifdef WISH_AUTOMATION_ENABLED
#include <automation/automation_query.hpp>
#endif

#include "src/bison/bison_sync.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

/**
 * @brief Browser-backed renderer combining `wish::imgui_renderer` (ordinary
 *        widgets, via `wish::draw_protocol`) with `deferred_capable_renderer`
 *        (deferred `Viewport` G-buffer passes, via `web_gbuffer_protocol`).
 *
 * Frame lifecycle mirrors `wish::web_renderer` closely (see that class's doc
 * comment) -- there is no shared base to inherit its orchestration logic
 * from (private to web_renderer.cpp), so this class reimplements it, the
 * same relationship `sdl3_gpu_renderer` has to `wish::sdl3_renderer`.
 */
class web_deferred_renderer : public bdg::wish::imgui_renderer,
                               public deferred_capable_renderer,
                               public web_input_source {
 public:
  explicit web_deferred_renderer(std::string bind_addr = "127.0.0.1", int port = 8081, int font_size = 16,
      bdg::wish::render_fn_map extra_render_fns = {});
  ~web_deferred_renderer() override;

  // ── bdg::wish::renderer / imgui_renderer ────────────────────────────────
  void setup() override;
  void teardown() override;
  bool poll_events() override;
  void begin_frame() override;
  void render_server_frame(const std::vector<bdg::wish::sync_context_ptr>& sessions) override;
  void end_frame() override;
  bool should_quit() const override;
  void request_quit();

  ImTextureID get_or_load_texture(const std::string& src, const std::filesystem::path& resource_dir,
      const std::unordered_map<std::string, uint32_t>* embedded_crc32s = nullptr) override;
  ImFont* get_or_load_font(const std::string& path, float size) override;

#ifdef WISH_AUTOMATION_ENABLED
  // Mirrors wish::web_renderer's identical automation hooks field-for-field
  // (see that class's doc comments) -- reuses bdg::wish::automation's pure,
  // public tree-snapshot builder, no wish-level change needed.
  void render_node(const bdg::wish::ui_element& node, const bdg::wish::context& s) override;
  void service_automation_queries(const bdg::wish::context& s) override;
  void service_automation_queries() override;
#endif

  /// @brief The actual bound HTTP/WebSocket port (resolves ephemeral port
  ///        `0`); `0` if `setup()` has not run.
  int actual_port() const {
    return server_ ? server_->actual_port() : 0;
  }

  // ── deferred_capable_renderer ────────────────────────────────────────────
  gpu_target_group begin_gpu_pass(const gpu_pass_desc& desc) override;
  void end_gpu_pass() override;
  gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) override;
  void draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count, const uint16_t* indices,
      int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data = nullptr,
      size_t uniform_bytes = 0) override;
  ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) override;
  ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override;
  gpu_dynamic_texture create_dynamic_texture(int width, int height) override;
  void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) override;
  ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex) override;
  void destroy_dynamic_texture(gpu_dynamic_texture tex) override;

  // ── web_input_source ─────────────────────────────────────────────────────
  std::vector<web_touch_event> poll_touch_samples() override;
  std::optional<web_motion_sample> poll_motion_sample() override;

 private:
  // ── ordinary widget streaming state (mirrors wish::web_renderer) ────────

  std::string bind_addr_;
  int port_;
  int font_size_;
  std::atomic<bool> quit_{false};
  std::atomic<bool> activity_{false};

  std::unique_ptr<bdg::wish::civetweb_server> server_;
  std::filesystem::path web_assets_dir_;
  std::string ini_path_;

  bison::synchronized<std::vector<bdg::wish::ws_connection_id>> pending_sync_;
  bison::synchronized<std::deque<bdg::wish::web_input_event>> input_queue_;
  bison::synchronized<std::optional<bdg::wish::web_resize_event>> pending_resize_;

  // Populated by begin_frame()'s input_queue_ drain (touch_down/move/up/
  // cancel and motion cases, which aren't ImGui io concepts -- see that
  // function), drained in turn by poll_touch_samples()/poll_motion_sample()
  // (web_input_source) once per frame from genie_ui_renderer.cpp's
  // update_session()'s input_manager bridge. A second, small buffer rather
  // than reusing input_queue_ itself: that queue is drained (and its
  // wish::web_input_event entries fully consumed) inside begin_frame(),
  // before render_server_frame() -> update_session() ever runs
  // input_manager->tick() for this frame.
  bison::synchronized<std::vector<web_touch_event>> pending_touch_events_;
  bison::synchronized<std::optional<web_motion_sample>> pending_motion_sample_;

  struct modifier_state {
    bool left = false;
    bool right = false;
    bool any() const {
      return left || right;
    }
  };
  modifier_state mod_ctrl_, mod_shift_, mod_alt_, mod_super_;

  std::unordered_map<ImTextureData*, uint32_t> texture_ids_;
  std::unordered_map<uint32_t, ImTextureData*> textures_by_id_;
  uint32_t next_texture_id_ = 1;
  std::vector<std::unique_ptr<ImTextureData>> loaded_textures_;
  std::unordered_map<std::string, ImTextureData*> loaded_by_src_;

  struct FontKey {
    std::string path;
    float size{0.0f};
    bool operator<(const FontKey& o) const {
      if (path != o.path)
        return path < o.path;
      return size < o.size;
    }
  };
  std::map<FontKey, ImFont*> font_cache_;

  // ── deferred G-buffer pass state (web_gbuffer_protocol) ─────────────────

  // Keyed by (color_count, depth_stencil) -- genie only ever requests two
  // distinct shapes in practice (the 3-color+depth G-buffer, the 1-color
  // lit-result), so a stable id per *shape* (not per call) is enough; the
  // browser resizes its own framebuffer lazily from the width/height carried
  // on every draw message (see web_gbuffer_protocol.hpp's doc comment) --
  // no server-side resize/recreate bookkeeping is needed.
  struct target_group_state {
    uint32_t group_id = 0;
  };
  std::unordered_map<uint64_t, target_group_state> target_groups_;
  uint32_t next_group_id_ = 1;

  // Set by begin_gpu_pass(), cleared by end_gpu_pass(); draw_gpu() reads
  // these to know which group/shape the next draw message targets.
  target_group_state* current_group_ = nullptr;
  int current_width_ = 0;
  int current_height_ = 0;
  // gpu_pass_desc::depth_source's group id, or 0 if unset this pass --
  // milestone (f)'s particle pass carries this on the wire so the browser
  // knows which group's depth-stencil renderbuffer to borrow for occlusion.
  uint32_t current_depth_source_group_id_ = 0;

  enum class pipeline_kind { geometry, lighting, particle };
  struct compiled_pipeline {
    pipeline_kind kind = pipeline_kind::geometry;
    uint32_t vertex_stride = 0;
  };
  // Keyed by pipeline_kind -- only three fixed pipelines ever exist (the "one
  // fixed set of geometry/lighting/particle shaders" scope limit in
  // spec/07_rendering/DESIGN.md's "`web_deferred_renderer`" section, shared
  // with sdl3_gpu_renderer), so shader source is never transmitted:
  // resources/embedded/web_deferred/client.js hardcodes all three programs,
  // selecting between them purely by wire message type (GEOMETRY_DRAW /
  // LIGHTING_DRAW / PARTICLE_DRAW) -- see web_gbuffer_shaders.hpp's doc
  // comment.
  std::map<pipeline_kind, compiled_pipeline> pipeline_cache_;

  std::unordered_map<uint32_t, ImTextureData*> solid_textures_;

  // Unlike loaded_textures_/solid_textures_ (both cached forever, never
  // destroyed), a dynamic texture's lifetime is tied to one video_component
  // instance's playback -- destroy_dynamic_texture() erases its entry here,
  // freeing the ImTextureData once the browser has been told to release the
  // matching GPU resource.
  std::vector<std::unique_ptr<ImTextureData>> dynamic_textures_;

#ifdef WISH_AUTOMATION_ENABLED
  bdg::wish::automation::hit_test_map hit_test_map_;
  bison::synchronized<std::deque<std::pair<bdg::wish::ws_connection_id, std::string>>> pending_tree_queries_;
  uint64_t last_broadcast_log_seq_ = 0;
#endif
};

} // namespace bdg::genie

#endif // GENIE_WEB_DEFERRED_ENABLED
