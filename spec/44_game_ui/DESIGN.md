# 44_game_ui — game UI components and localization

## 1. Purpose and scope

genie has no in-game UI toolkit today. A HUD or a menu is built from plain
`SpriteComponent` sprites and `TextComponent` labels on a `"screen_space"`
layer (the demo's `text_ui.scene`), and every button needs a script that
reacts to `on_click` and swaps images. Each game re-implements hover and
pressed states, focus for gamepads, scrolling, sliders and layout that
copes with any window size.

This project adds a set of **UI components**: ready-made, data-driven
widgets that a designer puts together in the editor (or that a prefab
holds) and that work **without custom logic**. A button changes images and
plays a sound when used, a slider changes the music volume, a "Back" button
closes the current menu panel, a label shows its text in the player's
language. Scripts can still listen to and drive every widget, but a
typical title screen, pause menu, options menu or HUD needs none.

It also brings **internationalization (i18n) and localization (l10n)** to
genie's game content by reusing wish's translation system
(`extern/wish/docs/i18n.md`, `extern/wish/src/i18n/translations.hpp`).

In scope:

- UI foundations: a canvas, a rect transform with anchors, automatic
  layout, clipping, a menu panel stack, focus and gamepad/keyboard
  navigation, input routing that stops UI clicks reaching the world.
- Visual building blocks: nine-slice and tiled sprites, fill (progress,
  cooldown) sprites, text alignment and overflow.
- Widgets: button, toggle, toggle group (radio buttons, tabs), selector,
  slider, scrollbar, scroll view, progress bar, dropdown, text input,
  tooltip, input prompt.
- Behaviour: script handlers for widget events, and value
  bindings to settings and game state.
- Localization: string tables in wish's `.lang` format, baked to binary,
  runtime language switching, arguments and plurals, per-language fonts and
  assets, pseudo-localization, editor and build checks.

Out of scope (section 12): right-to-left and complex-script shaping,
virtualized lists for thousands of rows, a separate style/theme asset,
split-screen canvases, an on-screen keyboard, rich text markup.

Builds on:

- `spec/01_core_architecture/DESIGN.md` -- one render path, everything is a
  bison object reachable over RMI.
- `spec/04_scene_graph/DESIGN.md` -- objects, components, hot field cache.
- `spec/07_rendering/DESIGN.md`, `spec/28_unified_deferred_rendering/DESIGN.md`
  -- the deferred geometry pass, batching, picking.
- `spec/25_camera_parallax/DESIGN.md` section 3.4 -- screen-space layers.
- `spec/27_sprite_sorting/DESIGN.md` -- `Index` sort mode (hierarchy order).
- `spec/34_post_processing/DESIGN.md` sections 3.8-3.9 -- text as geometry,
  overlay layers drawn after post-processing (the HUD).
- `spec/42_sprite_surface/DESIGN.md` -- the single sprite surface on
  `SpriteComponent`.
- `spec/08_events/DESIGN.md`, `spec/12_input/DESIGN.md`,
  `spec/23_scripting/DESIGN.md` -- events, action maps, script routing.
- `spec/24_prefabs/DESIGN.md` -- prefabs are how widgets are skinned and
  reused.
- `spec/36_asset_packages/DESIGN.md`, `spec/40_binary_baked_assets/DESIGN.md`
  -- packages, the virtual file system, binary baked resources.
- `spec/43_persistence/DESIGN.md` -- save slots; player settings live in
  a separate engine settings store (section 8.2).

## 2. Design goals

1. **Little code for common UI.** Menus, options screens and HUDs are built
   from components, prefabs and bindings; what a widget does is script code.
2. **Scene objects, not a second UI system.** Widgets are components on
   ordinary objects, so the editor (Hierarchy, Inspector, undo, prefabs),
   save/load, scripts, MCP and the renderer already handle them.
3. **Art-driven look.** Every visual is a sprite or text from the game's
   own atlases and fonts; the look comes from prefabs, not from a fixed
   widget style.
4. **Any resolution and aspect.** Anchors and layout keep a UI correct at
   16:9, 21:9, 4:3, portrait and with notches.
5. **Mouse, touch, keyboard and gamepad** all drive every widget.
6. **Localizable by default.** Any visible string can be a key; changing
   the language updates the UI live; layout absorbs longer translations.
7. **Cheap when idle.** No per-frame cost for widgets that do not change:
   layout is dirty-flagged, bindings compare a cached value.

## 3. Key decisions

### 3.1 Widgets are scene components, not wish UI elements

Chosen: game UI is a tree of `object`s on a screen-space layer (or a world
layer, for in-world UI), with UI components next to the existing
`SpriteComponent`/`TextComponent`/`PoseComponent`.

Rejected: building game UI from wish's ImGui-backed `ui_element`s
(`extern/wish/docs/ui-elements.md`). wish widgets are drawn by ImGui after
the scene, outside the deferred pipeline, so they cannot be lit, sorted
with sprites, post-processed or captured by `--screenshot` the same way;
they are styled by an ImGui theme rather than the game's art; and they are
not scene content, so they would not be saved in scenes, held by prefabs,
edited in the Hierarchy or reached by scripts through `genie.Ref`. wish
widgets stay the toolkit of the **editor** and of debug overlays.

### 3.2 Reuse wish's i18n format and translation code

Chosen: game strings use exactly wish's conventions: a string whose whole
value starts with `$$` is a key, `.lang` files hold `KEY = value` lines,
`{0}`, `{1}` placeholders, `\n` escapes, English fallback, a missing key
shows as its bare name. genie links `wish::translation_map`,
`parse_translations()`, `translate_text()`, `format_text()`,
`make_message()` and `is_valid_language_code()` (all client-safe, no
server dependency) instead of writing its own. A genie session's language
**is** the session's `wish::context::language()` (`genie::context` derives
from `wish::context`), so `--lang`, `set_language` over RMI and the
bindings already set it.

What genie adds on top (wish has no need for it):

- **Where tables come from.** wish's `context::translations_for()` reads
  `res/<module>/i18n/*.lang` from the session sandbox. Game strings live in
  the project's `assets/i18n/` and ship in packages through the virtual
  file system, so a per-session `localization_manager` (section 7) loads
  them; it still builds ordinary `wish::translation_map`s.
- **Baked binary tables.** Sources stay `.lang` text; the `strings`
  toolchain bakes each language to a binary bison `StringTable` resource,
  per `CLAUDE.md`'s asset-format rule (section 7.2).
- **Live switching.** wish only translates UI built after a language
  change. Games switch language from an options menu, so text components
  keep their key and re-resolve when the language changes (section 7.4).
- **Plurals, per-language fonts and assets, pseudo-localization**
  (sections 7.5-7.8).

wish's `&` access-key marker is **not** interpreted in game text: game
widgets navigate by focus, not access keys. A `&` shows as itself.

### 3.3 Nine-slice is a draw mode of `SpriteComponent`

Chosen: `SpriteComponent` gains `"draw_mode"` = `Simple` (today) /
`Sliced` / `Tiled`, with slice borders read from the atlas image (set in
the atlas source) and overridable per component. The editor's Create menu
offers it as **UI > Panel (9-slice)**.

Rejected: a separate `NineSliceComponent`. spec 42 made `SpriteComponent`
the single sprite surface (image, tint, emissive, shader, normal maps); a
second component would have to duplicate all of it or lose it. As a draw
mode, nine-slice also works for world sprites (resizable platforms, signs,
speech bubbles), is lit and normal-mapped, and needs no new render path:
the nine pieces are nine mesh cells of the existing geometry pass.

### 3.4 Prefabs are the skin, not a style asset

Chosen: a game's "Button" is a prefab (a `UiButtonComponent` plus its
images, label and sounds); variants are nested prefabs or per-instance
overrides (spec 24). Restyling every button is editing one prefab.

Rejected for now: a `.uistyle` theme asset that widgets look up. Prefabs
already give shared defaults with overrides, editor support and undo; a
theme would be a second, competing mechanism. Section 12 keeps it as a
possible later addition for runtime theme switching.

### 3.5 One input path: UI first, then the world

Chosen: a per-session `ui_manager` hit-tests canvases **before** the
existing world pointer picking (`publish_pointer_events()`, spec 23
section 8.6). A pointer event over a UI element that receives input (any
interactable, or a rect with `"blocks_input"`) is consumed: the world never
sees the click. Gamepad and keyboard navigation run through action-map
channels (section 6.3), so they are rebindable like any other action.

Rejected: making widgets ordinary pointer-picking candidates with script
callbacks. World picking is alpha-aware and per sort cell; UI needs
rectangle hit tests with clipping, input blocking by panels, drag capture
(sliders, scroll views) and focus, none of which world picking has.

### 3.6 Clipping by scissor rectangles

Chosen: `UiMaskComponent` clips its subtree to its rect with a scissor
rectangle per draw run (axis-aligned, in screen pixels). Nested masks
intersect.

Rejected: stencil masks of arbitrary shape. The unified pipeline has no
depth/stencil buffer (spec 28) and adding one for UI is not worth it;
scroll views, the main use, are rectangular. A rotated mask clips to its
screen-space bounding box (documented limitation).

