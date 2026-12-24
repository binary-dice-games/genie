// MIT License © 2026 Binary Dice Games
/**
 * @file world_commands.hpp
 * @brief Editing worlds: the undoable edit of a `.world` asset, the layout
 *        operations the World panel is made of, and finding the world of a
 *        scene (docs/worlds.md).
 */
#pragma once

#include "src/baked/world_definition.hpp"
#include "src/editor/editor_command.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class world_asset;
struct scene_preview_info;

/**
 * @brief Replaces a world's content, then rewrites its `.world` source and
 *        rebakes it; undo writes the previous content back. Without a source
 *        directory the baked `.world` is written directly.
 *
 * It is saved at once and changes no scene, so it does not make the edited
 * scene count as unsaved.
 */
class edit_world_command : public editor_command {
 public:
  /**
   * @param path    Resource path of the `.world`.
   * @param before  Content `undo()` restores.
   * @param after   Content `redo()` applies.
   * @param label   History label.
   */
  edit_world_command(std::string path, world_definition before, world_definition after, std::string label);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return label_text_; }
  history_kind kind() const override { return history_kind::property; }
  bool edits_scene() const override { return false; }
  /// @brief Absorbs a later edit of the same world (one gesture, one step).
  bool try_merge(editor_command& next) override;

 private:
  void apply(context& ctx, const world_definition& data);

  std::string path_;
  world_definition before_;
  world_definition after_;
  std::string label_text_;
};

/// @brief Write @p data as the world asset @p path the way it is built:
///        source, `.meta` (if new), then the "world" toolchain. Logs errors.
/// @return Whether the baked file was written.
bool save_world(context& ctx, const std::string& path, const world_definition& data);

/// @brief Whether a world, or another asset's `.meta`, is already at the
///        resource path @p path.
bool world_path_taken(const context& ctx, const std::string& path);

/// @brief Create the world @p data and load it.
/// @param path  Its resource path, which must be free; empty:
///              `worlds/new_world.world` (numbered when taken).
/// @return Its resource path, or "" if it could not be written (logged).
std::string create_world(context& ctx, std::string path = {}, const world_definition& data = {});

// ── Finding worlds ───────────────────────────────────────────────────────────

/// @brief Resource paths of the files ending in @p extension under
///        @p resource_dir, sorted, without the engine's own.
std::vector<std::string> list_resource_files(const std::filesystem::path& resource_dir, const std::string& extension);

/// @brief The loaded world asset at @p path, loading it if needed; null if
///        @p path is empty or unreadable.
std::shared_ptr<world_asset> load_world(context& ctx, const std::string& path);

/**
 * @brief Make the editor's world one that @p scene_path is in: the current
 *        one if it is, else the first `.world` that lists it. If none does the
 *        current world is kept, or the first one there is.
 */
void follow_world(context& ctx, const std::string& scene_path);

// ── Layout ───────────────────────────────────────────────────────────────────

/// @brief The edges of a rectangle a resize drags, combined with `|`.
enum world_edge : int {
  world_edge_left = 1,
  world_edge_top = 2,
  world_edge_right = 4,
  world_edge_bottom = 8,
};

/// @brief @p v rounded to a multiple of @p grid; unchanged for a grid of 0.
vec2 snap_to_grid(vec2 v, float grid);

/// @brief The rectangle spanned by corners @p a and @p b as a new entry, at
///        least one grid step (and `kMinWorldSceneSize`) a side.
world_scene world_scene_between(vec2 a, vec2 b, float grid);

/// @brief Drag the @p edges (`world_edge`) of @p s to the map point @p to.
///        The scene's content stays where it is on the map: `origin` follows
///        the left and top edges.
void resize_world_scene(world_scene& s, int edges, vec2 to);

/// @brief Make @p s's bounds those of @p content (in the scene's own
///        coordinates), grown outwards to the grid. The content stays where it
///        is on the map.
void fit_world_scene(world_scene& s, const rect& content, float grid);

/// @brief Line the scene's @p content (its own coordinates) up with the
///        top-left corner of @p s, whose rectangle does not change.
void align_world_scene(world_scene& s, const rect& content, float grid);

/// @brief Place entry @p s, just added to @p world, by its content: size it
///        with @p fit (its position stays), else line it up. The first scene
///        decides the world's plane; content on another plane is ignored.
void apply_scene_content(world_definition& world, world_scene& s, const scene_preview_info& content, bool fit);

/// @brief Show @p scene in the entry @p index. A scene has one place, so
///        another entry that showed it becomes unassigned.
void assign_world_scene(world_definition& world, size_t index, const std::string& scene);

/// @brief A place for a new rectangle: right of every scene, level
///        with the top one.
vec2 free_world_position(const world_definition& world);

} // namespace bdg::genie
