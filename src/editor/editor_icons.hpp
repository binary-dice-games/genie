// MIT License © 2026 Binary Dice Games
/**
 * @file editor_icons.hpp
 * @brief genie's editor icon set, per-class icons/categories by reflection,
 *        and small class-registry lookups shared by the editor panels.
 *
 * Icons are Material Symbols PNGs (resources/embedded/icons/, see its
 * README.md), embedded in the binary and written into every session's
 * sandbox at `genie/icons/` by install_editor_icons(), so every renderer
 * resolves them like any sandbox file. wish's own built-in icons live at
 * `res/icons/`. See spec/21_editor_ux/DESIGN.md section 9.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class object;

/// @brief Class attribute naming the icon an editor shows for a class.
///
/// Attach to a class prototype:
/// `(*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("light"), 90));`
/// @p priority ranks a component's icon when it stands in for its owning
/// object's icon in the Hierarchy (highest wins); 0 means "never".
class EditorIcon : public bison::attribute {
 public:
  explicit EditorIcon(std::string path, int priority = 0) : path_(std::move(path)), priority_(priority) {}
  /// @brief Sandbox-relative icon path (e.g. `"genie/icons/light.png"`).
  const std::string& path() const {
    return path_;
  }
  /// @brief Hierarchy stand-in priority (see class comment).
  int priority() const {
    return priority_;
  }

 private:
  std::string path_;
  int priority_;
};

/**
 * Class-level attribute for a component with no mesh of its own (light, audio
 * source, trigger...): the edit-mode Viewport draws its `EditorIcon` at the
 * owning object's position, clickable to select it, so the component can be
 * found and picked. @p category names the Viewport's icon filter entry
 * ("Lights", "Audio"...); @p tint_field, when set, names a float-array field
 * (RGB or RGBA) the icon is tinted with (a light's `"color"`).
 */
class ViewportIcon : public bison::attribute {
 public:
  explicit ViewportIcon(std::string category, std::string tint_field = {}, bool drawn = true)
      : category_(std::move(category)), tint_field_(std::move(tint_field)), drawn_(drawn) {}
  const std::string& category() const { return category_; }
  const std::string& tint_field() const { return tint_field_; }
  /// @brief False for a component that is only filtered: its shape's gizmo
  ///        follows the category, but it has no icon.
  bool drawn() const { return drawn_; }

 private:
  std::string category_;
  std::string tint_field_;
  bool drawn_;
};

/// @brief Every distinct `ViewportIcon` category across the registered
///        component classes, sorted -- the entries of the Viewport's icon
///        filter menu (reflection, never a hardcoded list).
std::vector<std::string> viewport_icon_categories();

/// @brief Sandbox directory genie's icons are written to.
inline constexpr const char* kGenieIconDir = "genie";

/// @brief Path of genie icon @p stem (`"genie/icons/<stem>.png"`).
std::string genie_icon(const std::string& stem);
/// @brief Path of wish built-in icon @p stem (`"res/icons/<stem>.png"`).
std::string wish_icon(const std::string& stem);

/// @brief Writes every embedded genie icon into
///        `<resource_dir>/genie/icons/`, read-only. Never throws: a failure
///        is logged and leaves the session without that icon (wish renders
///        a missing icon as no icon).
void install_editor_icons(const std::filesystem::path& resource_dir);

/// @brief A registered class's prototype in namespace @p ns, or null.
bison::dynamic_ptr find_class_prototype(bison::key_t ns, bison::key_t klass);

/// @brief A class's `DisplayName`, else its registered key name, else `#id`.
std::string class_display_name(bison::key_t ns, bison::key_t klass);

/// @brief The `EditorIcon` path of @p klass or its nearest ancestor, or
///        @p fallback when none declares one.
std::string class_icon(bison::key_t ns, bison::key_t klass, const std::string& fallback = genie_icon("component"));

/// @brief A class's own class-level `Category`, or @p fallback.
std::string class_category(bison::key_t ns, bison::key_t klass, const std::string& fallback = "General");

/// @brief True if @p klass is @p base or (transitively) derives from it.
bool class_derives_from(bison::key_t ns, bison::key_t klass, bison::key_t base);

/// @brief The icon a Hierarchy row shows for @p obj: its own class's icon
///        when that is a subclass of `Object` with an `EditorIcon`, else the
///        icon of its highest-priority attached component, else the generic
///        object icon.
std::string object_icon(const object& obj);

/// @brief One entry of a class picker menu.
struct class_choice {
  bison::key_t klass;
  std::string label;
  std::string icon;
};

/// @brief Every class registered under @p ns deriving from @p base
///        (excluding @p base itself when @p include_base is false), grouped
///        by class `Category` (groups and entries sorted by name).
///        Classes whose class field carries `Hidden` (engine-managed, e.g.
///        `PrefabInstanceComponent`) are left out.
std::vector<std::pair<std::string, std::vector<class_choice>>> classes_by_category(
    bison::key_t ns,
    bison::key_t base,
    bool include_base);

} // namespace bdg::genie