### 3.7 Layout writes the existing fields

Chosen: `UiRectComponent` computes each element's position and size and
**writes** them into `PoseComponent::"position"` and the
`"width"`/`"height"` of the object's `SpriteComponent`/`TextComponent`. The
renderer, picking and every existing tool keep reading those fields; the
Inspector greys them with a "Driven by UI layout" tooltip (wish's
inspector has no per-field read-only flag, so an edit is still possible
and the next layout pass overwrites it).

Rejected: a separate UI transform that the renderer reads. It would fork
every consumer of `pose_component` (culling, sorting, picking, gizmo,
physics, audio) for one feature.

## 4. Architecture overview

```
 screen-space layer "UI" (sort_mode Index, optionally after_post_processing)
 └── object "HUD"            UiCanvasComponent, UiRectComponent
     ├── object "Health"     UiRectComponent, SpriteComponent(Sliced),
     │                       UiProgressBarComponent ─binding─> global:Player...
     └── object "PauseMenu"  UiRectComponent, UiPanelComponent(modal),
         │                   SpriteComponent(Sliced)  ← 9-slice background
         ├── object "Layout" UiRectComponent, UiLayoutComponent(Vertical)
         │   ├── "Resume"    UiButtonComponent (prefab) ─script─> close_panel()
         │   ├── "Music"     UiSliderComponent ─binding─> settings:audio.music
         │   └── "Language"  UiSelectorComponent ─script─> set_language(value)
         └── object "Title"  UiRectComponent, TextComponent("$$PAUSE_TITLE")

 per session:
   ui_manager            canvases, layout pass, hit test, focus, panel stack,
                         widget state machines, events, bindings, tooltips
   localization_manager  current language, StringTables, fonts/asset overrides
```

Frame order inside `genie::update_session()` (`src/server/session_tick.cpp`) (spec 23 section
8.2), additions in bold:

1. Input sampling (`input_manager`), **`ui_manager::process_input()`**
   (pointer hit test, drag capture, navigation channels; consumed pointer
   events are removed before world picking).
2. World pointer picking and script input routing (unchanged).
3. Scripts, coroutines, animation, physics (unchanged).
4. **`ui_manager::update()`**: bindings pull, widget animations
   (transitions, scroll inertia), tooltips.
5. Rendering. `render_viewport_deferred()` runs the **layout pass**
   (`ui_manager::layout()`) once the game camera is resolved and before
   culling, since only the renderer knows the view size and zoom and has
   the fonts to measure text; the geometry pass adds draw modes, fill and
   clip rectangles. The scene view reuses the last game view's layout, so
   editing shows the UI as the game lays it out.

All UI state is per session (`ui_manager`, `localization_manager` live in
`genie::context` like the other managers). UI objects are local: they are
never replicated (a `NetworkComponent` on a canvas is ignored with a
warning).

## 5. Foundations

### 5.1 `UiCanvasComponent` (`"UiCanvasComponent"`)

The root of a UI tree. Every `UiRectComponent` belongs to the nearest
ancestor canvas; a rect without a canvas ancestor, or below an object
without a `UiRectComponent`, is not laid out. A canvas inside another
canvas is not a root (it is laid out as an element when it has a rect).

