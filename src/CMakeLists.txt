# genie_engine — genie's 2D game engine layer, built on wish_server.
#
# A genie application is split like any other wish application: genie_server
# (wish::server + genie::context, owning the renderer and the engine state)
# and genie_client (wish::client, the application logic), connected over a
# bison transport -- the genie app uses memory_transport. genie_core holds
# nearly all of the engine sources and needs wish_server for the UI element
# classes it registers alongside its own.

add_library(genie_math INTERFACE
  math/vec2.hpp
  math/color.hpp
  math/transform2d.hpp
  math/rect.hpp
  math/random.hpp
  math/curve.hpp
)
target_include_directories(genie_math INTERFACE ${CMAKE_SOURCE_DIR})

# Shapes and polygons (spec/74_shapes): pure C++ like genie_math, but compiled.
add_library(genie_shape STATIC
  math/polygon.hpp
  math/polygon.cpp
  math/shape2d.hpp
  math/shape2d.cpp
)
target_include_directories(genie_shape PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_shape PUBLIC genie_math)

# genie_math itself stays free of any wish/bison dependency (see
# tests/CMakeLists.txt's comment on why its tests are wired in directly).
# field_array_view.hpp/field_vector_view.hpp bridge genie_math's types to
# bison::dynamic fields, so they need bison and live in their own small
# interface target instead.
add_library(genie_math_dynamic INTERFACE
  math/field_array_view.hpp
  math/field_vector_view.hpp
)
target_include_directories(genie_math_dynamic INTERFACE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_math_dynamic INTERFACE genie_math bison)

# Generic AABB-keyed spatial index (src/spatial/quad_tree.hpp,
# spec/07_rendering/DESIGN.md's "Quad-tree culling" section) -- header-only and
# bison-free like genie_math itself, but kept as its own target since it isn't a
# math primitive.
add_library(genie_spatial INTERFACE
  spatial/quad_tree.hpp
)
target_include_directories(genie_spatial INTERFACE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_spatial INTERFACE genie_math)

# Sparse cost-weighted grid + A* pathfinder backing genie's navigation mesh
# (src/navigation/nav_grid.hpp, spec/17_navigation/DESIGN.md) --
# header-only and bison-free like genie_math/genie_spatial, so it is
# unit-testable without pulling in the scene graph. nav_manager.hpp/.cpp
# (the bison-facing integration layer that rasterizes rigidbody_component/
# nav_terrain_component/nav_blocking_component into a nav_grid) is NOT part
# of this target -- it lives directly in genie_core below, alongside
# physics_manager and the other session-scoped managers.
add_library(genie_navigation INTERFACE
  navigation/nav_grid.hpp
  navigation/nav_hierarchy.hpp
)
target_include_directories(genie_navigation INTERFACE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_navigation INTERFACE genie_math)

# Sketch layer geometry (spec/32_sketch_layer/DESIGN.md): cell masks, spatial
# queries, palette. Pure C++ like genie_math/genie_navigation (no wish/bison), so
# it is unit-testable on its own; the bison-facing SketchElement/SketchLayer
# classes live in genie_core and convert to these types.
add_library(genie_sketch STATIC
  sketch/sketch_cells.hpp
  sketch/sketch_cells.cpp
  sketch/sketch_geometry.hpp
  sketch/sketch_geometry.cpp
  sketch/sketch_palette.hpp
  sketch/sketch_palette.cpp
  sketch/sketch_rough.hpp
  sketch/sketch_rough.cpp
  sketch/sketch_primitives.hpp
  sketch/sketch_primitives.cpp
  sketch/svg_shapes.hpp
  sketch/svg_shapes.cpp
  sketch/sketch_symbols.hpp
  sketch/sketch_symbols.cpp
  sketch/sketch_library.hpp
  sketch/sketch_library.cpp
  sketch/sketch_raster.hpp
  sketch/sketch_raster.cpp
)
target_include_directories(genie_sketch PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_sketch PUBLIC genie_math genie_shape)
if(NOT GENIE_RELOCATABLE) # a release sets it beside the executable (app/install_layout.hpp)
  target_compile_definitions(genie_sketch PRIVATE GENIE_SKETCH_DEFAULT_DIR="${CMAKE_SOURCE_DIR}/resources/sketch")
endif()
# nanosvg (zlib licence, single header) is vendored for SVG symbols (DESIGN 5.3).
target_include_directories(genie_sketch PRIVATE ${CMAKE_SOURCE_DIR}/extern/nanosvg ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)

# Agent metadata (spec/31_agent_metadata): tags, asset `.info` sidecars. Pure
# C++ (nlohmann only) so it is unit-testable on its own.
add_library(genie_metadata STATIC
  metadata/tags.hpp
  metadata/tags.cpp
  metadata/asset_info.hpp
  metadata/asset_info.cpp
  metadata/info_paths.hpp
  metadata/info_paths.cpp
)
target_include_directories(genie_metadata PUBLIC ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)

# A project's source folders: its assets_dir plus genie.project's "folders"
# (spec/26_genie_app_and_demos section 3.1). nlohmann only, so the engine, the
# toolchains and genie_metadata share it.
add_library(genie_source_tree STATIC
  source_tree/source_tree.hpp
  source_tree/source_tree.cpp
)
target_include_directories(genie_source_tree PUBLIC ${CMAKE_SOURCE_DIR})
target_include_directories(genie_source_tree PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)
target_link_libraries(genie_metadata PUBLIC genie_source_tree)

# Sandboxed script VM (spec/23_scripting/DESIGN.md): script_vm is its own
# small library so the asset toolchain (no genie_core) can syntax-check
# script assets with the same sandboxed VM.
add_library(genie_script_vm STATIC
  scripting/script_vm.hpp
  scripting/script_vm.cpp
)
target_include_directories(genie_script_vm PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_script_vm PUBLIC genie_pocketpy)

# Script debugger engine (spec/58_script_debugger/DESIGN.md section 3.3):
# breakpoints, stepping and inspection over one script_vm, speaking DAP
# messages as JSON. No engine dependency, so its tests need no genie_core.
if(GENIE_ENABLE_SCRIPT_DEBUGGER)
  add_library(genie_script_debugger STATIC
    scripting/script_debugger.hpp
    scripting/script_debugger.cpp
    script_debug/dap_transport.hpp
    script_debug/dap_transport.cpp
    script_debug/script_paths.hpp
    script_debug/script_paths.cpp
  )
  target_include_directories(genie_script_debugger PUBLIC
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)
  target_link_libraries(genie_script_debugger PUBLIC genie_script_vm genie_source_tree)
  if(WIN32)
    target_link_libraries(genie_script_debugger PUBLIC ws2_32)
  endif()
  find_package(Threads REQUIRED)
  target_link_libraries(genie_script_debugger PUBLIC Threads::Threads)
endif()

# Localization helpers shared by the strings toolchain and the engine
# (spec/44_game_ui/DESIGN.md section 7): wish's translation_map and .lang
# parsing (wish_client, no server dependency) plus genie's plural rules,
# pseudo-localization and number formatting.
add_library(genie_i18n STATIC
  i18n/i18n_text.hpp
  i18n/i18n_text.cpp
)
target_include_directories(genie_i18n PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_i18n PUBLIC wish_client)

