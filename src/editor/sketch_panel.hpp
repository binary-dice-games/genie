// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_panel.hpp
 * @brief genie::sketch_panel -- the editor's Sketch panel
 *        (spec/32_sketch_layer/DESIGN.md section 6.3), registered as
 *        "SketchPanel": the sketch list (new/delete, visible, locked, active,
 *        onion fade), tool buttons, style and color controls, the symbol
 *        palette and the selected element's meaning fields.
 */
#pragma once

#include "src/editor/editor_manager.hpp"
#include "src/events/event.hpp"
#include "src/sketch/sketch_library.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;

/// @brief Channel the Scene view sends when the sketch tool or its mode changed
///        (a shortcut key), so the panel refreshes.
constexpr bison::key_t kSketchChangedChannel{bison::hash("on_editor_sketch_changed")};

class sketch_panel : public wish::form {
 public:
  explicit sketch_panel(bison::dynamic&& base);
  ~sketch_panel() override;

  /// @brief Symbol buttons currently shown (tests).
  size_t debug_symbol_count() const { return symbol_buttons_.size(); }

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void refresh(context& gs);
  void refresh_symbols(context& gs);
  void refresh_selection(context& gs);
  wish::ui_element_ptr stamp(context& gs, const char* klass, const std::string& path);
  void clear_stamped(context& gs);

  bison::key_t window_id_{};
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> ids_;  ///< widget id -> logical name
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> symbol_buttons_; ///< widget id -> symbol id
  std::unordered_map<std::string, wish::ui_element_ptr> w_; ///< logical name -> element
  std::vector<bison::key_t> stamped_ids_;
  std::vector<std::string> stamped_paths_;
  std::vector<std::string> sketch_names_; ///< Combo index -> sketch name.
  std::vector<std::string> categories_;   ///< Combo index -> category ("" = all).
  sketch_library library_;
  std::string search_;
  std::string category_;
  bool updating_ = false; ///< Programmatic widget writes must not be handled as edits.
  subscription_id select_sub_{0};
  subscription_id scene_sub_{0};
  subscription_id sketch_sub_{0};
};

/// @brief Registers `"SketchPanel"` in the "genie" bison namespace.
void register_sketch_panel();

} // namespace bdg::genie
