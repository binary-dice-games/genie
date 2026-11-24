// MIT License © 2026 Binary Dice Games
/**
 * @file genie_context.hpp
 * @brief genie::context -- per-session state for a genie session, built on
 *        wish::context.
 */
#pragma once

#include "src/animation/animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/server/scene_manager.hpp"

#ifdef GENIE_VIDEO_ENABLED
#include "src/video/video_manager.hpp"
#endif

#include <context/context.hpp>

namespace bdg::genie {

/**
 * @brief Holds genie's session-scoped singleton services, on top of
 * everything `wish::context` already provides.
 *
 * Constructed by `genie::server::on_create_context()` (or
 * `genie::standalone::on_create_context()` for the embedded C ABI); its
 * managers are attached by `attach_managers()`, called from the owner's
 * `on_session_created()` once the session exists (DESIGN.md §2). A `Viewport`
 * is an ordinary `wish::ui_element` living in
 * `wish::context::ui_objects`/`top_level_objects` like any other widget -- it
 * does not need its own registry entry here. It just holds a
 * `"scene"` field naming which scene (looked up via `scene_manager`) to
 * render.
 */
class context : public wish::context {
 public:
  using wish::context::context;

  /**
   * @brief Create and attach every session-scoped manager below.
   *
   * Called once per session by `genie::server::on_session_created()` /
   * `genie::standalone::on_session_created()`, so both entry points wire the
   * same managers in the same order.
   * @param sync_ctx  This session's synchronized wrapper; `asset_manager`
   *                  locks it from its background decode threads.
   */
  void attach_managers(const wish::sync_context_ptr& sync_ctx);

  /**
   * @brief Return the manager registered under @p klass (e.g.
   *        `"__GenieSceneManager"_key`), or `nullptr` for any other class.
   *
   * Used by `on_create_object()` overrides so that instantiating a manager
   * class over RMI yields the session's one existing instance instead of a
   * new, unattached object -- the same special-casing wish applies to
   * `file_service`/`style_service`.
   */
  bison::dynamic_ptr find_manager(bison::key_t klass) const;

  /// Session-scoped singleton, mirrors `file_service`/`style_service`.
  /// Centralizes all handling of scenes -- loading, unloading, lookup by
  /// name -- so scenes are not stored directly on the context. Multiple
  /// scenes may be loaded at once (e.g. a menu scene and a gameplay scene);
  /// they are isolated from each other and looked up by name, not nested
  /// inside one another.
  scene_manager_ptr scene_manager;

  /// Session-scoped singleton, mirrors `file_service`/`style_service`.
  asset_manager_ptr asset_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`.
  /// Pub/sub notification hub decoupling publishers from subscribers --
  /// see DESIGN.md §11.
  event_manager_ptr event_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`. Undo/redo command queue and transient selection
  /// state for the editor -- see src/editor/DESIGN.md.
  editor_manager_ptr editor_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`. Owns the session's miniaudio engine
  /// and drives all audio playback -- see DESIGN.md §13.
  audio_manager_ptr audio_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`. Steps every scene's
  /// Box2D world and syncs `rigidbody_component` bodies with their owning
  /// objects' `pose_component` -- see DESIGN.md §14.
  physics_manager_ptr physics_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`.
  /// Bakes and queries a navigation grid per scene from Static
  /// RigidbodyComponent/NavTerrainComponent geometry, keeping it in sync
  /// with NavBlockingComponent dynamic obstacles every tick -- see
  /// top-level DESIGN.md's navigation section.
  nav_manager_ptr nav_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`. Resolves device input into named actions, fanned out
  /// through `event_manager` -- see DESIGN.md §15.
  input_manager_ptr input_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`. Advances every `animated_mesh_component`'s
  /// playback state -- see DESIGN.md §19.
  animation_manager_ptr animation_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Spawns and
  /// simulates every `particle_emitter_component`'s live particle pool --
  /// see `src/particle/DESIGN.md`.
  particle_manager_ptr particle_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Decodes every
  /// `video_component`'s video file and plays its audio track through
  /// `audio_manager` -- see DESIGN.md §21. Only present when
  /// `GENIE_ENABLE_VIDEO`'s FFmpeg prerequisite is available
  /// (docs/building.md); null otherwise.
#ifdef GENIE_VIDEO_ENABLED
  video_manager_ptr video_manager;
#endif

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Resumes every
  /// running `genie::coroutine` -- see DESIGN.md §20.
  coroutine_manager_ptr coroutine_manager;
};

} // namespace bdg::genie