| Field | Type | Default | Notes |
|---|---|---|---|
| `"render_mode"` | key | `Screen` | `Screen`: the canvas rect is the visible view of its screen-space layer and follows the window. `World`: the canvas has a fixed size in world units on a world layer (health bars, signs, in-world terminals). |
| `"scale_mode"` | key | `ReferenceResolution` | `ConstantLayerUnits` (layer units as they are, i.e. the camera zoom of spec 25 section 6.7), `ReferenceResolution`, `ConstantPixels` (one unit = one window pixel, times `"scale"`). |
| `"reference_resolution"` | `vec2` | `(1280, 720)` | Design size for `ReferenceResolution`. |
| `"match"` | `float` | `0.5` | `0` = match width, `1` = match height, between = logarithmic blend (Unity's `CanvasScaler`). |
| `"scale"` | `float` | `1` | Extra factor, multiplied by the player's `ui.scale` setting (accessibility). |
| `"size"` | `vec2` | `(0, 0)` | `World` mode only: canvas size in world units. |
| `"respect_safe_area"` | `bool` | `true` | Shrink the root rect to the window's safe area (`SDL_GetWindowSafeArea`), for notches and TV overscan. |
| `"sort_offset"` | `int32_t` | `0` | Orders canvases on the same layer for input (higher first). |
| `"navigation"` | `bool` | `true` | Whether this canvas takes gamepad/keyboard focus. |

The canvas owns its object's pose: in `Screen` mode it sets the pose
`"scale"` to the computed scale factor and the position to the view centre
(the origin of a screen-space layer, the camera on a world layer), so
children are authored in reference units. The view is the game viewport
(not the window: a padded game window gives a slightly smaller view).
Screen-space UI layers should use `sort_mode` `Index`, so elements draw in
hierarchy order (the default `Depth` orders equal depths by object id).
The safe area arrives as `ui_viewport::safe_insets`: in the player
(GameShell, whose game view is the whole window, `context::owns_window`)
the renderer converts `SDL_GetWindowSafeArea`
(`deferred_capable_renderer::window_safe_area()`) into insets of the game
view in render pixels; the editor's Game view gets none.

### 5.2 `UiRectComponent` (`"UiRectComponent"`)

Unity-style rect transform. Positions are in the parent rect's units, `+y`
down (matching `SpriteComponent::"pivot"`).

| Field | Type | Default | Notes |
|---|---|---|---|
| `"anchor_min"`, `"anchor_max"` | `vec2` | `(0.5, 0.5)` | Normalized points of the parent rect. Equal anchors: fixed size at a point; different anchors on an axis: the element stretches on that axis. |
| `"offset_min"`, `"offset_max"` | `vec2` | `(-50, -15)`, `(50, 15)` | Edges relative to the anchors. |
| `"pivot"` | `vec2` | `(0.5, 0.5)` | Point that sits at the anchored position; rotation/scale pivot. |
| `"size_mode_x"`, `"size_mode_y"` | key | `Fixed` | `Fixed` (from offsets/anchors), `Content` (preferred size of the element: text extent, image native size, or a layout's children), `Parent` (controlled by the parent's `UiLayoutComponent`). |
| `"min_size"`, `"preferred_size"`, `"flexible"` | `vec2` | `(0,0)`, `(-1,-1)`, `(0,0)` | Layout hints read by a parent layout (`-1` = use content). |
| `"ignore_layout"` | `bool` | `false` | A parent layout skips this child (badges, overlays). |
| `"blocks_input"` | `bool` | `false` | Consumes pointer input over its rect even when not interactable (backgrounds, modal shades). |
| `"margin"` | `vec4` | `0` | Space a parent layout leaves around it. |

Written by the layout pass (never by hand while the rect exists): the
object's `PoseComponent::"position"`, and `"width"`/`"height"` of its
`SpriteComponent` and `TextComponent` plus their `"pivot"`. Rotation and
scale on the pose stay author-controlled and do not affect layout (like
Unity), so a "pop" scale animation on a button never re-flows its
siblings.

The Inspector shows an **anchor preset** combo (the 16 corner, edge,
centre and stretch presets of `ui::anchor_presets()`); picking one
rebases the offsets so the element's edges stay put
(`ui::rebase_anchors`) and keeps the pivot. The Rect tool shows the
anchors and edge handles (section 11).

### 5.3 Layout

`UiLayoutComponent` (`"UiLayoutComponent"`) arranges its object's direct
children that have a `UiRectComponent` and no `"ignore_layout"`.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"layout"` | key | `Vertical` | `Horizontal`, `Vertical`, `Grid`. |
| `"padding"` | `vec4` | `0` | left, top, right, bottom. |
| `"spacing"` | `vec2` | `(0, 0)` | |
| `"child_alignment"` | key | `TopLeft` | Nine positions. |
| `"control_child_width"`, `"control_child_height"` | `bool` | `true`, `false` | Set child sizes from their min/preferred/flexible. |
| `"expand_width"`, `"expand_height"` | `bool` | `false` | Distribute extra space by `"flexible"`. |
| `"reverse"` | `bool` | `false` | Right-to-left or bottom-to-top order. |
| `"grid_cell_size"` | `vec2` | `(100, 100)` | `Grid`. |
| `"grid_constraint"` | key | `Flexible` | `Flexible`, `FixedColumns`, `FixedRows`. |
| `"grid_count"` | `int32_t` | `2` | Columns or rows for the fixed constraints. |

The layout pass walks every canvas each frame, top-down, assigning rects;
a `Content` size is computed when it is needed (text measured with
`text::measure_text()` through the renderer's fonts and the current
translation, images from the atlas pixel size that `sync_image_pivots()`
pushes, layouts from their children). It writes only values that changed
and re-indexes only those objects, so a clean canvas costs one walk and no
writes (`ui_manager::last_stats()`). Dirty flags were dropped: every
input -- rect fields, children, text, translation, image, visibility,
view size, `ui.scale` -- is then picked up the next frame without
tracking each source.

Hidden objects (`object` visibility off) take no space, so showing and
hiding an optional row re-flows the list.

### 5.4 `UiMaskComponent` (`"UiMaskComponent"`)

Clips its object's descendants (drawing **and** hit testing) to its rect;
the mask's own object (its background, its frame) is not clipped.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"padding"` | `vec4` | `0` | Shrinks the clip rectangle. |
| `"enabled"` | `bool` | `true` | |

Rendering (section 9.3): each draw cell carries the intersection of its
ancestor masks' screen rectangles; the geometry pass sets a scissor
rectangle and starts a new draw run when it changes. Cells entirely
outside their clip rectangle are culled. A mask does not clip lights,
particles' world simulation, or text in another layer.

### 5.5 `UiPanelComponent` (`"UiPanelComponent"`): menus without code

A panel is a screen or popup of a menu (main menu, options, pause,
confirmation dialog). The `ui_manager` keeps a **panel stack** per canvas.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"open_on_start"` | `bool` | `false` | Pushed when the scene starts. Panels not open are hidden. |
| `"modal"` | `bool` | `false` | Blocks pointer input to everything below it on the canvas and to the world; traps focus inside it. |
| `"close_on_back"` | `bool` | `true` | The `ui_cancel` action pops it, except in the frame that opened a panel: the same key may open it. |
| `"hide_below"` | `bool` | `true` | Hide the panel underneath while this one is open (screen-style); `false` for popups over the previous panel. |
| `"default_focus"` | object ref | none | Widget focused when the panel opens; first interactable if none. |
| `"remember_focus"` | `bool` | `true` | Returning to this panel restores its last focused widget. |
| `"transition"` | key | `None` | `None`, `Fade`, `Scale`, `SlideLeft`, `SlideRight`, `SlideUp`, `SlideDown`, `Animation` (plays `"open"`/`"close"` on its `AnimationComponent`, spec 37). |
| `"transition_time"` | `float` | `0.15` | Seconds, unscaled time (menus work while the game is paused). |
| `"pause_game"` | `bool` | `false` | While open, the session's game time scale is 0 (section 9.5; UI runs on unscaled time). |
| `"open_sound"`, `"close_sound"` | asset path | `""` | |

The stacks, like all of `ui_manager`'s state about a scene, are kept while that
scene is loaded and dropped (resuming a paused game) once it is unloaded.

Methods (`Scriptable`): `open()`, `close()`, `is_open()`. Events:
`ui_panel_opened`, `ui_panel_closed`. Opening a panel that is already in the
stack pops back to it.

### 5.6 Focus and navigation

Exactly one widget per canvas has **focus** when the player uses a gamepad
or keyboard. Focus is shown by the widget's `Selected` state (section 6.1)
and moved by the `ui_navigate` action (an `axis2d`), confirmed with
`ui_submit`, cancelled with `ui_cancel`, and paged with `ui_page_prev` /
`ui_page_next` (shoulder buttons: tabs, selectors).

- **Default actions.** The engine ships a built-in `UI` action map
  (arrows/WASD, Enter/Space, Escape, Tab/Shift+Tab, D-pad, left stick,
  south/east buttons, shoulders) enabled whenever a canvas with navigation
  is active. A project overrides it by declaring its own map named `UI` in
  `genie.project`'s `"input_maps"` (spec 12). Holding a direction repeats
  after 0.4 s every 0.1 s.
- **Automatic navigation.** The next widget in a direction is the nearest
  interactable whose rect centre lies in a 90-degree cone in that
  direction, scored by distance plus 2x perpendicular offset (Unity's
  automatic mode). Widgets in a hidden, clipped-away or covered (below a
  modal) part of the canvas are skipped.
- **Explicit navigation.** `"nav_up"`, `"nav_down"`, `"nav_left"`,
  `"nav_right"` object refs on the interactable override a direction;
  `"nav_mode"` = `Automatic`, `Explicit`, `Horizontal`, `Vertical`, `None`.
- **Pointer and focus.** Moving the mouse or touching hides the focus
  highlight (no `Selected` state) until the next navigation input; the
  last focused widget is remembered. A scroll view scrolls to keep the
  focused widget visible (section 6.8).
- **Widgets that use directions.** A focused slider or selector consumes
  left/right (horizontal) itself; up/down still move focus.

Implementation notes (step 9):

- **Focus scope.** `ui_manager` keeps one focused widget per session: the
  scope is the front-most canvas with `"navigation"` on that has
  focusable widgets, narrowed to its top open panel when it has one
  (popups too, modal or not). Leaving the scope moves the focus to the
  scope's default (the panel's `"default_focus"`, else the first
  interactable in tree order). The first direction press after pointer
  use only shows the focus. `nav_mode` `None` widgets are never focused.
- **Actions.** `ui_navigate` (axis2d, 0.5 deflection), `ui_submit`,
  `ui_cancel`, `ui_page_prev`, `ui_page_next` and `ui_focus_next` (Tab).
  The input map has no modifier chords, so Shift+Tab is not bound. The
  built-in map is installed and enabled when the session starts
  (`install_builtin_ui_action_map()`); a project map named `UI` loaded
  later replaces it by name and stays enabled. Gameplay HUDs whose
  buttons should not take focus set the canvas's `"navigation"` off.
- **Panels.** A panel first seen by `ui_manager` (scene start, a spawned
  prefab) is hidden unless `"open_on_start"`. `open()`/`close()` on the
  component and `genie.ui.open/close/back` are requests applied on the
  next UI pass; `OpenPanel`, `ClosePanel` (no target: the widget's own
  panel) and `Back` actions apply at once. Transitions run on the
  unscaled frame time: `Fade` multiplies the alpha of every mesh and text
  below the panel, `Scale` scales the panel's pose from 0, `Slide*` offsets
  its laid-out position by one canvas width or height. `Animation` plays
  the clip, which follows the game time scale like every animation, and
  hides a closing panel after `"transition_time"`.

### 5.7 Input routing

`ui_manager::process_input()` runs before world picking:

1. Convert the pointer to each canvas's coordinates (layer view, spec 25),
   front canvas first (overlay layers, then layer `"order"`, then
   `"sort_offset"`).
2. Hit-test UI rects top-most first (reverse draw order), skipping rects
   clipped by masks, hidden objects and anything below an open modal.
3. A hit on an interactable or a `"blocks_input"` rect consumes the event
   and it is removed from the pointer events world picking sees. A press
   captures the pointer for that widget until release (drags never leak
   to the world or to another widget).
4. Touch: a press becomes a click only if it moved less than
   `ui.drag_threshold` (default 10 reference units) before release; past
   it, the nearest scroll view ancestor takes the drag (so lists of buttons
   scroll on phones).

## 6. Widgets

### 6.1 Common interactable behaviour

Every widget below embeds the same **interactable** fields and state
machine (a shared C++ base, `ui_interactable`, so the field set is
identical):

| Field | Type | Default | Notes |
|---|---|---|---|
| `"interactable"` | `bool` | `true` | `false` = `Disabled` state, no input, skipped by navigation. A disabled panel ancestor disables its subtree. |
| `"target"` | object ref | self | Object whose look changes with the state. |
| `"transition"` | key | `SpriteSwap` | `None`, `ColorTint`, `SpriteSwap`, `Animation`. |
| `"normal_image"`, `"hover_image"`, `"pressed_image"`, `"selected_image"`, `"disabled_image"` | image path | `""` | `SpriteSwap`; an empty state falls back to `normal_image`. Written to the target's `SpriteComponent::"image"`. |
| `"normal_color"`, `"hover_color"`, `"pressed_color"`, `"selected_color"`, `"disabled_color"` | `color4` | white, 0.96, 0.78, 0.96, 0.5 alpha | `ColorTint`, multiplied into the target mesh and its label. Applied together with sprite swap when both are set. |
| `"fade_time"` | `float` | `0.1` | Colour blend time. |
| `"state_animations"` | bool | `false` | `Animation`: plays `"normal"`, `"hover"`, `"pressed"`, `"selected"`, `"disabled"` on the target's `AnimationComponent` (spec 37), so scale/bounce effects need no code. |
| `"label"` | object ref | first child `TextComponent` | Its colour follows the state when `"label_colors"` is set. |
| `"hover_sound"`, `"press_sound"`, `"disabled_sound"` | asset path | `""` | Played through `audio_manager` (2D, not spatialized). |
| `"nav_mode"`, `"nav_up"`/`down`/`left`/`right` | | | Section 5.6. |
| `"tooltip"` | string | `""` | Text or `$$KEY` shown by the canvas tooltip (6.13). |

States: `Normal`, `Hover` (pointer over, desktop only), `Pressed` (pointer
held or submit held), `Selected` (has focus, navigation visible),
`Disabled`. The state is read-only (`state()`), published as
`ui_state_changed`.
A widget that leaves the input while hovered, pressed or selected (hidden, or
below a modal panel that opened) goes back to `Normal`, with its event, so a
script that answers `Hover` always gets the end of it.

### 6.2 `UiButtonComponent` (`"UiButtonComponent"`)

A clickable image, with or without a label. The user's
"pressed/released/disabled images" are the interactable's
`pressed_image`/`normal_image`/`disabled_image` (plus hover and selected).

| Field | Type | Default | Notes |
|---|---|---|---|
| `"click_on"` | key | `Release` | `Release` (click when released over the button, cancelled if dragged off) or `Press` (games that want instant response). |
| `"repeat"` | `bool` | `false` | Held button repeats `on_click` (0.4 s delay, 0.1 s rate) -- "+"/"-" steppers. |
| `"hold_time"` | `float` | `0` | `> 0`: must be held that long to click ("hold to confirm"); `progress()` exposes the hold fraction for a fill image. |

Events: `ui_click` (`source_id` = the button object). Script callback:
`on_click(event)`. Method: `click()` (raises the events, for scripts and
tests).

### 6.3 `UiToggleComponent` and `UiToggleGroupComponent`

A checkbox or switch: on/off with a separate "checkmark" graphic.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"is_on"` | `bool` | `false` | Bindable (section 8.2). |
| `"checkmark"` | object ref | none | Shown when on, hidden when off (or faded, `"checkmark_fade"`). |
| `"on_image"`, `"off_image"` | image path | `""` | Alternative to a checkmark: swap the target's image (switches). |
| `"group"` | object ref | none | A `UiToggleGroupComponent`. |

`UiToggleGroupComponent`: radio buttons and **tabs**.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"allow_none"` | `bool` | `false` | Whether all toggles may be off. |
| `"pages"` | `bool` | `false` | Tabs: each toggle's `"page"` object (a field added on the toggle when in a group) is shown when the toggle is on and hidden otherwise. `ui_page_prev`/`next` switch tabs. |
| `"value"` | string | `""` | Name of the active toggle's object; bindable. |

Events: `ui_value_changed` with `value` (bool for a toggle, name for a
group). Script callback: `on_value_changed(value)`.

### 6.4 `UiSelectorComponent` (`"UiSelectorComponent"`)

The console-style "< Option >" picker for settings (difficulty, quality,
language, resolution): a label between previous/next arrow buttons,
navigated with left/right when focused.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"options"` | list of `{ "label": string, "value": string }` | empty | Labels may be `$$KEY`s; `"value"` defaults to the index. |
| `"options_source"` | key | `List` | `List`, `Languages` (available languages, each labelled in its own language, section 7.3), `Resolutions`, `DisplayModes` (filled by the engine). |
| `"index"` | `int32_t` | `0` | Bindable by index or, with `"bind_by_value"`, by value. |
| `"wrap"` | `bool` | `true` | Next on the last option goes to the first. |
| `"label"` | object ref | child `TextComponent` | Shows the current option. |
| `"prev_button"`, `"next_button"` | object ref | none | Child `UiButtonComponent`s; disabled at the ends when not wrapping. |
| `"indicator"` | object ref | none | Optional: a `UiLayoutComponent` whose children (pips) are highlighted by index. |

Implementation notes (step 10, sections 6.1-6.9): `ui_manager` writes a
value widget's field on user input (click, drag, navigation, a
selector's arrow buttons, shoulders on tabs) and only then publishes
`ui_value_changed`; a value written
from outside (a binding source, a script, the Inspector) only updates the
visuals, which follow the fields every frame. Differences from the tables
above: a toggle's checkmark is shown or hidden (`"checkmark_fade"` is not
implemented); a selector binds by value through its own `"value"` field
(kept in step with `"index"`), not a `"bind_by_value"` flag, and its label
is the interactable `"label"`; a value written from outside that matches
no option (a window size the display does not list) is kept and shown as
it is until an option is picked, so a bound widget never writes a
replacement back to its source; the `Resolutions`/`DisplayModes` sources
list the window display's modes (`video_settings_state`, filled once by the
renderer from `SDL_GetFullscreenDisplayModes`): unique sizes with `"WxH"`
values, or every mode with `"WxH@R"` values, ready to bind to
`settings:video.resolution`/`settings:video.display_mode`; slider navigation repeats at
the fixed navigation rate (no acceleration); a scrollbar track click pages
by one handle length; the progress bar has a `"direction"` like the
slider, and a fill without a fill method is resized through its anchors.
`"label_colors"` applies the `ColorTint` state colour to the label without
the fade.