# Binary baked resources (spec/40_binary_baked_assets): the container every
# baked type uses and each type's encode/decode pair. bison only, so the
# toolchains (no genie_core) and the engine share it.
add_library(genie_baked STATIC
  baked/baked_file.hpp
  baked/baked_file.cpp
  baked/baked_tree.hpp
  baked/baked_atlas.hpp
  baked/baked_atlas.cpp
  baked/baked_cursor.hpp
  baked/baked_cursor.cpp
  baked/baked_shader.hpp
  baked/baked_shader.cpp
  baked/baked_input_map.hpp
  baked/baked_input_map.cpp
  baked/baked_postfx.hpp
  baked/baked_postfx.cpp
  baked/baked_prefab.hpp
  baked/baked_prefab.cpp
  baked/baked_scene.hpp
  baked/baked_strings.hpp
  baked/baked_strings.cpp
  baked/document_text.hpp
  baked/document_text.cpp
  baked/tileset_definition.hpp
  baked/tileset_definition.cpp
  baked/tileset_json.hpp
  baked/world_definition.hpp
  baked/world_definition.cpp
  # The canonical control tables (SDL-free) validate input-map sources.
  input/input_controls.hpp
  input/input_controls.cpp
)
target_include_directories(genie_baked PUBLIC ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison)
# nlohmann_json (vendored by bison) parses and writes the JSON sources;
# tileset_json.hpp exposes it.
target_include_directories(genie_baked PUBLIC ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)
target_link_libraries(genie_baked PUBLIC bison genie_math)

# ── Built-in shaders (spec/66 CLN-6) ─────────────────────────────────────────
#
# One body per shader in imgui/shaders/, written with the macros of
# imgui/shaders/dialect.glsl. The GLSL 3.30 form sdl3_gl compiles at run time
# is composed here into headers that gl_gbuffer_shaders.hpp and
# post_builtin_shaders.hpp include; the SPIR-V form is composed and compiled by
# glslc further down.
set(genie_shader_source_dir ${CMAKE_CURRENT_SOURCE_DIR}/imgui/shaders)
set(genie_shader_text_dir ${CMAKE_CURRENT_BINARY_DIR}/shader_text)
set(genie_compose_shader ${CMAKE_SOURCE_DIR}/cmake/compose_shader.cmake)

# genie_gl_shader(<body name> <namespace> <constant> [<variant> <define>])
function(genie_gl_shader name namespace constant)
  set(out ${genie_shader_text_dir}/genie_shader_text/${name}.hpp)
  set(define "")
  if(ARGC GREATER 3)
    set(out ${genie_shader_text_dir}/genie_shader_text/${ARGV3}.hpp)
    set(define ${ARGV4})
  endif()
  add_custom_command(
    OUTPUT "${out}"
    COMMAND "${CMAKE_COMMAND}" -DPRELUDE=${genie_shader_source_dir}/dialect.glsl
            -DBODY=${genie_shader_source_dir}/${name}.glsl -DOUT=${out} "-DVERSION=330 core" "-DDEFINE=${define}"
            -DNAMESPACE=bdg::genie::${namespace} -DNAME=${constant} -P ${genie_compose_shader}
    DEPENDS ${genie_shader_source_dir}/dialect.glsl ${genie_shader_source_dir}/${name}.glsl
            ${genie_shader_source_dir}/texture_slots.glsl
            ${genie_compose_shader}
    VERBATIM)
  set_property(GLOBAL APPEND PROPERTY genie_gl_shader_headers "${out}")
endfunction()

genie_gl_shader(geometry.vert gl_gbuffer_shaders kGeometryVertSrc)
genie_gl_shader(geometry.frag gl_gbuffer_shaders kGeometryFragSrc)
genie_gl_shader(lighting.vert gl_gbuffer_shaders kLightingVertSrc)
# The variants of the lighting pass, numbered as in lighting.frag.glsl.
genie_gl_shader(lighting.frag gl_gbuffer_shaders kLightingFragSrc)
genie_gl_shader(lighting.frag gl_gbuffer_shaders kLightingTargetsFragSrc lighting_targets.frag "LIGHTING_VARIANT 1")
genie_gl_shader(lighting.frag gl_gbuffer_shaders kLightingLitFragSrc lighting_lit.frag "LIGHTING_VARIANT 2")
genie_gl_shader(lighting.frag gl_gbuffer_shaders kLightingAmbientFragSrc lighting_ambient.frag "LIGHTING_VARIANT 3")
genie_gl_shader(shadow_stamp.vert gl_gbuffer_shaders kShadowStampVertSrc)
genie_gl_shader(shadow_stamp_ground.frag gl_gbuffer_shaders kShadowStampGroundFragSrc)
genie_gl_shader(shadow_stamp_receive.frag gl_gbuffer_shaders kShadowStampReceiveFragSrc)
genie_gl_shader(shadow_erase.frag gl_gbuffer_shaders kShadowEraseFragSrc)
genie_gl_shader(shadow_blur.frag gl_gbuffer_shaders kShadowBlurFragSrc)
genie_gl_shader(post_compose.frag post_builtin_shaders kComposeFragSrc)
genie_gl_shader(post_region.frag post_builtin_shaders kRegionFragSrc)
genie_gl_shader(post_resolve.frag post_builtin_shaders kResolveFragSrc)
genie_gl_shader(post_present.frag post_builtin_shaders kPresentFragSrc)
genie_gl_shader(aux_pass.vert post_builtin_shaders kAuxVertSrc)
genie_gl_shader(aux_pass.frag post_builtin_shaders kAuxFragSrc)

get_property(genie_gl_shader_headers GLOBAL PROPERTY genie_gl_shader_headers)
add_custom_target(genie_shader_text_headers DEPENDS ${genie_gl_shader_headers})
add_library(genie_shader_text INTERFACE)
target_include_directories(genie_shader_text INTERFACE ${genie_shader_text_dir})
add_dependencies(genie_shader_text genie_shader_text_headers)

