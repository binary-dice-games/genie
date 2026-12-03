// MIT License © 2026 Binary Dice Games
/**
 * @file animation_data.hpp
 * @brief The property-animation model: animations, groups, tracks and keys,
 *        their `.animation` JSON source, `.anim` binary form and sampling
 *        (spec/37_animation_system/DESIGN.md section 2).
 *
 * Depends on bison and nlohmann_json only: the `animation` toolchain builds
 * it without `genie_core`.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace bdg::genie {

// ── Types ────────────────────────────────────────────────────────────────────

/// @brief Value type of a track. `Float`, `Int` and `Vector` interpolate; the
///        rest only step.
enum class anim_type { Float, Int, Vector, Bool, String, Key };

/// @brief Stable name of @p type, as written in `.animation` files.
const char* anim_type_name(anim_type type);

/// @brief Inverse of anim_type_name().
std::optional<anim_type> anim_type_from_name(const std::string& name);

/// @brief A key's value. A `Key` track holds a `bison::key_t` or, for an
///        integer enum field, an `int32_t`.
using anim_value = std::variant<float, int32_t, std::vector<float>, bool, std::string, bison::key_t>;

/// @brief Whether @p value is a legal value of a @p type track.
bool anim_value_matches(const anim_value& value, anim_type type);

/// @brief The type a bare @p value would be keyed as (no attributes: an enum
///        `int32_t` reads as `Int`).
std::optional<anim_type> anim_type_of_value(const bison::field& value);

/// @brief @p value as a bison field.
bison::field anim_value_to_field(const anim_value& value);

/// @brief The value of @p field for a @p type track, or nullopt if the field
///        cannot be read as that type (int converts to float).
std::optional<anim_value> anim_value_from_field(const bison::field& field, anim_type type);

/// @brief How the segment from a key to the next one is interpolated.
enum class anim_interp { Step, Linear, EaseIn, EaseOut, EaseInOut, Bezier };

const char* anim_interp_name(anim_interp interp);
std::optional<anim_interp> anim_interp_from_name(const std::string& name);

struct anim_key {
  int32_t frame = 0;
  anim_value value = 0.0f;
  anim_interp interp = anim_interp::Linear;
  /// Control points `x1, y1, x2, y2` of a `Bezier` segment (CSS style).
  std::array<float, 4> bezier{0.25f, 0.1f, 0.25f, 1.0f};
  bool operator==(const anim_key&) const = default;
};

struct anim_track {
  std::string field;
  anim_type type = anim_type::Float;
  std::vector<anim_key> keys; ///< Sorted by frame, one per frame.
  bool operator==(const anim_track&) const = default;
};

/// @brief The tracks of one component (or of the object itself) of one target.
struct anim_group {
  std::vector<std::string> target; ///< Object names below the root; empty = it.
  std::string component;           ///< Class name; empty = the object.
  std::vector<anim_track> tracks;
  bool operator==(const anim_group&) const = default;

  anim_track* find_track(const std::string& field);
};

/// @brief One animation ("run", "jump", ...).
struct anim_clip {
  std::string name;
  float frame_rate = 30.0f;
  int32_t duration = 30; ///< Frames.
  bool loop = true;
  std::vector<anim_group> groups;
  bool operator==(const anim_clip&) const = default;

  anim_group* find_group(const std::vector<std::string>& target, const std::string& component);
  /// @brief Length in seconds.
  float seconds() const { return frame_rate > 0.0f ? static_cast<float>(duration) / frame_rate : 0.0f; }
};

/// @brief The content of one animation asset.
struct animation_data {
  std::vector<anim_clip> clips; ///< Ordered; names unique.
  bool operator==(const animation_data&) const = default;

  anim_clip* find(const std::string& name);
  const anim_clip* find(const std::string& name) const;

  /// @brief Append an empty animation. @return false if the name is taken or
  ///        empty.
  bool add_clip(const std::string& name);
  bool remove_clip(const std::string& name);
  bool rename_clip(const std::string& from, const std::string& to);

  /**
   * @brief Add or replace the key at `key.frame`, creating the group and
   *        track as needed.
   * @return false if @p clip is unknown, the frame is negative or the value
   *         does not match @p type or an existing track's type.
   */
  bool set_key(
      const std::string& clip,
      const std::vector<std::string>& target,
      const std::string& component,
      const std::string& field,
      anim_type type,
      anim_key key);
  /// @brief Remove one key (and its track and group once empty).
  bool remove_key(
      const std::string& clip,
      const std::vector<std::string>& target,
      const std::string& component,
      const std::string& field,
      int32_t frame);
  bool remove_track(
      const std::string& clip,
      const std::vector<std::string>& target,
      const std::string& component,
      const std::string& field);
  bool remove_group(const std::string& clip, const std::vector<std::string>& target, const std::string& component);
};

// ── Sampling ─────────────────────────────────────────────────────────────────

/// @brief Eased position of @p t (0..1) along a segment of kind @p key.interp.
float anim_ease(const anim_key& key, float t);

/**
 * @brief The track's value at @p frame (fractional). Holds the first key
 *        before it and the last key after it.
 * @return nullopt if the track has no keys.
 */
std::optional<anim_value> sample_track(const anim_track& track, float frame);

/// @brief Blend @p from toward @p to by @p weight (0..1). Step-only types and
///        mismatched values switch at 0.5. @p angle takes the shortest arc.
anim_value blend_anim_values(const anim_value& from, const anim_value& to, float weight, bool angle = false);

// ── Serialization ────────────────────────────────────────────────────────────

/// @brief Version of the `.animation` source and of the `.anim` binary.
inline constexpr uint32_t kAnimationFormatVersion = 1;

/// @brief The deterministic `.animation` JSON text of @p data.
std::string animation_to_json(const animation_data& data);

/// @brief Parse and validate `.animation` JSON.
/// @throws std::runtime_error naming the offending animation, track and frame.
animation_data animation_from_json(const std::string& text);

/// @brief @p data as a bison object tree (classes `Animation`,
///        `AnimationGroup`, `AnimationTrack`, `AnimationKey`).
bison::dynamic_ptr animation_to_dynamic(const animation_data& data);

/// @brief Inverse of animation_to_dynamic().
/// @throws std::runtime_error on a malformed tree.
animation_data animation_from_dynamic(const bison::dynamic& root);

/// @brief The `.anim` file content: magic, version, bison serialization.
std::vector<uint8_t> animation_to_binary(const animation_data& data);

/// @brief Parse `.anim` content.
/// @throws std::runtime_error on a wrong magic or version, or truncation.
animation_data animation_from_binary(const uint8_t* bytes, size_t size);

/// @brief Register the four bison classes in the "genie" namespace. Safe to
///        call more than once.
void register_animation_data_classes();

} // namespace bdg::genie