### 6.5 `UiDropdownComponent` (`"UiDropdownComponent"`)

A selector that opens a list. Same `"options"`, `"options_source"`,
`"index"` as the selector, plus:

| Field | Type | Default | Notes |
|---|---|---|---|
| `"template"` | object ref | child | A hidden `UiScrollViewComponent` subtree whose content holds one item template (a toggle with a label). |
| `"max_visible"` | `int32_t` | `6` | Items shown before the list scrolls. |

Opening clones the item template once per option (as prefab instances when
the template is one), opens the list as a modal popup panel, focuses the
current item; choosing or `ui_cancel` closes it.

### 6.6 `UiSliderComponent` (`"UiSliderComponent"`)

Selects a number in a range (volume, sensitivity, brightness).

| Field | Type | Default | Notes |
|---|---|---|---|
| `"min"`, `"max"` | `float` | `0`, `1` | |
| `"value"` | `float` | `0` | Clamped; bindable. |
| `"step"` | `float` | `0` | `0` = continuous; otherwise values snap to `min + k*step`. |
| `"direction"` | key | `LeftToRight` | `RightToLeft`, `BottomToTop`, `TopToBottom`. |
| `"fill"` | object ref | none | Sliced/simple image whose rect (or `"fill_amount"`, 9.2) follows the value. |
| `"handle"` | object ref | none | Positioned along the track; dragging it changes the value. |
| `"track_click"` | key | `Jump` | Clicking the track: `Jump` to that point or `Step` towards it. |
| `"nav_step"` | `float` | `0.1` of range or `step` | Change per left/right press; repeats while held, accelerating. |
| `"value_label"` | object ref | none | Text showing the value through `"value_format"`. |
| `"value_format"` | string | `"{0}"` | Pattern or `$$KEY` with `{0}` = the value; `"percent"` shows `round(100*t)%` in the current locale. |


### 6.7 `UiScrollbarComponent` (`"UiScrollbarComponent"`)

A handle in a track: `"value"` (`0..1`), `"size"` (handle fraction of the
track, set by its scroll view), `"direction"`, `"steps"` (`0` =
continuous). Dragging, clicking the track (page) and navigation change the
value. Usually driven by a scroll view, but usable alone.

### 6.8 `UiScrollViewComponent` (`"UiScrollViewComponent"`)

