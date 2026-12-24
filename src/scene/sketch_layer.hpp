// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_layer.hpp
 * @brief genie::sketch_layer -- a named sketch: a `layer` subclass holding
 *        `sketch_element`s instead of objects, registered "SketchLayer"
 *        (spec/32_sketch_layer/DESIGN.md section 3.1).
 *
 * Fields (registered by `register_sketch_layer()`, on top of `layer`'s):
 * - `"elements"` (`dynamic_ptr`) -- named collection of `sketch_element`s keyed
 *   `e<id>`; draw order by element `"order"`.
 * - `"next_id"` (`int32_t`) -- next element id; never reused.
 * - `"opacity"` (`float`, default `0.9`) -- whole-layer fade.
 * - `"view"` (`Enum`, default `Ground`) and `"depth"` (`float`) -- the sheet
 *   the sketch is drawn on (`sketch_plane`).
 *
 * A sketch layer is world-space, on the ground or on a vertical sheet, drawn above the game
 * layers in the editor, and refuses objects (`accepts_objects()` is false).
 * Game mode ignores it.
 */
#pragma once

#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_element.hpp"
#include "src/scene/sketch_plane.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

class sketch_layer : public layer {
 public:
  explicit sketch_layer(bison::dynamic&& base) : layer(std::move(base)) {}

  /// @brief Keeps a clone a `sketch_layer` (see `bison::cloneable_dynamic`).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<sketch_layer>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool accepts_objects() const override { return false; }

  /// @brief Whole-layer opacity in [0, 1].
  float opacity() const;
  /// @brief The sheet the elements' points lie on.
  sketch_plane plane() const;
  /// @brief Moves the drawing to @p plane; the elements keep their points.
  void set_plane(const sketch_plane& plane);
  /// @brief Number of elements.
  std::size_t element_count() const;

  /// @brief Elements in draw order (`"order"`, then id).
  std::vector<sketch_element*> elements() const;
  /// @brief Element with @p id, or nullptr.
  sketch_element* find_element(int32_t id) const;

  /// @brief Adds @p element: assigns the next id, puts it on top of the draw
  ///        order and gives it a seed when it has none. Returns the stored
  ///        element, or nullptr when the layer holds `kMaxElements` already.
  sketch_element* add_element(std::shared_ptr<sketch_element> element);
  /// @brief Reserves and returns the next element id (bumps `"next_id"`), for
  ///        callers that build an element before committing it with
  ///        `put_element()` (the editor's undoable commands).
  int32_t allocate_id();
  /// @brief Highest element `"order"` (0 when empty).
  int32_t top_order() const;

  /// @brief Stores @p element under its own existing id (undo/redo and
  ///        loading), replacing any element with that id; keeps `"next_id"`
  ///        past it. Returns the stored element.
  sketch_element* put_element(std::shared_ptr<sketch_element> element);
  /// @brief Removes the element with @p id; false if absent.
  bool remove_element(int32_t id);

  /// @brief Applies `sketch_element::clamp_limits()` to every element and
  ///        drops elements past `sketch_limits::kMaxElements` (highest ids
  ///        first). Returns true if anything changed.
  bool clamp_limits();

 private:
  bison::dynamic* elements_collection() const;
};

/// @brief Sketch layers of @p s in render order with their names.
std::vector<std::pair<std::string, sketch_layer*>> sketch_layers(const scene& s);

/// @brief The collection key a sketch layer is stored under: its stable
///        identity (a rename changes the display name, never the key).
std::optional<bison::key_t> sketch_layer_key(const scene& s, const sketch_layer* layer);

/// @brief The sketch layer stored under @p key, or nullptr.
sketch_layer* find_sketch_layer_by_key(const scene& s, bison::key_t key);

/// @brief Display name of @p layer (its `"name"` field).
std::string sketch_layer_name(const scene& s, const sketch_layer* layer);

/// @brief Case-insensitive lookup by name (surrounding whitespace ignored);
///        nullptr when absent.
sketch_layer* find_sketch_layer(const scene& s, std::string_view name);

/// @brief True if no sketch layer other than @p ignore is called @p name
///        (case-insensitive).
bool sketch_name_available(const scene& s, std::string_view name, const sketch_layer* ignore = nullptr);

/// @brief @p base, or `base 2`, `base 3`, ... when taken.
std::string unique_sketch_name(const scene& s, const std::string& base);

/// @brief Creates a sketch layer named @p name (made unique), adds it to @p s
///        and returns it.
sketch_layer* create_sketch_layer(scene& s, const std::string& name);

/// @brief `clamp_limits()` on every sketch layer of @p s (used after load).
void clamp_sketch_limits(scene& s);

/// @brief Registers `"SketchLayer"` (parent `"Layer"`). Call after `register_layer()`.
void register_sketch_layer();

} // namespace bdg::genie
