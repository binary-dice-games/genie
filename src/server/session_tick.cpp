// MIT License © 2026 Binary Dice Games
/**
 * @file session_tick.cpp
 * @brief update_session(): the per-frame tick of every session-scoped manager.
 */
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/animation/animation_manager.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/input/input_manager.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/perf/process_memory.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/text_layout.hpp"
#include "src/render/texture_streamer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/path_mover.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/video_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/cull_volume_fader.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/video/video_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/media_preview.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// @brief Runs `sync_changed_image_pivots()` (localized images, spec/44_game_ui
///        section 7.7, and pivots) on every loaded scene -- every frame,
///        in edit and play mode, after simulation and before any Viewport
///        culls (spec/27_sprite_sorting/DESIGN.md section 6.5).
void sync_scene_image_pivots(const context& gs) {
  if (!gs.scene_manager || !gs.asset_manager)
    return;
  size_t synced = 0;
  gs.scene_manager->for_each_scene([&](key_t, scene& sc) {
    synced += sync_changed_image_pivots(sc, *gs.asset_manager, gs.localization_manager.get());
  });
  perf::count(perf::counter_id::sprites_synced, static_cast<double>(synced));
}

/// When this renderer next looks for idle textures.
struct texture_release_clock {
  std::chrono::steady_clock::time_point next_look{};
};

/**
 * @brief Releases the textures nothing has drawn for
 *        `render.texture_idle_seconds` and no loaded scene lists (spec/66
 *        AST-2), unless `render.keep_textures` is set. Looks once a second,
 *        before anything of the frame resolves a texture.
 */
void release_idle_textures(wish::imgui_renderer& r, const context& gs) {
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu || !gs.asset_manager || !gs.scene_manager)
    return;
  std::chrono::steady_clock::time_point& next_look = gpu->state<texture_release_clock>().next_look;
  const auto now = std::chrono::steady_clock::now();
  if (now < next_look)
    return;
  next_look = now + std::chrono::seconds(1);
  if (config::get_as<bool>("render.keep_textures", false))
    return;
  GENIE_PERF_SCOPE(loading);
  const double idle = config::get_as<float>("render.texture_idle_seconds", 10.0f);
  gpu->release_idle_textures(idle, [&] {
    return collect_texture_files(*gs.scene_manager, *gs.asset_manager, gs.resource_dir);
  });
}

/// The counters owned by the managers rather than by drawing.
void publish_session_counters(const context& gs, scene* active) {
  perf::monitor& m = perf::monitor::instance();
  if (!m.enabled() || !m.in_frame())
    return;
  using perf::counter_id;
  if (gs.asset_manager)
    m.set(counter_id::assets_loading, static_cast<double>(gs.asset_manager->loading_count()));
  if (gs.coroutine_manager)
    m.set(counter_id::coroutines, static_cast<double>(gs.coroutine_manager->running_count()));
  if (gs.script_manager && gs.script_manager->runtime())
    m.set(counter_id::script_instances, static_cast<double>(gs.script_manager->runtime()->instance_count()));
  if (gs.audio_manager)
    m.set(counter_id::sounds_playing, static_cast<double>(gs.audio_manager->debug_live_source_count()));
  if (gs.video_manager)
    m.set(counter_id::videos_playing, static_cast<double>(gs.video_manager->debug_live_track_count()));
  if (gs.particle_manager)
    m.set(counter_id::particles_live, static_cast<double>(gs.particle_manager->live_particle_total()));
  if (gs.network_manager && gs.network_manager->active()) {
    m.set(counter_id::net_corrections_per_s, gs.network_manager->corrections_per_s());
    m.set(counter_id::net_input_buffer, static_cast<double>(gs.network_manager->buffered_commands()));
  }
  if (active && gs.physics_manager) {
    m.set(counter_id::physics_bodies, static_cast<double>(gs.physics_manager->debug_live_body_count(*active)));
    m.set(counter_id::physics_triggers, static_cast<double>(gs.physics_manager->debug_live_trigger_count(*active)));
    m.set(counter_id::physics_contacts, static_cast<double>(gs.physics_manager->live_contact_count(*active)));
    m.set(counter_id::physics_substeps, gs.physics_manager->last_step_count(*active));
  }
  if (gs.nav_manager)
    m.set(counter_id::nav_tasks_pending, static_cast<double>(gs.nav_manager->debug_pending_paths()));
  if (active) {
    double emitters = 0;
    active->for_each_component<particle_emitter_component>(
        "ParticleEmitterComponent"_key, [&](layer&, object&, particle_emitter_component&) { ++emitters; });
    m.set(counter_id::emitters, emitters);
  }
  m.set(counter_id::process_memory_bytes, static_cast<double>(perf::process_memory_bytes()));
}