Shows content larger than its viewport: inventories, credits, long
option lists, level selects.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"viewport"` | object ref | self | Rect with a `UiMaskComponent`, the visible window. |
| `"content"` | object ref | first child of viewport | Rect that moves; usually with a `UiLayoutComponent` and `"size_mode_y": "Content"`. |
| `"horizontal"`, `"vertical"` | `bool` | `false`, `true` | Allowed axes. |
| `"movement"` | key | `Elastic` | `Unrestricted`, `Elastic` (overscroll springs back), `Clamped`. |
| `"elasticity"` | `float` | `0.1` | Spring time. |
| `"inertia"` | `bool` | `true` | Keep moving after a drag, decelerating by `"deceleration_rate"` (`0.135`). |
| `"scroll_sensitivity"` | `float` | `30` | Units per mouse wheel notch. |
| `"horizontal_scrollbar"`, `"vertical_scrollbar"` | object ref | none | Kept in sync both ways. |
| `"scrollbar_visibility"` | key | `AutoHide` | `Permanent`, `AutoHide` (hidden when the content fits), `AutoHideAndExpandViewport`. |
| `"snap"` | key | `None` | `None` or `Children`: after a drag, settles on the nearest child (carousels, paged level select). |
| `"follow_focus"` | `bool` | `true` | Scroll so the focused descendant is fully visible (gamepad menus). |
| `"normalized_position"` | `vec2` | `(0, 1)` | Bindable/settable; `1` = top. |


Methods: `scroll_to(object)`, `scroll_to_normalized(vec2, animate)`.

Drag starts after the touch drag threshold (5.7), so buttons inside stay
clickable; the right stick scrolls a focused or hovered scroll view.

### 6.9 `UiProgressBarComponent` (`"UiProgressBarComponent"`)

Display-only fill: health, stamina, XP, loading, hold-to-confirm.

| Field | Type | Default | Notes |
|---|---|---|---|
| `"min"`, `"max"`, `"value"` | `float` | `0`, `1`, `0` | Bindable. |
| `"fill"` | object ref | child | Image using `"fill_method"` (9.2) or resized rect. |
| `"delayed_fill"` | object ref | none | A second fill that catches up after `"delay"` seconds at `"catch_up_speed"` (the "damage trail" look). |
| `"smoothing"` | `float` | `0` | Seconds to animate to a new value. |
| `"value_label"`, `"value_format"` | | | As the slider (`"{0}/{1}"` gets value and max). |
| `"gradient"` | list of `{ "at": float, "color": color4 }` | empty | Fill colour by fraction (green to red). |

The loading screen (spec 35) can bind it to `loading:progress`.

### 6.10 `UiTextInputComponent` (`"UiTextInputComponent"`)

Single- or multi-line text entry (player name, save name, chat, seed).

| Field | Type | Default | Notes |
|---|---|---|---|
| `"text"` | string | `""` | Bindable. |
| `"placeholder"` | string | `""` | `$$KEY` allowed; shown greyed when empty. |
| `"max_length"` | `int32_t` | `0` | In code points; `0` = unlimited. |
| `"content_type"` | key | `Standard` | `Standard`, `Integer`, `Decimal`, `Alphanumeric`, `Name` (capitalized words), `Password` (shown as `"mask_char"`). |
| `"multiline"` | `bool` | `false` | Enter inserts a newline; submit is Ctrl+Enter. |
| `"label"` | object ref | child `TextComponent` | Text display. |
| `"caret_color"`, `"selection_color"` | `color4` | | Caret and selection drawn as solid quads. |

Editing uses SDL text input (`SDL_StartTextInput` on focus), so IME
composition (Chinese, Japanese, Korean) and the platform's on-screen
keyboard (mobile, Steam Deck, browser) work; the IME candidate window is
placed at the caret with `SDL_SetTextInputArea`. Editing keys: arrows,
Home/End, Backspace/Delete, Ctrl+A/C/V/X, Shift selection, mouse/touch
caret placement and drag selection. While a text input has focus, keyboard
action bindings that produce text are suspended (typing "w" does not walk).

### 6.11 Text display (`TextComponent` additions)

UI text is the existing `TextComponent` (spec 34 section 3.8), with fields
it lacks for UI:

| Field | Type | Default | Notes |
|---|---|---|---|
| `"align"` | key | `Left` | Existing field: `Left`, `Center`, `Right` (`Justified` is future work). |
| `"vertical_align"` | key | `Top` | `Top`, `Middle`, `Bottom`. `Top` keeps existing text where it was. |
| `"pivot"` | `vec2` | `(0.5, 0.5)` | The point of the box at the object's origin; UI layout uses it with the rect's pivot. |
| `"overflow"` | key | `Wrap` | `Wrap` (today), `Clip`, `Ellipsis`, `Shrink` (reduce size down to `"min_font_size"` until it fits), `Overflow` (draw past the box). |
| `"min_font_size"` | `float` | `0` | For `Shrink`. |
| `"line_spacing"` | `float` | `1` | Multiplier. |
| `"text_args"` | string | empty | `\|`-separated arguments for `{0}`, `{1}`... in the (translated) text; an argument may itself be a `$$KEY`. A string, not a list, so the Inspector edits it in one line; bindings and scripts replace the arguments at run time (`set_runtime_args()`). |
| `"plural_count"` | `int` | `-1` | Chooses the plural form (7.5); `-1` = the text is not a plural key. Bindings override it at run time. |
| `"uppercase"` | `bool` | `false` | Locale-aware upper-casing of the displayed text (headers), so translators do not write a second upper-case key. |

`Shrink` and `Ellipsis` are the layout tools that absorb longer
translations (German, Finnish typically run 30-40 % longer than English).

### 6.12 `UiInputPromptComponent` (`"UiInputPromptComponent"`)

Shows the glyph of the control bound to an action ("Press [A] to jump"):

| Field | Type | Default | Notes |
|---|---|---|---|
| `"action"` | string | `""` | `"<map>/<action>"`. |
| `"glyphs"` | atlas path | built-in | Atlas with one image per control name (`gamepad/button_south`, `keyboard/space`, ...), one set per gamepad family (`xbox`, `playstation`, `nintendo`, `generic`). |

It switches glyph set when the last used device changes (`input_manager`
already knows it) and after rebinding. Text with prompts inline uses the
same glyphs through a text argument: `{0}` = `@prompt:Player/Jump`.

### 6.13 `UiTooltipComponent` (`"UiTooltipComponent"`)

One per canvas: the template object (a panel with a label) shown near the
pointer or the focused widget after `"delay"` (0.5 s) for any interactable
whose `"tooltip"` is set, kept inside the canvas rect. With a gamepad the
tooltip of the focused widget shows after the same delay.

Implementation notes (step 11, sections 5.7, 6.5, 6.8, 6.10, 6.12,
6.13): the components live in `src/game_ui/ui_complex_widgets.{hpp,cpp}`
and their manager logic in `ui_manager_widgets.cpp` (helpers shared with
`ui_manager.cpp` in `ui_manager_detail.hpp`); scroll physics
(`ui_scroll.hpp`) and the editing model (`ui_text_edit.hpp`) are pure
functions.

- **Scroll view.** The content offset is not written to the content's
  anchors: like panel slides, the layout pass adds it to the content's
  position, so the content must be a direct child of the viewport (it is
  found and its placement recorded on the first frame, so a view scrolls
  from its second frame). A press inside a viewport may become a drag:
  once it moves 10 canvas units along an allowed axis the scroll view
  takes it, and a button under the press loses its capture and never
  clicks; sliders, scrollbars and text inputs keep their own drags. The
  wheel moves `"scroll_sensitivity"` units per notch and the right stick
  (`ui_scroll`, a new action of the built-in `UI` map) 20 notches a second,
  both clamped. `normalized_position`, scrollbars and `on_scrolled`
  (`$value`: normalized y, or x for horizontal-only views) follow the
  offset; writes to the field or a scrollbar's value scroll it.
  `follow_focus` scrolls the nearest scroll view when the focus changes
  while visible (gamepad/keyboard) and makes widgets scrolled out of view
  navigable. `AutoHideAndExpandViewport` hides like `AutoHide` but does not
  resize the viewport. `scroll_to(object_id)` takes an object id.
- **Dropdown.** `UiDropdownComponent` is a selector (same fields and
  options sources; left/right step it while focused). The list template is
  sized only when it is its own viewport with a fixed height; it then grows
  downwards from its top edge. A template without a `UiPanelComponent` gets
  one at run time (modal, `close_on_back`, not `hide_below`). Clones are
  plain copies with fresh ids (prefab instances are not cloned as
  instances) and are removed once the close transition ends.
- **Text input.** A focused field is not edited until it is clicked or
  submitted (`ui_submit`), so a field that takes the default focus never
  swallows gameplay keys; editing ends on submit (single line), Escape,
  a press elsewhere or a focus move. Caret and selection are quads the
  manager places: the `"caret"`/`"selection"` objects, or `__caret` and
  `__selection` children it creates under the label; a selection across
  lines covers those lines' full width. Caret positions come from a
  `ui_string_measurer` passed to `layout()` (no wrapping: long single
  lines should use `Clip` overflow). The renderer reads typed text and
  editing keys from ImGui and starts SDL text input itself; the ImGui
  SDL3 backend does not expose IME composition text, so in the engine only
  committed IME text arrives (`ui_text_entry::composition` is drawn when a
  platform layer provides it). `input_manager::set_text_input_active()`
  suspends letters, digits, space, Enter, Backspace and the arrows while a
  field is edited. Typed text starting with `$$` is shown literally, never
  translated. Events: `ui_value_changed` (`value` = the text) per edit and
  `ui_submit` (`text`) on Enter, Ctrl+Enter in multi-line fields.
- **Input prompt.** `input_manager` gained `last_device()`,
  `gamepad_family()` and `action_controls("<map>/<action>")`. The prompt
  shows the binding of the last used device (keyboard for touch); its mesh
  shows `"<glyphs>#<family>-<control>"` (a dash: atlas image names come
  from file names and cannot hold a `/`) and a `TextComponent` on it shows
  `ui_prompt_text()` (`[Space]`, `[A]`). The default `"glyphs"` is empty
  (text only); the demo's generated `ui.atlas` carries keyboard and
  gamepad glyphs (step 13). Inline prompts are text arguments `@prompt:<map>/<action>`
  (`[?]` when unbound).
- **Tooltip.** The tooltip object must be a direct child of a root canvas;
  it is positioned by a layout offset like scroll contents and flips above
  the pointer (or the focused widget) when there is no room below.

### 6.14 Widgets as prefabs and editor templates

The project ships **built-in widgets** for: Panel, Text, Image, Button,
Toggle, Switch, Radio group, Tabs, Selector, Dropdown, Slider, Scrollbar,
Scroll view (vertical, horizontal), Progress bar, Text input, Input
prompt, Tooltip, Modal dialog (title, message, OK/Cancel), Touch controls (a
stick and two buttons), Touch button, Touch stick. The editor's
Create menu gets a **UI** submenu that instantiates them (spec 21
section 15 templates), and creates a `UI` screen-space layer with a
canvas when the scene has none. Games copy and restyle them.

Implementation (step 12): the widgets are compiled recipes
(`src/game_ui/ui_widget_recipes.*`, `build_ui_widget(name)`), not files
in `resources/`. Each one builds a plain, **unlinked** object subtree drawn
with tinted, untextured meshes and the default font, so it works in any
project without art and without a prefab link to a file outside the
project's sandbox. To reuse a restyled widget, the game saves it as its own
prefab (spec/24_prefabs). `object_create_choices()` adds the "UI" category
(Canvas plus every recipe) after the project's templates, whether or not
the project replaces the built-in templates. `instantiate_object_template()`
places a widget under the selected object when that is a canvas or inside
one, else under the first canvas of a screen-space layer, else in a new
canvas (in the given layer when it is screen-space, else in a new `UI`
layer). The whole creation is one undo step (`insert_object_command`).
Textured skins come with the demo's generated `ui.atlas` (step 13).

### 6.15 Touch controls

On-screen buttons and analog sticks (`ui_touch_controls.{hpp,cpp}`,
`ui_manager_touch.cpp`; fields in docs/game_ui.md). They are widgets so that a
game gives them its own art, place and prefab; the plain controls of
`"controls"` in the project's settings remain for games that need none.

- **They stand for input actions**, not for events of their own: scripts read
  the same action from a key, a gamepad or a finger. The way from a finger to
  an action is `touch_overlay`'s (spec/12_input "Touch controls"), not
  `process_input()`'s pointer, which is only one.
- `process_input()` hands the overlay every control's rect in window pixels,
  and in draw order the rects of the other widgets and `"blocks_input"`
  elements, which cover the controls behind them. `input_manager` gives the
  fingers to them on the next tick, so a control works one frame after it
  shows. Elements below a modal panel are not handed over: their fingers let
  go.
- The mouse pointer passes through them and the focus skips them, for a
  control that shows as pressed without doing anything would be wrong.
- The knob and a floating base move by layout offsets, as scroll contents do
  (6.13), so the authored rects are never written.
- **`UiTouchControlsComponent`** decides when they show and owns `"visible"` of
  its object while the game runs, as a panel does. It is a component of a
  parent and not a field of each control because a set appears as one, and so
  that a script can still hide a single control. In the editor they stay
  visible for authoring (`set_running()`).

## 7. Localization

### 7.1 Source files

```
assets/i18n/
  strings.meta          toolchain: strings; default_language, languages
  en.lang               KEY = value   (wish format, extern/wish/docs/i18n.md)
  es.lang
  ja.lang
  ja.fonts              optional per-language font map (7.6)
