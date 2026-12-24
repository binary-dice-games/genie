// MIT License © 2026 Binary Dice Games
/**
 * @file layers_window.hpp
 * @brief genie::layers_window -- the scene and its layers, registered as
 *        "LayersWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;

/**
 * @brief Lists a scene's layers, back to front, under a row for the scene
 *        itself (spec/09_editor/DESIGN.md section 3, "Layers panel").
 *
 * Clicking a layer selects it for the Inspector and makes it the active
 * layer, the one whose objects the Hierarchy shows. Clicking the scene row
 * selects the scene; a `.prefab` dropped on it becomes an instance in the
 * active layer.
 *
 * Layer rows carry the visibility and lock buttons, reorder by drag and drop,
 * and take objects dragged from the Hierarchy: they move to the layer's top
 * level.
 */
class layers_window : public wish::form {
 public:
  explicit layers_window(bison::dynamic&& base);
  ~layers_window() override;

  /// @brief `"__setter"` hook: a `"scene"` patch switches the shown scene.
  bison::dynamic on_set(const bison::dynamic& patch);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// What a layer row shows.
  struct layer_row {
    bison::key_t key;
    std::string label;
    bool sketch = false;
    bool visible = true;
    bool locked = false;
    bool operator==(const layer_row&) const = default;
  };
  /// Everything the list shows; it is rebuilt only when this changes.
  struct contents {
    std::string scene_label;
    bool scene_selected = false;
    bison::key_t active{0U};
    bison::key_t selected{0U};
    std::vector<layer_row> rows;
    bool operator==(const contents&) const = default;
  };
  enum class row_action { rename, remove, frame, toggle_visible, toggle_lock };

  void refresh_from_scene(context& gs);
  void rebuild(context& gs);
  void run_row_action(context& gs, row_action action, const layer_row& row);
  void on_row_dropped(context& gs, const layer_row& target, const bison::dynamic& payload);
  /// @brief Move the layer @p dragged next to @p target.
  void reorder(context& gs, bison::key_t dragged, bison::key_t target, bool after);
  void instantiate_dropped_prefab(context& gs, const bison::dynamic& payload);

  wish::ui_element_ptr list_ptr_;
  wish::ui_element_ptr scene_ptr_;
  bison::key_t window_id_;
  bison::key_t scene_id_;
  bison::key_t add_layer_id_;
  bison::key_t add_sketch_id_;
  bison::key_t scene_name_;
  contents shown_;
  stamped_elements elements_;
  /// Row wish id -> index in `shown_.rows`.
  std::unordered_map<bison::key_t, size_t, bison::key_t, bison::key_t> row_ids_;
  /// Row button or context-menu item wish id -> its action and row index.
  std::unordered_map<bison::key_t, std::pair<row_action, size_t>, bison::key_t, bison::key_t> action_ids_;

  subscription_id scene_changed_sub_{0};
  subscription_id select_sub_{0};
};

/// @brief Registers `"LayersWindow"` in the `"genie"` namespace. Safe to call
///        more than once.
void register_layers_window();

} // namespace bdg::genie