if(NOT GENIE_PLAYER_ONLY)
# Build-time asset baking pipeline (spec/13_asset_toolchains/DESIGN.md): scans a
# source-asset tree (assets/) for .meta files and bakes each stale one via a
# named toolchain (e.g. the shader toolchain, glslc-backed) on a thread pool.
# Deliberately independent of wish/genie_core -- it's linked into the
# genie_asset_processor CLI tool (tools/asset_processor), which runs at build
# time (see the top-level CMakeLists.txt's genie_demo_assets target) and has no
# business pulling in SDL3/civetweb/box2d/miniaudio -- only bison, for parsing
# .meta JSON the same way shader_asset.cpp already does.
add_library(genie_toolchains STATIC
  toolchains/asset_meta.hpp
  toolchains/asset_meta.cpp
  toolchains/toolchain.hpp
  toolchains/toolchain_registry.hpp
  toolchains/toolchain_registry.cpp
  toolchains/thread_pool.hpp
  toolchains/thread_pool.cpp
  toolchains/json_write.hpp
  toolchains/shader_compile.hpp
  toolchains/shader_compile.cpp
  toolchains/shader_toolchain.hpp
  toolchains/shader_toolchain.cpp
  toolchains/postfx_toolchain.hpp
  toolchains/postfx_toolchain.cpp
  render/post_shader_prelude.hpp
  render/post_shader_prelude.cpp
  render/sprite_shader_prelude.hpp
  render/sprite_shader_prelude.cpp
  toolchains/font_toolchain.hpp
  toolchains/font_toolchain.cpp
  toolchains/script_toolchain.hpp
  toolchains/script_toolchain.cpp
  toolchains/copy_toolchain.hpp
  toolchains/copy_toolchain.cpp
  toolchains/input_map_toolchain.hpp
  toolchains/input_map_toolchain.cpp
  toolchains/cursor_toolchain.hpp
  toolchains/cursor_toolchain.cpp
  toolchains/strings_toolchain.hpp
  toolchains/strings_toolchain.cpp
  toolchains/prefab_toolchain.hpp
  toolchains/prefab_toolchain.cpp
  toolchains/scene_toolchain.hpp
  toolchains/scene_toolchain.cpp
  toolchains/world_toolchain.hpp
  toolchains/world_toolchain.cpp
  toolchains/animation_toolchain.hpp
  toolchains/animation_toolchain.cpp
  animation/animation_data.hpp
  animation/animation_data.cpp
  toolchains/builtin_toolchains.hpp
  toolchains/builtin_toolchains.cpp
  toolchains/atlas_naming.hpp
  toolchains/atlas_naming.cpp
  toolchains/texture_atlas_toolchain.hpp
  toolchains/texture_atlas_toolchain.cpp
  toolchains/tileset_toolchain.hpp
  toolchains/tileset_toolchain.cpp
  toolchains/tileset_definition_toolchain.hpp
  toolchains/tileset_definition_toolchain.cpp
  toolchains/stb_impl.cpp
  toolchains/thumbnail.hpp
  toolchains/thumbnail.cpp
  toolchains/file_hash.hpp
  toolchains/file_hash.cpp
  toolchains/meta_merge.hpp
  toolchains/meta_merge.cpp
  toolchains/import_lock.hpp
  toolchains/import_lock.cpp
  toolchains/import_merge.hpp
  toolchains/import_merge.cpp
  toolchains/importer.hpp
  toolchains/importer.cpp
  toolchains/import_pipeline.hpp
  toolchains/import_pipeline.cpp
  toolchains/asset_processor.hpp
  toolchains/asset_processor.cpp
  toolchains/rebake.hpp
  toolchains/rebake.cpp
  toolchains/bake_source.cpp
)
# genie_toolchains compiles its own sources directly (unlike genie_math_dynamic,
# an INTERFACE-only library whose field_array_view.hpp is only ever actually
# compiled from within a genie_core translation unit that already has this
# path via wish_server) -- so unlike that target, it needs bison's own repo
# root on its *own* include path for "src/bison/bison_object.hpp"-style
# includes to resolve, since genie_toolchains deliberately never links
# wish_server/wish_client (see this target's block comment above). PUBLIC:
# genie_toolchains' own public headers (toolchain.hpp, asset_meta.hpp, ...)
# include bison_object.hpp too, so consumers (genie_asset_processor, its
# tests) need this path as well.
target_include_directories(genie_toolchains PUBLIC
  ${CMAKE_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison
)
# The importer scripts of this source tree; a relocatable release looks for
# them beside genie_asset_processor (find_importers_dir()).
if(NOT GENIE_RELOCATABLE)
  set_source_files_properties(toolchains/importer.cpp PROPERTIES
    COMPILE_DEFINITIONS GENIE_IMPORTERS_DIR="${CMAKE_SOURCE_DIR}/tools/import")
endif()
target_link_libraries(genie_toolchains PUBLIC bison genie_baked genie_script_vm genie_i18n genie_shader_text
  genie_source_tree)
# texture_atlas_toolchain.cpp/stb_impl.cpp need stb_image/stb_image_write/
# stb_rect_pack/stb_image_resize2 (image decode, page-PNG encode, rect
# packing, thumbnail downscale respectively) to pack source images into
# atlas pages at build time. wish already vendors these single-header libs
# at extern/wish/extern/stb -- reused here as a bare include path (no
# wish_client/wish_server link, same "borrow a header-only vendored dep from
# wish's extern/ without linking wish" pattern already used for bison above)
# rather than vendoring a second copy. PRIVATE: only genie_toolchains' own
# .cpp files include stb headers, never its public headers.
target_include_directories(genie_toolchains PRIVATE
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb
  # nlohmann_json (header-only, vendored by bison): the postfx toolchain
  # reads its nested .meta declaration with it (spec/34_post_processing).
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include
)
endif()

# The `genie` script API module (Python), embedded into genie_core.
set(genie_module_py ${CMAKE_SOURCE_DIR}/src/scripting/genie_module.py)
set(genie_module_inc ${CMAKE_CURRENT_BINARY_DIR}/generated/genie_module_py.inc)
add_custom_command(
  OUTPUT ${genie_module_inc}
  COMMAND ${CMAKE_COMMAND} -DIN=${genie_module_py} -DOUT=${genie_module_inc}
          -DNAME=kGenieModuleSource -P ${CMAKE_SOURCE_DIR}/cmake/embed_text.cmake
  DEPENDS ${genie_module_py} ${CMAKE_SOURCE_DIR}/cmake/embed_text.cmake
  COMMENT "Embedding the genie script module"
  VERBATIM)

# Performance monitor (spec/38_performance_panel): frame/system timings,
# statistics and advice. No dependency on other engine code; bison for the
# Perfetto markers.
add_library(genie_perf STATIC
  perf/perf_ids.hpp
  perf/perf_monitor.hpp
  perf/perf_monitor.cpp
  perf/perf_stats.hpp
  perf/perf_stats.cpp
  perf/perf_advisor.hpp
  perf/perf_advisor.cpp
  perf/process_memory.hpp
  perf/process_memory.cpp
  perf/memory_report.hpp
  perf/memory_report.cpp
)
target_include_directories(genie_perf PUBLIC ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison)
target_link_libraries(genie_perf PUBLIC bison)

add_library(genie_core STATIC
  ${genie_module_inc}
  config/config.hpp
  config/config.cpp
  platform/platform.hpp
  platform/platform.cpp
  extensions/extension.hpp
  extensions/extension_registry.hpp
  extensions/extension_registry.cpp
  extensions/extension_host.hpp
  extensions/extension_host.cpp
  server/genie_registry.hpp
  server/genie_registry.cpp
  server/cull_volume_fader.hpp
  server/cull_volume_fader.cpp
  server/genie_context.hpp
  server/genie_context.cpp
  server/scene_manager.hpp
  server/scene_manager.cpp
  loading/asset_dependencies.cpp
  loading/scene_loader.cpp
  loading/scene_start.cpp
  persistence/save_file.hpp
  persistence/save_file.cpp
  persistence/save_directory.hpp
  persistence/save_directory.cpp
  persistence/save_manager.hpp
  persistence/save_manager.cpp
  persistence/save_participant.hpp
  persistence/settings_store.hpp
  persistence/settings_store.cpp
  packaging/vfs.hpp
  packaging/vfs.cpp
  packaging/package_archive.hpp
  packaging/package_archive.cpp
  packaging/package_declaration.hpp
  packaging/package_declaration.cpp
  packaging/package_links.hpp
  packaging/package_links.cpp
  packaging/package_catalog.hpp
  packaging/package_catalog.cpp
  packaging/package_fetcher.hpp
  packaging/package_fetcher.cpp
  packaging/package_builder.hpp
  packaging/package_builder.cpp
  server/prefab_manager.hpp
  server/prefab_manager.cpp
  server/package_manager.hpp
  server/package_manager.cpp
  server/performance_manager.cpp
  server/project.hpp
  server/project.cpp
  server/new_project.hpp
  server/new_project.cpp
  assets/asset.hpp
  assets/asset.cpp
  assets/published.hpp
  assets/load_pool.hpp
  assets/load_pool.cpp
  assets/prefab_asset.hpp
  assets/prefab_asset.cpp
  assets/texture_asset.hpp
  assets/texture_asset.cpp
  assets/shader_bindings.hpp
  assets/shader_bindings.cpp
  assets/atlas_asset.hpp
  assets/atlas_asset.cpp
  assets/atlas_ref.hpp
  assets/atlas_ref.cpp
  assets/tileset_asset.hpp
  assets/tileset_asset.cpp
  assets/shader_asset.hpp
  assets/shader_asset.cpp
  assets/post_effect_asset.hpp
  assets/post_effect_asset.cpp
  assets/post_effect_library.hpp
  assets/post_effect_library.cpp
  render/post_chain.hpp
  render/post_chain.cpp
  render/texture_streamer.hpp
  render/texture_streamer.cpp
  render/text_layout.hpp
  render/text_layout.cpp
  assets/font_asset.hpp
  assets/font_asset.cpp
  assets/cursor_asset.hpp
  assets/cursor_asset.cpp
  assets/sound_asset.hpp
  assets/sound_asset.cpp
  assets/video_asset.hpp
  assets/video_asset.cpp
  assets/script_asset.hpp
  assets/script_asset.cpp
  editor/png_tag.hpp
  editor/png_tag.cpp
  render/png_encode.hpp
  render/png_encode.cpp
  assets/asset_manager.hpp
  assets/asset_manager.cpp
  audio/audio_manager.hpp
  audio/audio_manager.cpp
  audio/browser_output.hpp
  audio/browser_output.cpp
  audio/main_thread.hpp
  animation/animation_manager.hpp
  animation/animation_manager.cpp
  animation/animatable.hpp
  animation/animatable.cpp
  animation/animation_binding.hpp
  animation/animation_binding.cpp
  animation/property_animation_manager.hpp
  animation/property_animation_manager.cpp
  scene/animation_component.hpp
  scene/animation_component.cpp
  assets/animation_asset.hpp
  assets/animation_asset.cpp
  assets/world_asset.hpp
  assets/world_asset.cpp
  particle/particle_manager.hpp
  particle/particle_manager.cpp
  particle/particle_emitter_component.hpp
  particle/particle_emitter_component.cpp
  particle/particle_attractor_component.hpp
  particle/particle_attractor_component.cpp
  particle/particle_force_field_component.hpp
  particle/particle_force_field_component.cpp
  particle/curve_editor_element.hpp
  particle/curve_editor_element.cpp
  physics/collision_layers.hpp
  physics/collision_layers.cpp
  physics/physics_manager.hpp
  physics/physics_manager.cpp
  physics/physics_task_pool.hpp
  physics/physics_task_pool.cpp
  navigation/nav_manager.hpp
  navigation/nav_manager.cpp
  scripting/coroutine.hpp
  scripting/coroutine_manager.hpp
  scripting/coroutine_manager.cpp
  scripting/script_attributes.hpp
  scripting/script_bridge.hpp
  scripting/script_bridge.cpp
  scripting/script_runtime.hpp
  scripting/script_runtime.cpp
  scripting/script_manager.hpp
  scripting/script_manager.cpp
  scripting/genie_module.py
  input/input_action_map.hpp
  input/input_action_map.cpp
  input/input_config.hpp
  input/input_config.cpp
  input/input_gesture_recognizer.hpp
  input/input_gesture_recognizer.cpp
  input/input_manager.hpp
  input/input_injector.cpp
  input/touch_overlay.hpp
  input/touch_overlay.cpp
  input/input_manager.cpp
  input/cursor_manager.hpp
  input/cursor_manager.cpp
  events/event.hpp
  events/event_manager.hpp
  events/event_manager.cpp
  i18n/localization_manager.hpp
  i18n/localization_manager.cpp
  game_ui/ui_components.hpp
  game_ui/ui_components.cpp
  game_ui/ui_layout.hpp
  game_ui/ui_layout.cpp
  game_ui/ui_manager.hpp
  game_ui/ui_manager.cpp
  game_ui/ui_navigation.cpp
  game_ui/ui_panel.cpp
  game_ui/ui_path.hpp
  game_ui/ui_path.cpp
  game_ui/ui_bindings.hpp
  game_ui/ui_bindings.cpp
  game_ui/ui_widgets.hpp
  game_ui/ui_widgets.cpp
  game_ui/ui_value_widgets.hpp
  game_ui/ui_value_widgets.cpp
  game_ui/ui_complex_widgets.hpp
  game_ui/ui_complex_widgets.cpp
  game_ui/ui_touch_controls.hpp
  game_ui/ui_touch_controls.cpp
  game_ui/ui_scroll.hpp
  game_ui/ui_scroll.cpp
  game_ui/ui_text_edit.hpp
  game_ui/ui_text_edit.cpp
  game_ui/ui_manager_detail.hpp
  game_ui/ui_manager_widgets.cpp
  game_ui/ui_manager_touch.cpp
  game_ui/ui_widget_recipes.hpp
  game_ui/ui_widget_recipes.cpp
  logging/genie_log.hpp
  logging/genie_log.cpp
  editor/scene_path.hpp
  editor/scene_path.cpp
  editor/shape_commands.hpp
  editor/shape_commands.cpp
  editor/asset_preview_scene.hpp
  editor/asset_preview_scene.cpp
  editor/asset_preview_settings.hpp
  editor/asset_preview_settings.cpp
  editor/scene_preview.hpp
  editor/scene_preview.cpp
  editor/world_commands.hpp
  editor/world_commands.cpp
  editor/world_window.hpp
  editor/world_window.cpp
  editor/animation_commands.hpp
  editor/animation_commands.cpp
  editor/string_sources.hpp
  editor/string_sources.cpp
  editor/file_commands.hpp
  editor/file_commands.cpp
  editor/animation_session.hpp
  editor/animation_session.cpp
  editor/animation_window.hpp
  editor/animation_window.cpp
  editor/editor_command.hpp
  editor/info_commands.hpp
  editor/info_commands.cpp
  editor/asset_settings_commands.hpp
  editor/asset_settings_commands.cpp
  editor/alpha_trace.hpp
  editor/alpha_trace.cpp
  editor/sprite_meta.hpp
  editor/sprite_meta.cpp
  editor/tileset_meta.hpp
  editor/tileset_meta.cpp
  editor/pending_bakes.hpp
  editor/pending_bakes.cpp
  editor/layer_commands.hpp
  editor/package_commands.hpp
  editor/package_commands.cpp
  editor/build_window.cpp
  editor/layer_commands.cpp
  editor/sketch_commands.hpp
  editor/sketch_commands.cpp
  editor/sketch_tool.hpp
  editor/sketch_tool.cpp
  editor/sketch_panel.hpp
  editor/sketch_panel.cpp
  editor/editor_command.cpp
  editor/asset_files.hpp
  editor/file_preview.hpp
  editor/file_preview.cpp
  editor/asset_files.cpp
  editor/object_templates.hpp
  editor/object_templates.cpp
  editor/asset_drop.hpp
  editor/asset_drop.cpp
  editor/editor_manager.hpp
  editor/command_text.cpp
  editor/editor_manager.cpp
  editor/scene_edits.hpp
  editor/scene_edits.cpp
  editor/layers_window.hpp
  editor/layers_window.cpp
  editor/hierarchy_window.hpp
  editor/hierarchy_window.cpp
  editor/inspector_window.hpp
  editor/inspector_window.cpp
  editor/asset_window.hpp
  editor/asset_window.cpp
  editor/nav_mesh_editor_window.hpp
  editor/nav_mesh_editor_window.cpp
  editor/object_ref_field.hpp
  editor/object_ref_field.cpp
  editor/log_window.hpp
  editor/performance_window.hpp
  editor/debug_window.hpp
  editor/debug_window.cpp
  editor/history_window.cpp
  editor/log_window.cpp
  editor/performance_window.cpp
  editor/memory_collector.hpp
  editor/memory_collector.cpp
  editor/atlas_coverage.hpp
  editor/atlas_coverage.cpp
  editor/block_tools.hpp
  editor/block_tools.cpp
  editor/building_tools.hpp
  editor/building_tools.cpp
  editor/tile_palette_window.hpp
  editor/tile_palette_window.cpp
  editor/editor_icons.hpp
  editor/editor_icons.cpp
  scene/component.hpp
  scene/component.cpp
  scene/pose_component.hpp
  scene/pose_component.cpp
  scene/sprite_component.hpp
  scene/sprite_component.cpp
  scene/shown_image.hpp
  scene/shown_image.cpp
  scene/texture_filter_field.hpp
  scene/texture_filter_field.cpp
  scene/mesh_slicing.hpp
  scene/mesh_slicing.cpp
  scene/animated_sprite_component.hpp
  scene/animated_sprite_component.cpp
  scene/camera_component.hpp
  scene/camera_component.cpp
  scene/light_component.hpp
  scene/light_component.cpp
  scene/occluder_component.hpp
  scene/occluder_component.cpp
  scene/occluder_index.hpp
  scene/occluder_index.cpp
  scene/vision_component.hpp
  scene/vision_component.cpp
  scene/cull_volume_component.hpp
  scene/cull_volume_component.cpp
  scene/cull_volumes.hpp
  scene/cull_volumes.cpp
  scene/vision_map_component.hpp
  scene/vision_map_component.cpp
  vision/sight.hpp
  vision/vision_memory.hpp
  vision/vision_manager.hpp
  vision/vision_manager.cpp
  scene/text_component.hpp
  scene/text_component.cpp
  scene/tilemap_component.hpp
  scene/tilemap_component.cpp
  scene/tile_sprite_component.hpp
  scene/tile_sprite_component.cpp
  scene/tile_autotile.hpp
  scene/tile_autotile.cpp
  scene/tile_face.hpp
  scene/block_shape.hpp
  scene/block_shape.cpp
  scene/block_order.hpp
  scene/building_index.hpp
  scene/building_index.cpp
  scene/block_order.cpp
  scene/tilemap_draw.hpp
  scene/tilemap_draw.cpp
  scene/tilemap_collision.hpp
  scene/tilemap_collision.cpp
  scene/tilemap_ao.cpp
  scene/tilemap_occluder.cpp
  scene/audio_source.hpp
  scene/audio_source.cpp
  scene/audio_listener.hpp
  scene/audio_listener.cpp
  scene/video_component.hpp
  scene/video_component.cpp
  scene/rigidbody_component.hpp
  scene/rigidbody_component.cpp
  scene/shape_fields.hpp
  scene/shape_fields.cpp
  scene/path_follower_component.hpp
  scene/path_follower_component.cpp
  scene/path_mover.hpp
  scene/path_mover.cpp
  scene/trigger_component.hpp
  scene/trigger_component.cpp
  scene/floor_agent_component.hpp
  scene/floor_agent_component.cpp
  scene/script_component.hpp
  scene/script_component.cpp
  scene/sketch_element.hpp
  scene/sketch_element.cpp
  scene/sketch_layer.hpp
  scene/sketch_layer.cpp
  scene/sketch_draw.hpp
  scene/sketch_draw.cpp
  scene/agent_info_component.hpp
  scene/agent_info_component.cpp
  scene/nav_blocking_component.hpp
  scene/nav_blocking_component.cpp
  scene/nav_terrain_component.hpp
  scene/nav_terrain_component.cpp
  scene/object.hpp
  scene/object.cpp
  scene/field_codec.hpp
  scene/field_codec.cpp
  scene/prefab_codec.hpp
  scene/prefab_codec.cpp
  scene/scene_codec.hpp
  scene/scene_codec.cpp
  scene/nested_data.hpp
  scene/object_ref.hpp
  scene/object_ref.cpp
  scene/prefab_instance_component.hpp
  scene/prefab_instance_component.cpp
  scene/prefab_links.hpp
  scene/prefab_links.cpp
  scene/layer.hpp
  scene/layer.cpp
  scene/sort_order.hpp
  scene/sort_order.cpp
  scene/sprite_item.cpp
  scene/scene.hpp
  scene/scene.cpp
  scene/ref_param.hpp
  scene/ref_param.cpp
  ui/viewport.hpp
  ui/viewport.cpp
  render/deferred_renderer.hpp
  render/video_settings.hpp
  render/video_settings.cpp
  imgui/genie_ui_renderer.hpp
  imgui/genie_ui_renderer.cpp
  imgui/viewport_frame.hpp
  imgui/frame_lights.hpp
  imgui/frame_lights.cpp
  imgui/scene_geometry.cpp
  imgui/game_cursor.cpp
  imgui/viewport_passes.cpp
  imgui/viewport_common.hpp
  imgui/viewport_common.cpp
  imgui/physics_plane_view.hpp
  imgui/viewport_editor.hpp
  imgui/viewport_picking.cpp
  imgui/injected_input.cpp
  imgui/viewport_input.cpp
  imgui/viewport_interact.cpp
  imgui/scene_gizmos.cpp
  imgui/scene_overlays.cpp
  imgui/grid_gizmo.cpp
  imgui/tile_tools.cpp
  imgui/block_tool.cpp
  imgui/building_tool.cpp
  imgui/sketch_overlay.cpp
  imgui/curve_overlay.cpp
  render/geometry_batch.hpp
  core/hash.hpp
  core/revision.hpp
  render/builtin_shaders.hpp
  render/builtin_shaders.cpp
  render/fullscreen_quad.hpp
  render/geometry_batch.cpp
  render/quad_emitters.hpp
  render/text_quads.cpp
  render/particle_quads.cpp
  render/tile_quads.cpp
  render/viewport_pipelines.hpp
  render/viewport_pipelines.cpp
  server/session_tick.cpp
  imgui/shadow_pass.hpp
  imgui/shadow_pass.cpp
  imgui/occlusion_pass.hpp
  imgui/occlusion_pass.cpp
  imgui/pipeline_guard.hpp
  imgui/pipeline_library.hpp
  imgui/render_settings.hpp
  imgui/pipeline_guard.cpp
  imgui/post_processing.hpp
  imgui/post_processing.cpp
  imgui/touch_controls.hpp
  imgui/touch_controls.cpp
  player/view_fit.hpp
  imgui/sight_pass.hpp
  imgui/sight_pass.cpp
  imgui/thumbnail_generator.hpp
  imgui/thumbnail_generator.cpp
  imgui/timeline_renderer.hpp
  imgui/timeline_renderer.cpp
  imgui/memory_bar.hpp
  imgui/memory_bar.cpp
  imgui/asset_preview.hpp
  imgui/asset_preview.cpp
  imgui/media_preview.hpp
  imgui/media_preview.cpp
  imgui/string_table_editor.hpp
  imgui/string_table_editor.cpp
  imgui/sprite_pivot_editor.hpp
  imgui/sprite_pivot_editor.cpp
  imgui/atlas_coverage_map.hpp
  imgui/atlas_coverage_map.cpp
  imgui/tileset_editor.hpp
  imgui/tileset_editor.cpp
  imgui/scene_preview_cache.hpp
  imgui/scene_preview_cache.cpp
  imgui/world_view.hpp
  imgui/world_view.cpp
  imgui/genie_theme.hpp
  imgui/genie_theme.cpp
  imgui/image_pivot_sync.hpp
  imgui/image_pivot_sync.cpp
  imgui/cull_volume_gizmo.hpp
  imgui/cull_volume_gizmo.cpp
  imgui/light_gizmo.hpp
  imgui/light_gizmo.cpp
  imgui/shape_gizmo.hpp
  imgui/shape_gizmo.cpp
  imgui/shape_gizmos.cpp
  imgui/particle_gizmos.cpp
  editor/prefab_commands.hpp
  editor/prefab_commands.cpp
  editor/prefab_mode.hpp
  editor/prefab_mode.cpp
  editor/editor_shell.hpp
  editor/editor_shell.cpp
  editor/game_shell.hpp
  editor/game_shell.cpp
)
target_include_directories(genie_core PUBLIC ${CMAKE_SOURCE_DIR})
# Networking sources (spec/39_networking), listed by src/net/CMakeLists.txt.
add_subdirectory(net)
# bison's vendored nlohmann_json (header-only): .prefab files
# (spec/24_prefabs) and the MCP server both use it.
target_include_directories(genie_core PUBLIC ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)
target_link_libraries(genie_core PUBLIC wish_server genie_i18n genie_baked genie_math genie_shape genie_math_dynamic genie_spatial genie_navigation genie_sketch genie_metadata genie_script_vm genie_perf genie_shader_text
  genie_source_tree)
# Script debugger endpoint (spec/58_script_debugger): the per-process
# service script_manager registers every scripted session with.
if(GENIE_ENABLE_SCRIPT_DEBUGGER)
  target_sources(genie_core PRIVATE
    script_debug/script_debug_service.hpp
    script_debug/script_debug_service.cpp
  )
  target_link_libraries(genie_core PUBLIC genie_script_debugger)
endif()
target_include_directories(genie_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
# stb_image is used privately by texture_asset.cpp's load_contents()
# (validating a loaded image the same way web_renderer::get_or_load_texture
# does) -- only defined when WISH_ENABLE_IMGUI AND WISH_ENABLE_WEB are both
# ON (extern/wish/CMakeLists.txt), which is wish's own default and genie's
# assumed baseline.
target_link_libraries(genie_core PRIVATE stb_image miniz)
# On-demand package downloads (spec/36_asset_packages section 4.5): the
# browser's fetch, or natively the libcurl wish already builds (not on
# Android, which has neither yet).
if(EMSCRIPTEN)
  target_sources(genie_core PRIVATE packaging/browser_package_fetcher.cpp)
  target_link_options(genie_core PUBLIC -sFETCH=1)
elseif(TARGET libcurl)
  target_sources(genie_core PRIVATE packaging/curl_package_fetcher.cpp)
  target_compile_definitions(genie_core PRIVATE GENIE_HAS_CURL)
  target_link_libraries(genie_core PRIVATE libcurl)
endif()
if(NOT GENIE_PLAYER_ONLY)
  target_link_libraries(genie_core PRIVATE genie_toolchains)
endif()
# ... whose implementation lives in wish's web_renderer.cpp; without
# WISH_ENABLE_WEB (e.g. the browser build) genie_core defines it itself.
if(NOT WISH_ENABLE_WEB)
  target_sources(genie_core PRIVATE assets/stb_image_impl.cpp)
endif()

# miniaudio (spec/10_audio/DESIGN.md) -- private: audio_manager.hpp is pimpl'd
# specifically so no miniaudio type/macro ever needs to be visible outside
# audio/audio_manager.cpp, the only translation unit that includes
# <miniaudio.h> directly. miniaudio_libvorbis is its upstream Ogg Vorbis
# decoder; WAV, MP3 and FLAC are built into miniaudio itself.
target_link_libraries(genie_core PRIVATE miniaudio miniaudio_libvorbis Vorbis::vorbisfile)
if(WIN32)
  # miniaudio's WASAPI/WinMM backends need these on native Windows (not
  # linked automatically the way extern/miniaudio/CMakeLists.txt's own
  # add_library(miniaudio ...) already handles pthread/m/dl on UNIX) --
  # flagged in spec/10_audio/DESIGN.md's "Known limitations" section as
  # unverified against a real MSVC/MSYS2 build.
  target_link_libraries(genie_core PRIVATE ole32 user32 winmm)
endif()

# input_manager (spec/12_input/DESIGN.md) needs no extra link directive here:
# unlike miniaudio/box2d, SDL3 is already a PUBLIC dependency of wish_server
# (extern/wish/CMakeLists.txt links SDL3::SDL3 PUBLIC for its own sdl3_renderer,
# WISH_ENABLE_SDL3's default-ON baseline), so SDL3::SDL3 is already transitively
# reachable from genie_core without a new target_link_libraries call.
# input_manager.hpp is still pimpl'd the same way as audio/physics -- no SDL
# type is visible outside input/input_manager.cpp, the only translation unit
# that includes <SDL3/SDL.h> directly -- that's purely an isolation choice here,
# not a new-dependency one.

# box2d (spec/11_physics/DESIGN.md) -- private: physics_manager.hpp is pimpl'd
# specifically so no Box2D type ever needs to be visible outside
# physics/physics_manager.cpp, the only translation unit that includes
# <box2d/box2d.h>.
target_link_libraries(genie_core PRIVATE box2d)

# The UI font both SDL3 backends below start with (render/ui_font.hpp), and the
# application icon they put on their window (render/window_icon.hpp), embedded
# like the editor icons further down.
if(GENIE_ENABLE_SDL3_GPU OR GENIE_ENABLE_SDL3_GL)
  set(genie_app_icon_dir ${CMAKE_CURRENT_SOURCE_DIR}/../resources/embedded/app)
  set(genie_app_icon_header ${CMAKE_CURRENT_BINARY_DIR}/genie_app_icon/genie_app_icon.h)
  add_custom_command(
    OUTPUT "${genie_app_icon_header}"
    COMMAND "${CMAKE_COMMAND}" -DIN_DIR=${genie_app_icon_dir} -DGLOB=genie_icon.png
            -DOUT_FILE=${genie_app_icon_header} -DVAR_NAME=genie_app_icon
            -P "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
    DEPENDS ${genie_app_icon_dir}/genie_icon.png "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
    COMMENT "Embedding the genie application icon"
    VERBATIM)
  target_sources(genie_core PRIVATE
    render/ui_font.hpp
    render/ui_font.cpp
    render/window_icon.hpp
    render/window_icon.cpp
    ${genie_app_icon_header}
  )
  target_include_directories(genie_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/genie_app_icon)
endif()

# Deferred rendering's SDL_GPU backend (spec/01_core_architecture/DESIGN.md's
# "Architectural decisions" section, spec/07_rendering/DESIGN.md's
# "`sdl3_gpu_renderer`" section) -- genie's main SDL3 renderer, ON by default
# (see GENIE_ENABLE_SDL3_GPU's definition in the top-level CMakeLists.txt, and
# docs/building.md if `glslc` isn't available). render_viewport_deferred()
# (imgui/genie_ui_renderer.cpp) is only fully compiled inside its own `#ifdef
# GENIE_SDL3_GPU_ENABLED` branch; turning this option off compiles it to the
# same "no deferred-capable renderer" no-op every other renderer already falls
# back to, so genie_core only needs a shader compiler while this stays on.
if(GENIE_ENABLE_SDL3_GPU)
  include(${CMAKE_SOURCE_DIR}/cmake/CompileShader.cmake)

  set(genie_shader_gen_dir ${CMAKE_CURRENT_BINARY_DIR}/genie_shaders)
  file(MAKE_DIRECTORY ${genie_shader_gen_dir})

  # Each body behind the dialect prelude, as glslc reads it (spec/66 CLN-6).
  # name:stage, or name:stage:body:define for a variant of another body.
  foreach(shader
      geometry:vert geometry:frag lighting:vert lighting:frag
      "lighting_targets:frag:lighting:LIGHTING_VARIANT 1"
      "lighting_lit:frag:lighting:LIGHTING_VARIANT 2"
      "lighting_ambient:frag:lighting:LIGHTING_VARIANT 3"
      shadow_stamp:vert shadow_stamp_ground:frag shadow_stamp_receive:frag
      shadow_erase:frag shadow_blur:frag aux_pass:vert aux_pass:frag
      post_compose:frag post_resolve:frag post_present:frag post_region:frag)
    string(REPLACE ":" ";" shader_parts "${shader}")
    list(GET shader_parts 0 name)
    list(GET shader_parts 1 stage)
    set(body ${genie_shader_source_dir}/${name}.${stage}.glsl)
    set(define "")
    list(LENGTH shader_parts part_count)
    if(part_count EQUAL 4)
      list(GET shader_parts 2 body_name)
      list(GET shader_parts 3 define)
      set(body ${genie_shader_source_dir}/${body_name}.${stage}.glsl)
    endif()
    set(composed ${genie_shader_gen_dir}/${name}.${stage}.glsl)
    add_custom_command(
      OUTPUT "${composed}"
      COMMAND "${CMAKE_COMMAND}" -DPRELUDE=${genie_shader_source_dir}/dialect.glsl
              -DBODY=${body} -DOUT=${composed} -DVERSION=450 "-DDEFINE=${define}" -P ${genie_compose_shader}
      DEPENDS ${genie_shader_source_dir}/dialect.glsl ${genie_shader_source_dir}/texture_slots.glsl ${body}
              ${genie_compose_shader}
      VERBATIM)
    set(variable ${name}_${stage})
    if(name STREQUAL "aux_pass")
      set(variable aux_${stage})
    endif()
    if(stage STREQUAL "vert")
      set(stage_name vertex)
    else()
      set(stage_name fragment)
    endif()
    genie_compile_shader_to_header(
      ${composed} ${stage_name} ${variable}_spv_bytes ${genie_shader_gen_dir}/${variable}_spv.h)
  endforeach()

  # wish's own imgui_core target only compiles imgui_impl_sdl3.cpp/
  # imgui_impl_sdlrenderer3.cpp (extern/wish/CMakeLists.txt) -- the vendored
  # ImGui submodule's imgui_impl_sdlgpu3.cpp exists (this ImGui version ships
  # SDL_GPU backend sources alongside the SDL_Renderer ones) but wish never
  # builds it, since no wish-level backend needs it. genie compiles it itself
  # here, directly from wish's already-fetched imgui submodule checkout --
  # its headers are already reachable via imgui_core's PUBLIC
  # ${imgui_SOURCE_DIR}/backends include dir (transitively public through
  # wish_server), so only the .cpp needs to be added as a source; no new
  # include path is needed.
  set(genie_wish_imgui_source_dir ${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui)

  target_sources(genie_core PRIVATE
    imgui/genie_shaders.hpp
    imgui/genie_shaders.cpp
    render/sdl3_gpu_renderer.hpp
    render/sdl3_gpu_renderer.cpp
    render/sdl3_window_video.hpp
    render/sdl3_window_video.cpp
    render/sdl3_cursor.hpp
    render/sdl3_cursor.cpp
    ${genie_wish_imgui_source_dir}/backends/imgui_impl_sdlgpu3.cpp
    ${genie_shader_gen_dir}/geometry_vert_spv.h
    ${genie_shader_gen_dir}/geometry_frag_spv.h
    ${genie_shader_gen_dir}/lighting_vert_spv.h
    ${genie_shader_gen_dir}/lighting_frag_spv.h
    ${genie_shader_gen_dir}/lighting_targets_frag_spv.h
    ${genie_shader_gen_dir}/lighting_lit_frag_spv.h
    ${genie_shader_gen_dir}/lighting_ambient_frag_spv.h
    ${genie_shader_gen_dir}/shadow_stamp_vert_spv.h
    ${genie_shader_gen_dir}/shadow_stamp_ground_frag_spv.h
    ${genie_shader_gen_dir}/shadow_stamp_receive_frag_spv.h
    ${genie_shader_gen_dir}/shadow_erase_frag_spv.h
    ${genie_shader_gen_dir}/shadow_blur_frag_spv.h
    ${genie_shader_gen_dir}/aux_vert_spv.h
    ${genie_shader_gen_dir}/aux_frag_spv.h
    ${genie_shader_gen_dir}/post_compose_frag_spv.h
    ${genie_shader_gen_dir}/post_resolve_frag_spv.h
    ${genie_shader_gen_dir}/post_present_frag_spv.h
    ${genie_shader_gen_dir}/post_region_frag_spv.h
  )
  target_include_directories(genie_core PRIVATE ${genie_shader_gen_dir})
  target_compile_definitions(genie_core PUBLIC GENIE_SDL3_GPU_ENABLED)
endif()

# Deferred rendering's desktop OpenGL backend (spec/07_rendering/DESIGN.md's
# "`sdl3_gl_renderer`" section) -- a sibling to sdl3_gpu_renderer above for
# environments with a working OpenGL stack but no Vulkan driver (e.g. WSL), ON
# by default (GENIE_ENABLE_SDL3_GL, top-level CMakeLists.txt). Unlike
# GENIE_ENABLE_SDL3_GPU, its GLSL is compiled at run time, from the text
# composed above ("Built-in shaders"), so this block needs no glslc.
if(GENIE_ENABLE_SDL3_GL)
  find_package(OpenGL REQUIRED)

  # wish's own imgui_core target only compiles imgui_impl_sdl3.cpp/
  # imgui_impl_sdlrenderer3.cpp (extern/wish/CMakeLists.txt) -- the vendored
  # ImGui submodule's imgui_impl_opengl3.cpp/.h exist but wish never builds
  # them, since no wish-level backend needs it. genie compiles it itself
  # here, directly from wish's already-fetched imgui submodule checkout,
  # mirroring the GENIE_ENABLE_SDL3_GPU block's identical treatment of
  # imgui_impl_sdlgpu3.cpp just above -- imgui_impl_sdl3.cpp itself (the
  # platform backend, shared by every SDL-based genie/wish renderer) is
  # already built by imgui_core, so only imgui_impl_opengl3.cpp needs adding.
  set(genie_wish_imgui_source_dir ${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui)

  target_sources(genie_core PRIVATE
    render/gl_gbuffer_shaders.hpp
    render/post_builtin_shaders.hpp
    render/sdl3_gl_renderer.hpp
    render/sdl3_gl_renderer.cpp
    render/sdl3_window_video.hpp
    render/sdl3_window_video.cpp
    render/sdl3_cursor.hpp
    render/sdl3_cursor.cpp
    ${genie_wish_imgui_source_dir}/backends/imgui_impl_opengl3.h
  )
  # The GLES profile wraps it, to spare the context its questions.
  if(EMSCRIPTEN OR GENIE_SDL3_GL_ES)
    target_sources(genie_core PRIVATE render/imgui_gles_backend.cpp)
  else()
    target_sources(genie_core PRIVATE ${genie_wish_imgui_source_dir}/backends/imgui_impl_opengl3.cpp)
  endif()
  target_link_libraries(genie_core PRIVATE OpenGL::GL)
  target_compile_definitions(genie_core PUBLIC GENIE_SDL3_GL_ENABLED)
  # GLES 3.0 profile (spec/20_webassembly/DESIGN.md section 3): always on
  # under EMSCRIPTEN (WebGL2, selected in sdl3_gl_renderer.hpp itself);
  # GENIE_SDL3_GL_ES opts a native build in, e.g. to test the profile
  # against Mesa's GLES driver.
  if(GENIE_SDL3_GL_ES AND NOT EMSCRIPTEN)
    target_compile_definitions(genie_core PUBLIC GENIE_GL_ES=1)
    set_source_files_properties(render/imgui_gles_backend.cpp PROPERTIES COMPILE_DEFINITIONS IMGUI_IMPL_OPENGL_ES3)
  endif()
endif()

if(NOT GENIE_PLAYER_ONLY)
# Editor icon set (spec/21_editor_ux/DESIGN.md section 9): every
# resources/embedded/icons/*.png is bundled into one generated header and
# written into each session's sandbox at genie/icons/ by
# genie::install_editor_icons(). The glob is evaluated at configure time
# (the DEPENDS list) and again by the script itself.
set(genie_icons_dir ${CMAKE_CURRENT_SOURCE_DIR}/../resources/embedded/icons)
set(genie_icons_header ${CMAKE_CURRENT_BINARY_DIR}/genie_icons/genie_editor_icons.h)
file(GLOB genie_icon_files CONFIGURE_DEPENDS ${genie_icons_dir}/*.png)
add_custom_command(
  OUTPUT "${genie_icons_header}"
  COMMAND "${CMAKE_COMMAND}" -DIN_DIR=${genie_icons_dir} -DGLOB=*.png
          -DOUT_FILE=${genie_icons_header} -DVAR_NAME=genie_editor_icons
          -P "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
  DEPENDS ${genie_icon_files} "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
  COMMENT "Embedding genie editor icons"
  VERBATIM)
target_sources(genie_core PRIVATE ${genie_icons_header})
target_include_directories(genie_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/genie_icons)

# Art of the effect and shader previews (spec/63_shader_thumbnails/DESIGN.md
# section 4), embedded the same way.
set(genie_preview_dir ${CMAKE_CURRENT_SOURCE_DIR}/../resources/embedded/preview)
set(genie_preview_header ${CMAKE_CURRENT_BINARY_DIR}/genie_icons/genie_preview_art.h)
file(GLOB genie_preview_files CONFIGURE_DEPENDS ${genie_preview_dir}/*.png)
add_custom_command(
  OUTPUT "${genie_preview_header}"
  COMMAND "${CMAKE_COMMAND}" -DIN_DIR=${genie_preview_dir} -DGLOB=*.png
          -DOUT_FILE=${genie_preview_header} -DVAR_NAME=genie_preview_art
          -P "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
  DEPENDS ${genie_preview_files} "${CMAKE_SOURCE_DIR}/cmake/bundle2header.cmake"
  COMMENT "Embedding genie preview art"
  VERBATIM)
target_sources(genie_core PRIVATE ${genie_preview_header})
endif()

# Video playback (spec/16_video/DESIGN.md): Ogg Theora video + Vorbis audio,
# decoded by the extern/ogg, extern/vorbis and extern/theora submodules
# (cmake/XiphVideo.cmake). Always built, the browser included.
# video_manager.hpp is pimpl'd and ogg_video_decoder.hpp exposes no Xiph type,
# so only video/ogg_video_decoder.cpp includes the codec headers.
target_sources(genie_core PRIVATE
  video/ogg_video_decoder.hpp
  video/ogg_video_decoder.cpp
  video/video_manager.hpp
  video/video_manager.cpp
)
target_link_libraries(genie_core PRIVATE genie_theora Vorbis::vorbis Ogg::ogg)

# ── Player-only build (GENIE_PLAYER_ONLY) ───────────────────────────────────
# genie_core without the editor, the player overlay and the build tools:
# every editor/ source is dropped except editor_icons.cpp, whose class
# attributes the components declare (its PNGs are compiled out).
if(GENIE_PLAYER_ONLY)
  get_target_property(genie_player_sources genie_core SOURCES)
  list(FILTER genie_player_sources EXCLUDE REGEX
      "editor/|imgui/thumbnail_generator|imgui/timeline_renderer|imgui/memory_bar|imgui/asset_preview|imgui/media_preview|imgui/string_table_editor|imgui/sprite_pivot_editor|imgui/atlas_coverage_map|imgui/tileset_editor|imgui/scene_preview_cache|imgui/world_view|imgui/viewport_editor|imgui/viewport_interact|imgui/scene_gizmos|imgui/shape_gizmo|imgui/scene_overlays|imgui/grid_gizmo|imgui/tile_tools|imgui/block_tool|imgui/building_tool|imgui/sketch_overlay|imgui/curve_overlay|particle/curve_editor_element|packaging/package_builder\\.")
  set_property(TARGET genie_core PROPERTY SOURCES ${genie_player_sources})
  target_sources(genie_core PRIVATE
    editor/editor_icons.cpp
    player/player_shell.hpp
    player/player_shell.cpp
    # Runtime code the toolchain library otherwise provides.
    animation/animation_data.hpp
    animation/animation_data.cpp
    render/post_shader_prelude.hpp
    render/post_shader_prelude.cpp
    render/sprite_shader_prelude.hpp
    render/sprite_shader_prelude.cpp
  )
  target_compile_definitions(genie_core PUBLIC GENIE_PLAYER_ONLY)
endif()

if(NOT GENIE_PLAYER_ONLY)
# ── genie_mcp — MCP server for AI-agent control of the editor ────────────────
#
# spec/22_mcp_server/DESIGN.md. The protocol, tools and JSON bridge always
# build; the localhost HTTP transport needs civetweb (built by wish except on
# Android/Emscripten). nlohmann_json comes from bison's vendored copy, whose
# header-only include directory is used directly.
add_library(genie_mcp STATIC
  mcp/mcp_json.hpp
  mcp/field_json.hpp
  mcp/field_json.cpp
  mcp/tool_registry.hpp
  mcp/tool_registry.cpp
  mcp/tool_helpers.hpp
  mcp/tool_helpers.cpp
  mcp/tools_read.cpp
  mcp/tools_write.cpp
  mcp/tools_batch.cpp
  mcp/tools_prefab.cpp
  mcp/tools_tilemap.cpp
  mcp/tools_sketch.cpp
  mcp/tools_postfx.cpp
  mcp/tools_packages.cpp
  mcp/tools_perf.cpp
  mcp/tools_input.cpp
  mcp/tools_screenshot.cpp
  mcp/tools_scripts.cpp
  mcp/tools_project.cpp
  mcp/tools_strings.cpp
  mcp/tools_world.cpp
  mcp/tools_metadata.cpp
  mcp/mcp_service.hpp
  mcp/mcp_service.cpp
  mcp/mcp_http.cpp
)
target_include_directories(genie_mcp PUBLIC
  ${CMAKE_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include
)
target_link_libraries(genie_mcp PUBLIC genie_core)
# get_asset_preview decodes images with stb_image (implementation lives in genie_core's deps).
target_link_libraries(genie_mcp PRIVATE stb_image)
if(TARGET civetweb-c-library)
  target_link_libraries(genie_mcp PRIVATE civetweb-c-library)
  target_include_directories(genie_mcp PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/civetweb/include)
  target_compile_definitions(genie_mcp PRIVATE GENIE_MCP_HTTP)
endif()
endif()

# ── genie_server — engine server (wish::server + genie::context) ─────────────
#
# The server half of a genie application: owns the renderer and every
# session's genie::context. Connected to a genie_client over any bison
# transport -- the genie app uses memory_transport (app/main.cpp).
add_library(genie_server STATIC
  server/genie_server.hpp
  server/genie_server.cpp
)
target_include_directories(genie_server PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_server PUBLIC wish_server genie_core)
if(NOT GENIE_PLAYER_ONLY)
  target_link_libraries(genie_server PUBLIC genie_mcp)
endif()

# ── genie_client — application client (wish::client + manager lookup) ───────
#
# The client half of a genie application: application logic driving a
# genie_server purely through RMI. Links only wish_client (no renderer, no
# engine sources), like any other wish client.
add_library(genie_client STATIC
  client/genie_client.hpp
  client/genie_client.cpp
)
target_include_directories(genie_client PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_client PUBLIC wish_client)

# ── genie_extensions — projects' own C++ code (spec/41_project_extensions) ──
include(${CMAKE_SOURCE_DIR}/cmake/Extensions.cmake)
genie_setup_extensions()
# tests/ (a sibling directory) adds each extension's own tests.
set(GENIE_EXTENSION_DIRS "${GENIE_EXTENSION_DIRS}" PARENT_SCOPE)

# ── Precompiled headers (GENIE_ENABLE_PCH) ──────────────────────────────────
# pch.hpp: standard library and bison. pch_engine.hpp: plus the wish/json
# headers most engine files include.
if(GENIE_ENABLE_PCH AND COMMAND target_precompile_headers)
  set(genie_pch_targets wish_server genie_core genie_server)
  if(NOT GENIE_PLAYER_ONLY)
    target_precompile_headers(genie_toolchains PRIVATE
        ${CMAKE_SOURCE_DIR}/src/pch.hpp)
    list(APPEND genie_pch_targets genie_mcp)
  endif()
  foreach(target IN LISTS genie_pch_targets)
    target_precompile_headers(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/src/pch_engine.hpp)
  endforeach()
  # wish_server and genie_server need json's include path for the header.
  foreach(target wish_server genie_server)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/include)
  endforeach()
  # Third-party sources configure their headers with macros before including
  # them, so they are compiled without the precompiled header.
  get_target_property(genie_core_sources genie_core SOURCES)
  list(FILTER genie_core_sources INCLUDE REGEX "imgui_impl_|stb_image")
  if(genie_core_sources)
    set_source_files_properties(${genie_core_sources}
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  endif()
endif()

# ── genie_engine — convenience interface target (server + client) ────────────
add_library(genie_engine INTERFACE)
target_link_libraries(genie_engine INTERFACE genie_core genie_server genie_client)