```

`strings.meta` declares the project's `"default_language"` (fallback,
usually `en`) and the shipped `"languages"` with their native display
names (`"es": "Español"`), so a language selector can list them without
loading every table. Keys follow wish's naming advice: upper-case,
`<AREA>_<NAME>`, one key per full sentence, no concatenation of fragments.

Several `.lang` files per language are allowed (`i18n/menu/es.lang`,
`i18n/dialogue/es.lang`): the toolchain merges every file of a language in
a folder tree into one table; a duplicate key across files is a build
error.

### 7.2 Baking: the `strings` toolchain

The `strings` toolchain (`src/toolchains/strings_toolchain`) parses each
`.lang` with `wish::parse_translations()` and writes one binary bison
`StringTable` per language to `resources/i18n/<lang>.strings`
(`spec/40_binary_baked_assets/DESIGN.md`): the entries, the language code,
its plural rule id (7.5), font and asset overrides. It does not copy text
files into `resources/`.

Build checks, reported as warnings in the Build window and by
`--build` (errors with `"strict": true` in the meta):

- a key in a non-default language that the default language lacks;
- a key missing from a shipped language (it falls back at run time);
- a placeholder set (`{0}`, `{1}`) that differs from the default language,
  as wish's `ShippedTranslations` test checks for its own modules;
- a `$$KEY` used in a scene, prefab or script string literal that no
  table defines (scenes and prefabs are scanned at bake time; scripts by a
  regex over `"$$...` literals). *Deferred:* toolchains bake one asset
  at a time and see no other assets, so this check needs a project-level
  pass in the build pipeline; until then a missing key shows as the bare
  key at run time and is logged once.

The `.meta` lists the languages (`"languages": [{"code", "name"}]`, native
names), `"default_language"` and `"strict"`; sources use the language code
as their role (`"es"`, or `"es/menu"` for several files of one language,
`"ja.fonts"` for font maps). The toolchain also writes
`<output_name>.languages`, a small binary index (default language, the
language list, the build warnings) the runtime reads first.

### 7.3 `localization_manager`

Per session, in `genie::context`. `Scriptable`.

- `language()`: the session's `wish::context::language()`, resolved to a
  shipped language: exact match (`pt-BR`), then the base language (`pt`),
  then the project default.
- `set_language(code)`: validates with `wish::is_valid_language_code()`,
  sets the wish context language, loads the language's `StringTable`
  through the virtual file system (with the default language as its
  `translation_map` fallback, wish's chain), reports the choice to its
  `on_language_chosen` callback (the settings store's `locale.language`,
  section 8.2), and publishes `language_changed`.
- `startup_language(requested)`: the initial-language rule below.
- `translate(text, args)`: `wish::translate_text()` plus `format_text()`;
  accepts `make_message()` strings, so client code and RMI callers can
  send keyed messages exactly as in wish.
- `translate_plural(key, count, args)` (7.5).
- `languages()`: shipped codes and native names (for `Languages` option
  sources).

**Initial language**, first that applies: `--lang` / the session language
set over RMI; the stored `locale.language`; the OS preferred locales
(`SDL_GetPreferredLocales()`, the browser's `navigator.languages` on wasm)
matched against shipped languages; the project default. Only the player
application (`app_client`) calls `startup_language()`; a session created
by tests or bindings starts in its context language or the default, so
results do not depend on the machine's locale.

Tables load lazily on first use. When no index is found yet (packages are
mounted after the session starts), `poll()` -- called each frame --
retries whenever the number of mounted packages changes.

### 7.4 Live re-translation

A `TextComponent` keeps its key in `"text"` (`"$$MENU_PLAY"`); the
**displayed** string is a runtime-only cache (not serialized, not
cloned), resolved by the text layout when the key, its arguments, the
plural count or the language changes. On `language_changed` the
`ui_manager` marks every text component and every canvas dirty; the next
layout pass re-measures, so a longer translation re-flows its layout in the
same frame. Option labels of selectors and dropdowns, placeholders,
tooltips and value formats are resolved the same way.

Non-UI text (a world-space sign with a `TextComponent`) is translated by
the same mechanism; it does not need a canvas.

Scripts get `genie.i18n.tr("$$KEY", *args)`, `genie.i18n.trn(key, n,
*args)`, `genie.i18n.language`, `genie.i18n.set_language(code)`,
`genie.i18n.languages()`, and the callback `on_language_changed(code)`.
A script that sets a label's `"text"` to a key gets live switching for
free; one that sets an already-translated string does not.

### 7.5 Plurals

wish has `format_text()` but no plural forms. genie adds them without
changing the `.lang` format: plural variants are separate keys with a
CLDR category suffix:

```ini
ITEMS_COUNT.one   = {0} item
ITEMS_COUNT.other = {0} items
# Polish: one / few / many / other
```

`translate_plural(key, n)` picks `<key>.<category>` from a small built-in
table of CLDR cardinal rules (the categories `zero`, `one`, `two`, `few`,
`many`, `other` for the languages genie ships rules for: en, es, fr, de,
it, pt, nl, sv, da, nb, fi, pl, cs, ru, uk, tr, ja, zh, ko, ar), falling
back to `<key>.other`, then `<key>`. The build checks that every language
has the categories its rule needs. `{0}` is the count unless arguments are
given. If wish later needs plurals, the rule table can move into
`translations.hpp` unchanged (section 12).

### 7.6 Fonts per language

Glyphs are rasterized from the TTF on demand (spec 34 section 3.8), so any
code point the font has can be shown; what a Latin pixel font lacks is the
problem. Two additions to `font_asset` and the localization tables:

- `font_asset::"fallback_fonts"` (`|`-separated font file paths, resolved
  like `"path"`): a code point the font does not have is taken from the
  first fallback that has it, rasterized at the same em size and copied
  into the primary face's glyph pages, so one text draws from one atlas. A project can ship one wide-coverage font (e.g. Noto
  Sans CJK) as the last fallback of every font.
- `<lang>.fonts` (`FONT_NAME = replacement`, baked into the `StringTable`):
  while that language is active, `TextComponent`s naming that font use the
  replacement instead (a Japanese pixel font for the Latin pixel font).
  Replacement fonts are resolved through the normal asset manager and
  package rules.

`text_layout` gains line breaking for scripts without spaces: a line may
break between any two CJK ideographs, kana or Hangul syllables, except
before closing punctuation and after opening punctuation (the basic
Japanese/Chinese kinsoku rules).

### 7.7 Localized assets

Some art and audio contain language (a logo with text, voice-over). A
`.lang` line whose key starts with `@` maps an asset path for that
language:

```ini
@textures/ui.atlas#logo = textures/ui_ja.atlas#logo
@audio/vo/intro.ogg     = audio/vo/ja/intro.ogg
```

`asset_manager` path resolution consults `localization_manager` for paths
of image, sound and video references, so `SpriteComponent::"image"`,
interactable state images and audio sources pick up the override with no
change to content. Overrides switch live, like text (cached resolved paths
are invalidated on `language_changed`).

### 7.8 Pseudo-localization

A built-in language code `qps` (enabled by `--lang=qps` or the editor's
preview menu, never listed in `languages()`) shows every translated string
from the default language with accented letters, about 40 % padding and
brackets: `"Play"` -> `"[Ƥŀȧȧẏ !!!]"`. It finds hard-coded strings (no
brackets), truncation and layout that does not grow, without waiting for a
translation. Missing keys show as their bare key, as in wish.

### 7.9 Number and date formatting

`value_format` patterns and `format_text()` arguments are formatted as
strings by the caller. genie adds `{0:n}` (grouping and decimal separators
of the current language, from a small built-in table per shipped
language) and `{0:p}` (percent) for the UI's own numbers (slider values,
scores). Dates, currencies and calendar systems are out of scope.