/// @brief Effects that are over and asked for it leave with this frame's
///        deferred destroys (spec/73_particle_shapes section 6). What another
///        machine owns is its to remove.
void remove_finished_effects(const context& gs, const scene* active) {
  script_runtime* runtime = gs.script_manager->runtime();
  if (!gs.particle_manager || !runtime)
    return;
  for (const key_t id : gs.particle_manager->take_finished()) {
    const object* obj = active ? active->find_object(id) : nullptr;
    if (obj && !(gs.network_manager && gs.network_manager->is_remote(*obj)))
      runtime->destroy_later(id.id);
  }
}

#ifndef GENIE_PLAYER_ONLY
/// @brief Runs the effects of the selected objects in edit mode
///        (spec/73_particle_shapes section 5); nothing of the scene changes.
void preview_selected_particles(context& gs, scene* active) {
  if (!gs.particle_manager || !active || gs.simulation_now() != context::simulation_state::stopped)
    return;
  GENIE_PERF_SCOPE(particles);
  const editor_manager* em = gs.editor_manager.get();
  std::vector<key_t> ids;
  if (em && em->particle_preview())
    for (const object_ref& ref : em->selected_objects())
      ids.push_back(ref.object_id);
  const bool paused = em && em->particle_preview_paused();
  const float dt = paused || !ImGui::GetCurrentContext() ? 0.0f : ImGui::GetIO().DeltaTime;
  // A running effect is drawn again every frame, as the game is.
  if (gs.particle_manager->preview(*active, ids, dt) && !paused)
    gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
}
#endif // GENIE_PLAYER_ONLY

