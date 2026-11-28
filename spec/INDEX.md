# Specification index

One row per project. Add a row when you create a project folder; update
the status and topics as it progresses. See "spec/" in `CLAUDE.md`.

Projects 01-19 were reorganized from the former root `DESIGN.md`/`PLAN.md`/
`MIGRATION_PLAN.md` and the per-directory `src/<dir>/DESIGN.md` files. Each
subsystem folder's `DESIGN.md` is the living design of that subsystem: later
work on it updates that document (or, for a large change, starts a new
project that links to it). Only some implemented projects have a `PLAN.md`.

| Project | Status | Summary | Topics |
|---|---|---|---|
| [01_core_architecture](01_core_architecture/) | Implemented | What genie is, the project-wide architectural decisions, core abstractions, render-mode parity policy, build layout; Iteration 1 plan (rendering core). | architecture, decisions, `genie::config`, CMake layout, bison/wish prerequisites |
| [02_math](02_math/) | Implemented | 2D math library, SIMD batch ops, vector/color types and `bison::dynamic` field bridging. | `src/math`, vec2, color, field adaptors, SIMD, random, curves |
| [03_assets](03_assets/) | Implemented | Asset base class, async `asset_manager`, texture/material/font/shader/atlas/sound/video assets. | `src/assets`, asset loading, materials, fonts, atlases |
| [04_scene_graph](04_scene_graph/) | Implemented | Scene graph core: `component`/`object`/`layer`/`scene`, save/load, component index. | `src/scene`, components, serialization, quad-tree index |
| [05_server](05_server/) | Implemented | `genie::context`, `genie::server`/`genie::client`, editor event pump, object refs over RMI, class registration, host-application C ABI. | `src/server`, `src/client`, RMI, C ABI, bindings, sessions |
| [06_viewport](06_viewport/) | Implemented | The `Viewport` UI element registered into wish. | `src/ui`, Viewport, render_mode, wish integration |
| [07_rendering](07_rendering/) | Implemented | Forward and deferred pipelines, culling, batching, text overlay, material shaders, SDL3 GPU/GL and WebGL2 backends, automation readback. | `src/render`, `src/imgui`, deferred, G-buffer, backends, batching |
| [08_events](08_events/) | Implemented | Channel-based pub/sub event system. | `src/events`, channels, dispatch |
| [09_editor](09_editor/) | Implemented | Editor: Hierarchy, Inspector, transform gizmo, Asset window (rebuild, asset selection), Log panel, reparenting, click-to-select, component icons. | `src/editor`, commands, undo, gizmo, drag-and-drop |
| [10_audio](10_audio/) | Implemented, known limitations open | miniaudio-backed playback, spatialization, music crossfade. | `src/audio`, miniaudio, audio components |
| [11_physics](11_physics/) | Implemented, known limitations open | Box2D-backed rigid bodies, collisions and trigger volumes. | `src/physics`, box2d, rigidbody, triggers |
| [12_input](12_input/) | Implemented, known limitations open | Action-map input system over SDL and web devices, gestures. | `src/input`, action maps, gamepad, touch, web input |
| [13_asset_toolchains](13_asset_toolchains/) | Implemented | Build-time asset baking pipeline (shaders, texture atlases, materials, fonts). | `src/toolchains`, `tools/asset_processor`, glslc, atlases |
| [14_animation](14_animation/) | Implemented | Texture-atlas sprite animation on an animated mesh component. | `src/animation`, animated mesh, atlases |
| [15_coroutines](15_coroutines/) | Implemented | Coroutines for multi-frame game logic. | `src/scripting`, coroutine_manager |
| [16_video](16_video/) | Implemented | FFmpeg-backed video playback onto a mesh. | `src/video`, FFmpeg, video_component |
| [17_navigation](17_navigation/) | Implemented | Navigation grid baking and A* pathfinding, nav mesh editor window. | `src/navigation`, nav_grid, pathfinding |
| [18_architecture_migration](18_architecture_migration/) | Implemented; steps 8-10 later reversed (see 05) | Plan only: bring the code in line with 01's architectural decisions (vector fields, renderer scope, bison-reachable API, C ABI). | migration, vector fields, C ABI, RMI |
| [19_particles](19_particles/) | Implemented (milestones a-g), known limitation open | Particle system: emitters, attractors, force fields, collision, curves, rendering. | `src/particle`, emitters, curves, curve editor |
| [20_webassembly](20_webassembly/) | Implemented | Compile the whole genie app to WebAssembly (Emscripten + pthreads), rendering via a GLES 3.0 profile of `sdl3_gl_renderer`. | Emscripten, wasm, WebGL2, pthreads, `app/main.cpp`, `src/render/sdl3_gl_renderer`, CMake presets, bison/wish carve-outs |
| [21_editor_ux](21_editor_ux/) | Implemented (see DESIGN section 14 for deferred items) | Godot/Unity-style editor UX: EditorShell with docked default layout, menus/toolbars/shortcuts, TreeNode-based Hierarchy, collapsible Inspector with vector/angle/color editors, wrapping Assets panel, genie Material Symbols icon set, dark theme, play mode; camera component, Game view and GameShell, JSON create templates, hierarchy reordering (section 15). | `src/editor` (editor_shell, game_shell, object_templates, editor_icons), `src/scene/camera_component`, `src/imgui` (theme, Viewport fill, play-mode tick gating), `resources/embedded/icons`, `tools/icons`, wish TreeNode/ObjectInspector/DragFloatN/WrapLayout/dockspace header changes |
| [22_mcp_server](22_mcp_server/) | Implemented (screenshot, stdio and scene resource deferred) | In-process MCP server so AI agents can query editor state (hierarchy, assets, class schemas, properties) and act on it; every action is an undoable editor command, batched actions are one undo step. | `src/mcp` (new), `src/editor` (group command, revision, create_scene/material commands), `src/server` (service start/stop), `app/main.cpp` flags, civetweb, nlohmann_json, `docs/mcp.md` |
| [23_scripting](23_scripting/) | Implemented (editor script panel, MCP script tools deferred; DESIGN section 15) | Unity-style sandboxed Python (PocketPy) game scripts: `ScriptAsset`, multi-slot `ScriptComponent`, per-session `script_manager` with lifecycle/physics/input/pointer event routing, generator coroutines, and automatic exposure of engine objects to scripts via bison reflection (`Scriptable` attributes); runs in wasm. | `src/scripting` (script_vm, script_bridge, script_runtime, script_manager, pocketpy hooks/sandbox, genie_module.py), `src/assets/script_asset`, `src/scene/script_component`, `src/toolchains/script_toolchain`, `extern/pocketpy`, `src/imgui` tick order and pointer events, editor Inspector/Assets, `app/demo_client.cpp`, `assets/scripts/demo` |
| [24_prefabs](24_prefabs/) | Implemented (Inspector per-field override markers wait on a wish hook; variants deferred) | Unity-style prefabs: `.prefab` JSON assets, linked instances with explicit per-instance overrides (fields, added/removed components, added objects), in-place sync and apply/revert, nested prefabs, prefab edit mode, script/RMI/MCP instantiation. | `src/scene` (field_codec, prefab_codec, prefab_instance_component, prefab_links, object `"prefab_node"`), `src/assets/prefab_asset`, `asset_manager::load_sync`, `src/server/prefab_manager`, `scene_manager` load hook, `src/editor` (prefab_commands, prefab_mode, override tracking in editor_command, Hierarchy/Inspector/Assets/Create menu/EditorShell), `src/scripting` (`genie.scene.instantiate`), `src/mcp/tools_prefab`, `docs/prefabs.md` |
