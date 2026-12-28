// MIT License © 2026 Binary Dice Games
/**
 * @file post_chain.hpp
 * @brief Post-processing effect definitions and the chain planner
 *        (spec/34_post_processing/DESIGN.md sections 3.1-3.4 and 4).
 *
 * `effect_definition` is the loaded, validated content of a
 * `post_effect_asset`; `plan_post_chain()` turns a camera's resolved slots
 * into the ordered list of passes the renderer runs. Both are pure data and
 * logic: no GPU calls, no scene graph, no locking -- so the planner is unit
 * tested without a renderer.
 */
#pragma once

#include "src/core/revision.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/post_shader_prelude.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::post {

// ── Effect definitions ─────────────────────────────────────────────────────

/// @brief Where an effect runs relative to the built-in resolve (section 3.4).
enum class effect_stage : int32_t { Scene = 0, Final = 1 };

/// @brief A pass's target format: the stage's (`Auto`), `RGBA8` or `RGBA16F`.
enum class pass_format : int32_t { Auto = 0, LDR = 1, HDR = 2 };

/// @brief The camera's tone curve in the resolve.
enum class tonemapper : int32_t { None = 0, Reinhard = 1, ACES = 2, AgX = 3 };

/// @brief One declared parameter (mirrors `"ShaderParamDesc"`).
struct param_def {
  std::string name;
  int32_t components = 1;
  std::array<float, 4> default_value{0.0f, 0.0f, 0.0f, 0.0f};
  std::string display_name;
  std::string description;
  std::string kind = "Float"; ///< Inspector widget: Float, Color, Bool, Int, Enum, Direction, WorldPosition.
  bool has_range = false;
  float min = 0.0f;
  float max = 1.0f;
  std::vector<std::string> options; ///< `Enum` labels; the value is the index.
};

/// @brief One declared texture (mirrors `"PostTextureDesc"`).
struct texture_def {
  std::string name;
  std::string default_path; ///< Asset path; empty binds a white texture.
  texture_filter filter = texture_filter::Linear;
  texture_wrap wrap = texture_wrap::Clamp;
  std::string display_name; ///< Inspector caption.
  std::string description;  ///< Inspector tooltip.
};

/// @brief One pass (mirrors `"PostPassDesc"`) with its loaded code.
struct pass_def {
  std::string name;
  float scale = 1.0f;          ///< Relative to the effect's input size.
  bool viewport_scale = false; ///< `"scale": "viewport"`: the Viewport's size.
  pass_format format = pass_format::Auto;
  std::vector<std::string> inputs; ///< Sampler names in binding order.
  std::vector<uint8_t> fragment_spv;
  std::string fragment_glsl; ///< `#version 330 core` text.
};

/**
 * @brief The effective declaration of an effect. For a preset this is the
 *        base effect's definition with the preset's default values applied
 *        (`apply_preset()`).
 */
struct effect_definition {
  /// Identifies the pass code (pipeline cache key); a preset's copy keeps it.
  uint64_t revision = next_revision();
  std::string display_name;
  std::string description;
  std::string category;
  effect_stage stage = effect_stage::Final;
  int32_t history = 0;
  bool feedback = false;
  std::vector<param_def> params;
  std::vector<texture_def> textures;
  std::vector<pass_def> passes;

  /// @brief The uniform layout of the params (prelude order).
  std::vector<param_decl> param_decls() const;
  /// @brief Index of parameter @p name, or -1.
  int find_param(const std::string& name) const;
  /// @brief Index of texture @p name, or -1.
  int find_texture(const std::string& name) const;
};

/// @brief A preset's overrides of its base effect's defaults.
struct preset_values {
  std::map<std::string, std::vector<float>> params;
  std::map<std::string, std::string> textures;
};

/// @brief @p base with @p preset's values as defaults (mismatched shapes and
///        unknown names are ignored), and @p preset's display text when set.
effect_definition apply_preset(const effect_definition& base, const preset_values& preset,
    const std::string& display_name, const std::string& description, const std::string& category);

// ── Planning ───────────────────────────────────────────────────────────────

/// @brief Where a slot's effect shows, from the `sight` buffer
///        (spec/52_visibility/DESIGN.md section 3.7).
enum class effect_region : int32_t { All = 0, Visible = 1, Hidden = 2, Remembered = 3, Unexplored = 4 };

/// @brief The names of `effect_region`, in value order.
inline constexpr const char* kRegionNames[] = {"All", "Visible", "Hidden", "Remembered", "Unexplored"};

/// @brief A camera slot's state, read from `camera_component::"post_effects"`.
struct slot_state {
  std::string effect;
  bool enabled = true;
  float weight = 1.0f;
  effect_region region = effect_region::All;
  std::map<std::string, std::vector<float>> param_overrides;
  std::map<std::string, std::string> texture_overrides;