void update_session(wish::imgui_renderer& r, const wish::context& s) {
  const auto& gs = static_cast<const context&>(s);
  auto& mgs = const_cast<context&>(gs); // only the atomics below are written

  // Editor play mode (spec/21_editor_ux/DESIGN.md section 11): while
  // paused or stopped nothing below advances except audio; Step runs one
  // ~1/60 s frame. A state change restarts the managers' frame clocks so
  // the time spent paused is never simulated in one jump.
  release_idle_textures(r, gs);
  constexpr float kStepSeconds = 1.0f / 60.0f;
  float preroll = -1.0f; // < 0: no clock reset this frame
#ifndef GENIE_PLAYER_ONLY
  // Hierarchy clicks select on release, unless they became a drag.
  if (gs.editor_manager && ImGui::GetCurrentContext())
    gs.editor_manager->update_pointer(
        ImGui::IsMouseDown(ImGuiMouseButton_Left), ImGui::GetDragDropPayload() != nullptr);
  // Editing: whatever play mode switched to, the edited scene is the active
  // one again.
  if (gs.simulation_now() == context::simulation_state::stopped && gs.scene_manager && gs.editor_manager &&
      gs.editor_manager->ui_attached()) {
    if (gs.scene_loader)
      gs.scene_loader->cancel_all(); // Stop also abandons what play started
    if (gs.save_manager) {
      gs.save_manager->cancel_all();
      gs.save_manager->flush_writes(); // short; never leave a half-written slot
    }
    const key_t edited = gs.editor_manager->active_scene();
    if (edited.id != 0U && gs.scene_manager->find(edited) && gs.scene_manager->active() != edited)
      gs.scene_manager->set_active(edited);
  }
#endif // GENIE_PLAYER_ONLY
  // Asynchronous loads, in every simulation state: a finished one may ask
  // for a switch, applied just below (spec/35_async_loading section 5).
  if (gs.scene_loader) {
    // Read once per configuration (spec/66 CPU-7).
    static uint64_t budget_revision = 0;
    static float budget = 4.0f;
    if (budget_revision != genie::config::revision()) {
      budget_revision = genie::config::revision();
      budget = genie::config::get_as<float>("loading.budget_ms", 4.0f);
    }
    GENIE_PERF_SCOPE(loading);
    auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
    bool busy = gs.scene_loader->pump(gpu, budget);
    if (gpu && gs.asset_manager)
      busy = gpu->state<texture_streamer>().pump(*gpu, gs.asset_manager->pool(), budget) || busy;
    if (busy)
      gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  }
  // Saves capture and loads start here, at the frame boundary; restores
  // commit in the loader's pump above (spec/43_persistence section 4.1).
  if (gs.save_manager) {
    GENIE_PERF_SCOPE(loading);
    if (gs.save_manager->pump(gs.simulation_now() == context::simulation_state::running))
      gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  }
  // String tables in a package mounted after startup (spec/44_game_ui
  // section 7.3).
  if (gs.localization_manager)
    gs.localization_manager->poll();
#ifndef GENIE_PLAYER_ONLY
  mgs.reload_built_assets();
#endif // GENIE_PLAYER_ONLY
  // Settings changed since the last frame reach the engine here, on the
  // frame thread (spec/44_game_ui section 8.2).
  if (gs.settings_store)
    gs.settings_store->apply_pending();
  // Only the active scene is simulated (spec/35_async_loading section 4).
  const scene_ptr previous = gs.ticked_scene;
  const bool had_scene = gs.has_ticked_scene;
  auto* scene_gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  scene_ptr active = mgs.begin_scene_frame(scene_gpu);
  // A scene change, Play and Stop start the performance history over
  // (spec/38_performance_panel section 6).
  const bool stopped_now = gs.simulation_now() == context::simulation_state::stopped;
  if ((had_scene && previous != gs.ticked_scene) || (mgs.perf_was_stopped && *mgs.perf_was_stopped != stopped_now))
    perf::monitor::instance().clear();
#ifndef GENIE_PLAYER_ONLY
  // Play starts and Stop discards a fresh global tree, so a play session
  // never leaks game progress into the next or into the edited project
  // (spec/43_persistence section 8).
  if (gs.save_manager && gs.editor_manager && gs.editor_manager->ui_attached() && mgs.perf_was_stopped &&
      *mgs.perf_was_stopped != stopped_now)
    gs.save_manager->reset_globals_now();
  // Likewise what was seen (spec/52_visibility).
  if (gs.vision_manager && mgs.perf_was_stopped && *mgs.perf_was_stopped != stopped_now)
    gs.vision_manager->reset();
#endif // GENIE_PLAYER_ONLY
  mgs.perf_was_stopped = stopped_now;
  if (mgs.simulation_clock_reset.exchange(false, std::memory_order_acq_rel))
    preroll = 0.0f;
  bool simulate = gs.simulation_now() == context::simulation_state::running;
  // The scene's assets are still loading: it starts once they are there
  // (spec/35_async_loading section 5). No manager runs, so its first frame
  // finds them all; the clocks restart so the wait is not simulated.
  const auto wait_for_scene = [&] {
    if (gs.network_manager)
      gs.network_manager->keep_alive();
    mgs.simulation_clock_reset.store(true, std::memory_order_release);
    gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
    perf::monitor::instance().set_running(false);
    publish_session_counters(gs, gs.ticked_scene.get());
  };
  if (gs.scene_waiting) {
    wait_for_scene();
    return;
  }
  // A running simulation (play mode, the GameShell) must redraw continuously,
  // not only on input: keep the session dirty so the render loop schedules
  // the next frame (at the server's max fps, config "render.fps"). 2, not 1:
  // the render loop decrements the counter right after this runs, so 1 would
  // reach 0 and no further frame would be scheduled.
  if (simulate)
    gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  if (!simulate && mgs.pending_steps.load(std::memory_order_acquire) > 0) {
    mgs.pending_steps.fetch_sub(1, std::memory_order_acq_rel);
    simulate = true;
    preroll = kStepSeconds;
  }
  perf::monitor::instance().set_running(simulate);
  // Restart the frame clocks of the managers that tick after scripts (and,
  // with include_scripts, the script manager's): their next dt is preroll.
  auto reset_clocks = [&](float seconds, bool include_scripts) {
    if (gs.physics_manager)
      gs.physics_manager->reset_clock(seconds);
    if (gs.animation_manager)
      gs.animation_manager->reset_clock(seconds);
    if (gs.property_animation_manager)
      gs.property_animation_manager->reset_clock(seconds);
    if (gs.path_mover)
      gs.path_mover->reset_clock(seconds);
    if (gs.particle_manager)
      gs.particle_manager->reset_clock(seconds);
    if (gs.coroutine_manager)
      gs.coroutine_manager->reset_clock(seconds);
    if (gs.vision_manager)
      gs.vision_manager->reset_clock(seconds);
    if (gs.cull_volume_fader)
      gs.cull_volume_fader->reset_clock(seconds);
    if (gs.network_manager)
      gs.network_manager->reset_sim_clock(seconds);
    if (gs.script_manager && include_scripts)
      gs.script_manager->reset_clock(seconds);
    if (mgs.extensions)
      mgs.extensions->reset_clock(seconds);
  };
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  // Time spent paused in the script debugger is not simulated
  // (spec/58_script_debugger/DESIGN.md section 4.2): a pause during the last
  // frame's late tick or coroutines restarts every clock with a zero step.
  if (preroll < 0.0f && gs.script_manager && gs.script_manager->take_debugger_pause())
    preroll = 0.0f;
#endif
  if (preroll >= 0.0f)
    reset_clocks(preroll, /*include_scripts=*/true);
  if (!simulate) {
    // Predicted simulations do not catch up on time spent paused.
    if (gs.network_manager)
      gs.network_manager->reset_sim_clock();
    // Stop ends the extensions' scene; Pause does not (spec/41 section 5.1).
    if (mgs.extensions && gs.simulation_now() == context::simulation_state::stopped)
      mgs.extensions->stop_scene(mgs);
    // A network session exists only while the simulation runs
    // (spec/39_networking/DESIGN.md section 10.5).
    if (gs.network_manager && gs.simulation_now() == context::simulation_state::stopped &&
        gs.network_manager->active())
      gs.network_manager->disconnect("play mode stopped");
    if (gs.cursor_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.cursor_manager->reset();
    // Edit mode (spec/23_scripting/DESIGN.md section 8.1): scripts only run
    // in play mode; returning to edit mode destroys their instances
    // (on_disable/on_destroy), as Unity does on exiting play mode.
    if (gs.script_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.script_manager->clear();
#ifndef GENIE_PLAYER_ONLY
    // Leaving play mode forgets playback; the scene snapshot restores values.
    if (gs.animation_session)
      gs.animation_session->refresh(const_cast<context&>(gs));
#endif // GENIE_PLAYER_ONLY
    if (gs.property_animation_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.property_animation_manager->release_scene_state();
    // Edit mode draws everything: tracked objects are not evaluated.
    if (active && gs.vision_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.vision_manager->reset_targets(*active);
    // Play starts with every cull volume settled.
    if (active && gs.cull_volume_fader && gs.simulation_now() == context::simulation_state::stopped)
      gs.cull_volume_fader->reset(*active);
    if (active && gs.audio_manager) {
      GENIE_PERF_SCOPE(audio);
      gs.audio_manager->tick(*active);
    }
    // Animated spritees only draw once the animation manager has picked a frame:
    // a zero-time step shows each one's current frame without advancing it.
    if (active && gs.animation_manager) {
      GENIE_PERF_SCOPE(sprite_animation);
      gs.animation_manager->debug_step(*active, 0.0f);
    }
    sync_scene_image_pivots(gs);
#ifndef GENIE_PLAYER_ONLY
    preview_selected_particles(mgs, active.get());
    if (gs.thumbnails) {
      GENIE_PERF_SCOPE(thumbnails);
      gs.thumbnails->pump(r, mgs); // the editor is in edit mode while browsing assets
    }
    if (gs.asset_preview)
      gs.asset_preview->collect(r);
    if (gs.media_preview)
      gs.media_preview->collect(r, mgs);
#endif // GENIE_PLAYER_ONLY
    publish_session_counters(gs, active.get());
    return;
  }

  // Input (spec/12_input/DESIGN.md): session-global (no scene&), ticked before
  // physics so a script reacting to input this frame (e.g.
  // set_linear_velocity() from an "on_player_jump" handler) still lands
  // before physics steps this same frame. Ticked exactly once per frame
  // here, unlike every scene-scoped manager below -- there is only ever one
  // input_manager per session, not one per scene.
  if (gs.input_manager) {
    GENIE_PERF_SCOPE(input);
    gs.input_manager->tick();
  }

  // Network receive (spec/39_networking/DESIGN.md section 13.1): after
  // input, before scripts, so scripts see this frame's remote state.
  if (gs.network_manager && gs.network_manager->active()) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->receive();
    gs.network_manager->update_display();
    // The host moved us to another scene, perhaps under the same name: end the
    // old one now, before its scripts are matched with the new objects.
    if (gs.scene_manager && gs.scene_manager->active_scene() != active)
      active = mgs.begin_scene_frame(scene_gpu);
    if (gs.scene_waiting) {
      wait_for_scene();
      return;
    }
  }
  // Predicted simulations (spec/46_network_prediction) run here at a fixed
  // rate, offline too.
  if (gs.network_manager) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->simulate();
  }

  // Extensions (spec/41_project_extensions): after input and network receive,
  // before scripts and physics, so what they set is simulated this frame.
  if (mgs.extensions)
    mgs.extensions->tick(mgs, active);

  // Coroutines (spec/15_coroutines/DESIGN.md): ticked after input so a
  // coroutine reacting to this frame's resolved input
  // (input_manager::action_pressed()) sees current state, and before physics so
  // anything a coroutine sets this frame (e.g. a position via
  // pose_component::set_position()) is already in place for this same frame's
  // physics step -- same rationale as input_manager's own placement.
  // Scripts (spec/23_scripting/DESIGN.md section 8.2): after input so
  // on_tick sees this frame's actions, before coroutines (which also resume
  // script generators) and physics so whatever a script sets is simulated
  // this frame.
  if (gs.script_manager) {
    GENIE_PERF_SCOPE(scripts);
    gs.script_manager->tick();
#if GENIE_ENABLE_SCRIPT_DEBUGGER
    // Paused at a breakpoint inside on_tick: the managers below simulate a
    // normal step, not the paused time (spec/58_script_debugger 4.2).
    if (gs.script_manager->take_debugger_pause())
      reset_clocks(gs.script_manager->last_unscaled_dt(), /*include_scripts=*/false);
#endif
  }

  if (gs.coroutine_manager) {
    GENIE_PERF_SCOPE(coroutines);
    gs.coroutine_manager->tick();
  }

  // UI bindings (spec/44_game_ui section 8.2): after scripts, so a value a
  // script set this frame shows this frame.
  if (gs.ui_manager && active)
    gs.ui_manager->update_bindings(*active, ImGui::GetCurrentContext() ? ImGui::GetIO().DeltaTime : 0.0f);

  if (!gs.scene_manager)
    return;

  auto* video_gpu = dynamic_cast<deferred_capable_renderer*>(&r);

  // The active scene is ticked exactly once per frame here, regardless of
  // how many (if any) Viewport widgets currently display it -- render_viewport()
  // /render_viewport_deferred() (below) only draw
  // whatever state the scene is already in; they never advance simulation
  // themselves. A scene with zero Viewports is still simulated (unlike the
  // old per-Viewport-tick design), consistent with an ordinary game loop
  // decoupling simulation from rendering.
  if (active) {
    scene& sc = *active;
    // Path followers (spec/74_shapes section 3.4): after scripts, before what
    // shows or collides with them.
    if (gs.path_mover) {
      GENIE_PERF_SCOPE(property_animation);
      gs.path_mover->tick(sc);
    }

    // Property animation (spec/37_animation_system section 6): after scripts
    // and coroutines so a play() this frame shows this frame, before the
    // sprite animation (which it may switch), particles and physics.
    if (gs.property_animation_manager) {
      GENIE_PERF_SCOPE(property_animation);
      gs.property_animation_manager->tick(sc);
    }

    // Animation (spec/14_animation/DESIGN.md's "`animation_manager`" section):
    // ticked before physics/audio below -- an animated sprite's current
    // frame must already be current by the time render_viewport_deferred()
    // draws it later this frame.
    if (gs.animation_manager) {
      GENIE_PERF_SCOPE(sprite_animation);
      gs.animation_manager->tick(sc);
    }

    // Particles (spec/19_particles/DESIGN.md): same reasoning as animation
    // above.
    if (gs.particle_manager) {
      GENIE_PERF_SCOPE(particles);
      gs.particle_manager->tick(sc);
    }

    // Video (spec/16_video/DESIGN.md's "`video_asset` + `video_component`"
    // section): same reasoning as animation above. video only produces a
    // texture on a deferred_capable_renderer backend (sdl3_gpu/sdl3_gl) --
    // see resolve_video_image()'s doc comment -- so a null video_gpu here just
    // means take_orphaned_gpu_textures() below has nothing to hand off to;
    // tick() itself still runs regardless.
    if (gs.video_manager) {
      GENIE_PERF_SCOPE(video);
      gs.video_manager->tick(sc);
      if (video_gpu) {
        for (void* handle : gs.video_manager->take_orphaned_gpu_textures())
          video_gpu->destroy_dynamic_texture(handle);
      }
    }

    // Physics (spec/11_physics/DESIGN.md's "`physics_manager`" section):
    // stepped before audio so a body that moved this frame is already at its
    // post-step position by the time audio reads world_transform() for
    // spatialization.
    if (gs.physics_manager) {
      GENIE_PERF_SCOPE(physics);
      gs.physics_manager->tick(sc);
    }

    // Nav mesh dynamic obstacles (spec/17_navigation/DESIGN.md): ticked right
    // after physics so a physics-driven door/enemy has already moved this frame
    // before nav_manager evaluates which cells it currently blocks. Only syncs
    // the dynamic-obstacle overlay onto whatever grid bake() last produced --
    // never bakes/rebakes on its own.
    if (gs.nav_manager) {
      GENIE_PERF_SCOPE(navigation);
      gs.nav_manager->tick(sc);
    }

    // Audio (spec/10_audio/DESIGN.md's "`audio_manager`" section).
    if (gs.audio_manager) {
      GENIE_PERF_SCOPE(audio);
      gs.audio_manager->tick(sc);
    }

    // Sight (spec/52_visibility/DESIGN.md section 3.2): after everything that
    // moves objects, so late scripts read this frame's state.
    if (gs.vision_manager)
      gs.vision_manager->tick(sc);
  }

  // Scripts' late phase: on_late_tick, genie.send messages, script-published
  // channels, deferred destroy/load (spec/23_scripting/DESIGN.md section 8.2).
  if (gs.script_manager) {
    GENIE_PERF_SCOPE(scripts);
    remove_finished_effects(gs, active.get());
    gs.script_manager->late_tick();
  }

  // Cull volumes (spec/67_cull_volumes section 4): after every script phase,
  // so a volume switched this frame starts to fade this frame.
  if (active && gs.cull_volume_fader)
    gs.cull_volume_fader->tick(*active);

  // Network send: last, so everything this frame changed goes out now
  // (spec/39_networking/DESIGN.md section 13.1).
  if (gs.network_manager && gs.network_manager->active()) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->send();
  }

  sync_scene_image_pivots(gs);

#ifndef GENIE_PLAYER_ONLY
  // Asset-panel thumbnails: one offscreen render step per frame, after every
  // manager has ticked (spec/13_asset_toolchains/DESIGN.md "Thumbnails").
  if (gs.thumbnails) {
    GENIE_PERF_SCOPE(thumbnails);
    gs.thumbnails->pump(r, mgs);
  }
  if (gs.asset_preview)
    gs.asset_preview->collect(r);
  if (gs.media_preview)
    gs.media_preview->collect(r, mgs);
#endif // GENIE_PLAYER_ONLY
  publish_session_counters(gs, active.get());
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