### 7.10 What is not localized

Following wish: log output, console/editor-only text, ids and object
names. The editor itself stays English in this project (wish can translate
it later through its own module mechanism).

## 8. Behaviour

### 8.1 Widget events

Widgets have no editor-side action lists (they were removed: an editable
action list would have to grow a verb for everything a game can do).
`ui_manager` publishes events with the widget's object as `source_id`, and
`script_runtime` routes them to handlers on that object's script:

| Event | Handler |
|---|---|
| `ui_click` | `on_click(event)` |
| `ui_toggle` | `on_toggle(value)` |
| `ui_value_changed` | `on_value_changed(value)` |
| `ui_value_committed` | `on_value_committed(value)` |
| `ui_submit` | `on_submit(text)` |
| `ui_scrolled` | `on_scrolled(position)` |

Object references between UI components are stable ids (`object_ref`), as
everywhere else; `src/game_ui/ui_path.hpp` resolves relative paths only for
binding sources.

### 8.2 Value bindings

Value-holding widgets (`value`, `is_on`, `index`, `text`,
`normalized_position`) and `TextComponent::"text_args"` /
`"plural_count"` accept a **binding** in place of a literal: a string
`"{{source}}"` in the field's binding slot (`"<field>_binding"`), with
sources:

| Source | Example | Direction |
|---|---|---|
| `settings:<key>` | `settings:audio.music_volume` | Two-way. Player settings in the engine settings store (below); persisted automatically. |
| `storage:<key>` | `storage:best_time` | One-way (read). A value of the script-owned `genie.storage` (spec 23 section 9.3). |
| `global:<path>.<component>.<field>` | `global:/Player/Stats.ScriptComponent.hp` | Two-way. The persistent `__global` scene (spec 43). |
| `scene:<path>.<component>.<field>` | `scene:/World/Boss.HealthComponent.hp` | Two-way. The active scene. |
| `self:<path>.<component>.<field>` | `self:../Slider.UiSliderComponent.value` | Two-way. Relative to the widget. |
| `loading:progress` | | One-way. The current scene load (spec 35). |
| `engine:<name>` | `engine:fps`, `engine:language` | One-way, read-only engine values. |

Well-known `settings:` keys are **applied by the engine** whenever they
change, so an options menu needs no code: `audio.master_volume`,
`audio.music_volume`, `audio.sfx_volume` (`audio_manager` bus volumes,
section 9.5),
`locale.language`, `video.fullscreen`, `video.vsync`, `video.resolution`
(`"WxH"`, the windowed size), `video.display_mode` (`"WxH@R"`, the
exclusive fullscreen mode; the closest the display has), `ui.scale`,
`ui.text_scale`. Other keys are stored for the game's scripts.

`ui.text_scale` multiplies the size of every text laid out on a canvas
through a runtime `text_component::size_scale()` (the saved
`"font_size"` is untouched). The video keys are recorded on the session's
`video_settings_state` (`src/render/video_settings.hpp`) and applied by the
renderer on its own thread at the next game-view frame
(`deferred_capable_renderer::apply_video_request()`, SDL window calls
shared by both backends in `src/render/sdl3_window_video.*`), only in the
player: play mode in the editor never resizes the editor's window.

**Settings store.** `genie.storage` is a dictionary owned by the script
VM: scripts write it whole with `save()`, so the engine cannot write keys
into it without racing the scripts. Player settings therefore live in a
small C++ `settings_store` per session
(`src/persistence/settings_store.hpp`; `settings.json` next to the save
slots, spec 43 section 5.2, JSON because it is player data, not a baked resource), read by
bindings and engine appliers and exposed to scripts as `genie.settings`
(`get`, `set`, `keys`). It is written a short time after the last change
and on shutdown. A key the player never set reads the engine's current
state for the well-known keys (`settings_store::set_default_provider()`,
`engine_setting_default()`: the bus volumes, the language in use, the UI
and text scales, the window the app opened with); defaults are never
stored, written or applied, so an options menu shows what is in use
without pinning it in `settings.json`. A binding to an unset key with no
default keeps the widget's authored value and creates the key when the
player changes the widget.