  bool operator==(const slot_state&) const = default;
};

/// @brief A slot with its effect resolved (null: not loaded or invalid).
struct resolved_slot {
  slot_state state;
  std::shared_ptr<const effect_definition> definition;

  bool operator==(const resolved_slot&) const = default;
};

/// @brief Frame-level inputs to `plan_post_chain()`.
struct plan_settings {
  int scene_width = 0;     ///< Internal resolution (or the Viewport's size).
  int scene_height = 0;
  int viewport_width = 0;  ///< The Viewport on screen.
  int viewport_height = 0;
  bool hdr_requested = false;
  bool hdr_supported = true;
  bool internal_resolution = false; ///< The camera sets `"internal_resolution"`.
  /// Run a resolve-only chain even with no slots (a tinted camera with a
  /// layer drawn after post-processing, DESIGN section 3.9).
  bool force_resolve = false;
  tonemapper tone = tonemapper::None;

  bool operator==(const plan_settings&) const = default;
};

/// @brief What a pass samples at one binding.
enum class input_kind {
  source,   ///< The slot's input (previous slot's output, or the scene).
  scene,    ///< The chain's input.
  albedo,
  normal,
  light,
  motion,
  depth,    ///< The aux motion/depth target (same texture as motion).
  mask,
  sight,    ///< The sight buffer (spec/52_visibility).
  history,  ///< `index`: frames back minus one (history0 = 0).
  feedback, ///< This slot's previous output.
  pass,     ///< `index`: an earlier pass of the same slot.
  texture,  ///< `index`: the effect's declared texture.
};

/// @brief One sampler binding of a planned pass.
struct input_binding {
  input_kind kind = input_kind::source;
  int index = 0;
  std::string texture_path; ///< `texture`: the effective asset path.
  gpu_sampler_state sampler{};
};

/// @brief One pass to run, in chain order.
struct planned_pass {
  int slot_index = -1;  ///< Camera slot; -1 for the built-in resolve.
  int pass_index = 0;   ///< Index within the effect.
  int chain_slot = -1;  ///< Position of the slot among the planned slots (stable target ids).
  std::shared_ptr<const effect_definition> definition; ///< Null for the resolve and region blends.
  /// Not `All`: the built-in pass after a slot that keeps the slot's output
  /// only inside the region (its input elsewhere).
  effect_region region = effect_region::All;
  int width = 0;
  int height = 0;
  gpu_target_format format = gpu_target_format::RGBA8;
  std::vector<input_binding> inputs;
  bool last_in_slot = true;
  float weight = 1.0f;
  /// The effect's params, std140-packed as they follow `frame_uniforms`.
  std::vector<uint8_t> param_bytes;
};

/// @brief The ordered chain and the frame inputs it needs.
struct post_plan {
  bool runs = false;           ///< False: render exactly as without post-processing.
  std::vector<planned_pass> passes;
  size_t resolve_index = 0;    ///< Index of the resolve pass in `passes`.
  int scene_width = 0;
  int scene_height = 0;
  gpu_target_format scene_format = gpu_target_format::RGBA8; ///< Lit target and Scene stage.
  bool hdr = false;            ///< Scene stage is RGBA16F.
  bool hdr_fallback = false;   ///< HDR requested but unsupported.
  bool needs_light = false;
  bool needs_motion = false;   ///< Velocity tracking (motion input).
  bool needs_aux = false;      ///< Aux pass (motion, depth or mask).
  bool needs_mask = false;
  bool needs_sight = false; ///< A region or the `sight` input.
  int history_depth = 0;
  std::vector<int> feedback_slots; ///< Chain slots that keep a feedback target.
  std::vector<std::string> warnings; ///< Skipped slots and ignored overrides.
};

/// @brief Maximum camera slots considered (DESIGN section 7).
inline constexpr int kMaxSlots = 16;

/**
 * @brief Plans the chain for @p slots (camera order) under @p settings.
 *
 * Disabled slots and slots without a definition are skipped (a warning for
 * the latter); Scene-stage slots run before the resolve, Final-stage ones
 * after it, each group in slot order. A relative pass scale is relative to
 * the slot's input size (the previous slot's output); `viewport` uses the
 * Viewport's size. `runs` is false when there are no planned slots, HDR is
 * off, no internal resolution is set and no resolve is forced.
 */
post_plan plan_post_chain(const std::vector<resolved_slot>& slots, const plan_settings& settings);

/// @brief The effective value of parameter @p index of @p def for @p state:
///        the slot override when it has the right size, else the default.
std::array<float, 4> effective_param(const effect_definition& def, size_t index, const slot_state& state);

} // namespace bdg::genie::post
