// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_mode.hpp
 * @brief Prefab edit mode: edit a `.prefab`'s content in an isolated scene
 *        (spec/24_prefabs/DESIGN.md section 7.3).
 *
 * Opening loads the expanded prefab into a scene named `"Prefab: <path>"`
 * with one layer and makes it the editor's active scene (the EditorShell
 * follows it). The scene remembers its prefab path and the scene to return
 * to. Saving writes the root back to the file and syncs every loaded
 * instance; closing unloads the scene and returns. Undo history is cleared
 * on open and close, like a scene load.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <optional>
#include <string>

namespace bdg::genie {

class context;
class scene;

/// @brief The scene name prefab edit mode uses for @p path.
bison::key_t prefab_scene_name(const std::string& path);

/// @brief The prefab path @p sc edits, or nullopt if it is a normal scene.
std::optional<std::string> prefab_scene_path(const scene& sc);

/**
 * @brief Gives @p sc, made to show a prefab alone, the *Physics Plane* and
 *        *Cell Size* of the active scene (while a prefab is edited, of that
 *        prefab's scene): a prefab does not say which view it is made for.
 *        Without an active scene the defaults stay.
 */
void adopt_view_settings(const context& gs, scene& sc);

/**
 * @brief Open @p path in prefab edit mode (or switch to it if already open).
 * @return The prefab scene's name.
 * @throws std::runtime_error if the prefab cannot be expanded or the editor
 *         is in play mode.
 */
bison::key_t open_prefab_scene(context& gs, const std::string& path);

/**
 * @brief Save prefab scene @p scene_name back to its file and sync every
 *        loaded instance. New objects get prefab node ids.
 * @throws std::runtime_error if it is not a prefab scene, the editor is in
 *         play mode, the result would nest cyclically, or the write fails.
 */
void save_prefab_scene(context& gs, bison::key_t scene_name);

/// @brief Unload prefab scene @p scene_name (unsaved edits are dropped) and
///        return to the scene it was opened from.
void close_prefab_scene(context& gs, bison::key_t scene_name);

} // namespace bdg::genie