Bindings are evaluated by `ui_manager::update_bindings()`, once per
running frame after scripts and coroutines (`update_session()`), over every
object below the active scene's canvases (hidden ones included;
`src/game_ui/ui_bindings.hpp`). Each binding keeps its parsed source and
the last source and widget values; a changed source value updates the
widget (converted to the field's type, without raising events),
a widget change on a two-way source writes the source. Object sources are
resolved each frame (a replaced object rebinds by itself) and only expose
fields scripts may read. A binding whose source cannot be resolved keeps
the widget's literal value and logs once. Baked scenes keep field names as
hashes, so `register_ui_manager()` registers `"<field>_binding"` for every
field of every registered class. Only scalar fields bind (`"text_args"`
does not yet).

## 9. Rendering additions

### 9.1 `SpriteComponent::"draw_mode"`

| Field | Type | Default | Notes |
|---|---|---|---|
| `"draw_mode"` | key | `Simple` | `Simple`, `Sliced`, `Tiled`. |
| `"border"` | `vec4` | from the image | left, top, right, bottom, in source pixels; `(0,0,0,0)` = use the atlas image's border. |
| `"border_scale"` | `float` | `1` | Corner size multiplier (one sprite for small and large panels). |
| `"center"` | key | `Stretch` | `Stretch`, `Tile`, `Hidden` (frames). |
| `"edges"` | key | `Stretch` | `Stretch`, `Tile`. |

`Sliced` produces nine cells (fewer when a border is 0) with the corner
cells at native size times `"border_scale"` and the edges/centre
stretched or tiled; `Tiled` repeats the whole image (or its centre, with
borders) to fill the size. When the mesh is smaller than the two borders,
the corners shrink proportionally. Cells reuse the existing mesh-cell path:
`cell_count()`/`local_cell_rect()` and a new per-cell UV rectangle, so the
quad tree, sorting, batching, normal maps, emissive and sprite shaders all
work unchanged; `"grid_cols"`/`"grid_rows"` are ignored outside `Simple`.

Each piece is a quad with its own corners and image UVs
(`src/scene/mesh_slicing.hpp`, `build_mesh_pieces()`), so radial fills are
fans of triangles (a repeated corner); `sprite_component::cell_piece()` gives
a piece for any mode, and the pieces are cached per component, rebuilt when
the fields, size or image metrics change. The image's pixel size and atlas
border reach the mesh each frame through `sync_image_pivots()`; until the
atlas is loaded a sliced mesh draws as `Simple`. Tiling stops at
4096 pieces per mesh (it stretches instead).

Atlas sources gain a per-image `"border"` (the atlas toolchain stores it
in `atlas_image_entry`; spec 03 and 13), editable in a small border editor
in the Inspector's image preview. Normal and depth maps of a sliced sprite
are sliced with the same rectangles.

### 9.2 Fill

`SpriteComponent` gains `"fill_method"` (`None`, `Horizontal`, `Vertical`,
`Radial90`, `Radial180`, `Radial360`), `"fill_origin"` (side or corner),
`"fill_amount"` (`0..1`) and `"fill_clockwise"`. Horizontal and vertical
fill crop the quad and its UVs on the CPU; radial fill is emitted as up to
four quads per cell with collapsed corners (the technique Unity uses), so
no shader changes. Works with `Simple` and `Sliced` (horizontal/vertical
only for `Sliced`).

### 9.3 Clip rectangles

The geometry pass already records a sort cell per object cell. A cell of
an object under a `UiMaskComponent` carries a clip rectangle (the
intersection of its masks, computed by the layout pass in layer space and
cached per object, `ui_manager::clip_of()`; the geometry pass converts it
to clip space with the layer's view). Draw runs (spec 07 "Draw-call
batching") break when the clip rectangle changes; each run sets the
backend scissor through `deferred_renderer::set_gpu_scissor()`
(`SDL_SetGPUScissor` / `glScissor`), which takes the clip-space rectangle
and maps it to pixels like the backend maps vertices. The shadow, aux and lighting passes
ignore clipping (UI does not cast shadows; the lighting pass is full-
screen). Clip rectangles are in the internal resolution of the pass
(spec 34 section 3.7), so masks are correct with a lower internal
resolution.

### 9.4 Draw order and lighting

UI layers use `"sort_mode": "Index"`: hierarchy order is draw order, as in
every UI toolkit, and `"Index"` mode already exists (spec 27). UI text is
unlit by default (`TextComponent` emissive); UI sprites set `"emissive": 1`
in the built-in prefabs so lights and ambient do not darken a HUD (games
can turn it off for lit in-world UI). A HUD layer normally sets
`"after_post_processing": true` (spec 34 section 3.9).

### 9.5 Engine gaps closed by this project

Two engine features the no-code goal needed (both added in step 8):

- **Game time scale.** `genie.time.scale` is read-only today (spec 23
  section 9.1). A per-session time scale is added and honoured by
  physics, animation, particles, scripts' `dt` and coroutine waits;
  `unscaled_dt` keeps running, and the UI, panel transitions and music
  use it. This is what `"pause_game"` sets.
- **Audio buses.** `audio_manager` has per-sound and music volumes but no
  groups. It gains three buses (`master`, `music`, `sfx`; an
  `AudioSource`'s new `"bus"` field, default `sfx`; music on `music`;
  UI sounds on `sfx`) with `set_bus_volume()`, the targets of the
  `audio.*_volume` settings.

## 10. Public API contract

### 10.1 Registered classes

All in the `"genie"` bison namespace, `Scriptable`, saved with scenes and
prefabs, editable in the Inspector, reachable over RMI and MCP:
`UiCanvasComponent`, `UiRectComponent`, `UiLayoutComponent`,
`UiMaskComponent`, `UiPanelComponent`, `UiButtonComponent`,
`UiToggleComponent`, `UiToggleGroupComponent`, `UiSelectorComponent`,
`UiDropdownComponent`, `UiSliderComponent`, `UiScrollbarComponent`,
`UiScrollViewComponent`, `UiProgressBarComponent`,
`UiTextInputComponent`, `UiInputPromptComponent`, `UiTooltipComponent`,
`UiTouchControlsComponent`, `UiTouchButtonComponent`, `UiTouchStickComponent`,
`StringTable`. Managers: `ui_manager` (`"__GenieUiManager"`),
`localization_manager` (`"__GenieLocalizationManager"`), found by RMI like
the other managers.

### 10.2 Events

| Channel | `source_id` | Params | Script callback |
|---|---|---|---|
| `ui_click` | widget object | `x`, `y` (pointer, canvas layer units) | `on_ui_click(event)` |
| `ui_value_changed` | widget object | `value`, `index` | `on_value_changed(value)` |
| `ui_value_committed` | widget object | `value` | `on_value_committed(value)` |
| `ui_submit` | text input | `text` | `on_ui_submit(text)` |
| `ui_state_changed` | widget object | `state` (`"Normal"`, `"Hover"`, ...) | `on_ui_state_changed(event)` |
| `ui_focus_changed` | new focus | `previous` (object id, 0: none) | `on_ui_focus_changed(event)` |
| `ui_panel_opened` / `ui_panel_closed` | panel object | | `on_ui_panel_opened(event)` / `on_ui_panel_closed(event)` |
| `language_changed` | session | `language` | `on_language_changed(code)` |

Routes are rows in `script_routes.cpp` (spec 23 section 8.6), opt-in per
callback as today.

### 10.3 Script API (`genie.ui`, `genie.i18n`)

- `genie.ui.focus(obj)`, `genie.ui.focused()`, `genie.ui.open(panel)`,
  `genie.ui.close(panel)`, `genie.ui.back()`, `genie.ui.top_panel()`,
  `genie.ui.is_pointer_over_ui()` (for games that handle clicks on the
  world themselves).
- `genie.i18n` as in section 7.4.

### 10.4 RMI and MCP

Managers and components are reached with the generic
`find_manager`/`call`/`set` (spec 05), so tests can drive menus with
pointer input on the game view plus `ui_manager.focus`/`click` by object
path. MCP gets `list_strings`/`get_string`/`set_string`
(`src/mcp/tools_strings.cpp`: edit `.lang` sources through
`src/editor/string_sources.hpp`'s `set_strings_file_command`, which
rebakes the `strings` asset in process and reloads the session's tables;
one undo step) and `preview_language`; UI components are edited with the
existing field tools.

## 11. Editor integration

- **Create > UI** submenu (6.14); creating a UI element without a canvas
  creates the `UI` layer and canvas.
- **Rect tool** (`transform_tool::rect`, `T`): draws the selected
  element's last laid-out rect with corner and edge handles and its
  anchors as diamonds. Dragging an edge, a corner or the body moves the
  matching `offset_min`/`offset_max` components (`ui::drag_rect_handle`,
  hit-tested by `ui::hit_rect_handle`); Ctrl rounds to whole units.
  Resizing a `Content` sized axis turns it `Fixed`, starting from the edges
  shown (`ui::with_fixed_size`): the content size is applied about the pivot
  whatever the offsets, so moving one offset alone would shift the whole
  element. Moving the body, or an edge of the other axis, keeps `Content`,
  and so do children placed by a parent `UiLayoutComponent`. The
  drag previews live and commits both offsets as one undo step. Anchor
  handles and snapping to the parent and siblings are future work.
- **Inspector**: anchor presets (5.2), driven fields (pose position and
  scale, mesh/text box and pivot, and the rect itself under a
  `UiLayoutComponent`) greyed with "Driven by UI layout", binding field with source autocomplete, border editor for
  sliced images, key picker for `$$` strings (search keys, shows the
  translation). *Implemented so far:* anchor presets and greyed driven
  fields; bindings use the generic Inspector, keys are
  listed by the `list_strings` MCP tool (PLAN step 12).
  Widget fields naming an asset are tagged `AssetRef` (images, sounds, the
  prompt's glyph atlas, which takes any image of the atlas), and fields
  naming an object are tagged `ObjectPath` (`src/scene/object_path.hpp`;
  `"target"`, `"page"`, `"handle"`, `"nav_*"`, ...). Both are `Hidden` and
  get a drop slot with a clear button (spec/09_editor "Asset-reference
  fields"). A dropped object is stored as the path `make_ui_path()` builds
  from the widget: relative under a shared ancestor, else `/<layer>/...`.
- **Scene bar**: **Language** menu (shipped languages and `qps`) that
  sets the session language, so all text in the editor re-resolves.
  *Deferred:* a canvas aspect preview (16:9, 21:9, 4:3, 9:16) for the
  Scene view; the Scene view lays out with the Game view's viewport, so
  resizing the Game view previews an aspect today.
- **Play mode**: widgets are interactive in the Game view; the
  editor's own input does not leak into the game UI (spec 21).
- **Localization panel** (later step): table of keys by language with
  missing entries highlighted, edits written to `.lang` sources.

## 12. Limitations and future work

- **Right-to-left and complex scripts** (Arabic, Hebrew, Hindi, Thai)
  need text shaping (HarfBuzz) and the bidi algorithm in `text_layout`,
  plus mirrored layouts (`"reverse"` on layouts and anchors per
  language). Not in this project; the `StringTable` stores a `"direction"`
  so it can be added without a format change.
- **Virtualized lists** (recycling item objects for thousands of rows).
  Scroll views clone every item; fine for hundreds.
- **Theme asset** for runtime restyling (3.4).
- **Rich text** (inline colours, bold, icons other than input prompts).
- **Several pointers**: ordinary widgets have one pointer at a time. While the
  first finger holds a touch control that is the next finger beside them
  (`spec/12_input/DESIGN.md`), but two buttons cannot be pressed at once.
- **Split-screen**: a canvas follows the session's one game camera.
- **Non-rectangular masks** (3.6).
- **Plural rules in wish**: if wish adopts plurals, move the rule table
  there and keep the key-suffix convention.
- **Editor UI translation** through wish's module i18n.

## 13. Testing strategy

- **Unit (no renderer):** anchor/offset maths, every layout mode with
  min/preferred/flexible, size modes, dirty propagation; navigation
  scoring; slider stepping and clamping; scroll view clamping, elasticity
  and inertia with a fixed dt; selector wrap; toggle group exclusivity;
  action parsing and execution against a test scene; bindings both ways and
  no `on_changed` on source updates; nine-slice and fill cell rectangles
  and UVs (including borders larger than the mesh); `.lang` baking
  round-trip, missing-key and placeholder checks, plural rule table,
  language resolution (`pt-BR` -> `pt` -> default), pseudo-localization,
  CJK line breaking, font fallback selection.
- **Input (headless session):** injected pointer events click buttons,
  drag sliders and scroll views; consumed events do not reach world
  `on_click`; a modal blocks the panel below; gamepad navigation through
  the built-in `UI` action map; text input with injected SDL text events.
- **Render (both backends, `tests/test_demo_*` style):** screenshots of a
  UI demo scene in `en`, `es`, `ja` and `qps` at two aspect ratios; a
  scroll view clipping its content; nine-slice panels at several sizes.
- **Live switching:** change language at run time; a label's displayed
  text and its layout's size change in the next frame.

## 14. Demo

`projects/demo/assets/scenes/ui.scene`: a title screen (Play, Options,
Credits, Quit) whose Options panel has tabs (Audio: three volume sliders
bound to `settings:`; Video: fullscreen toggle, resolution dropdown;
Game: language selector, UI scale slider, text input for the player
name), a scrolling credits panel, a confirmation dialog for Quit, and a
HUD over a small level (health bar with damage trail bound to a global
object, input prompts). Strings in `en`, `es`, `fr`, `ja` (with a CJK
fallback font). Everything without scripts, except the level's own
gameplay. The hub links to it.
