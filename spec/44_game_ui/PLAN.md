# 44_game_ui — implementation plan

Implements [DESIGN.md](DESIGN.md). Steps are in dependency order; each is
reviewable on its own and leaves the build and existing tests green. New
code goes in `src/game_ui/` (components, `ui_manager`, layout, navigation,
actions, bindings) and `src/i18n/` (`localization_manager`, `StringTable`,
plural rules, pseudo-localization); the toolchain in
`src/toolchains/strings_toolchain`. Record each step's status tag here when
done, and update this plan before diverging from it.

## Step 1. Localization core `[DONE]`

**Goal:** game strings in `.lang` files are baked to binary tables and
translated at run time in the session's language.

**Deliverables:**
- `src/i18n/string_table.hpp/.cpp`: `StringTable` bison class (language,
  entries, plural rule id, font map, asset map, direction), converting to a
  `wish::translation_map`.
- `src/toolchains/strings_toolchain`: merges a language's `.lang` files
  (`wish::parse_translations()`), writes `resources/i18n/<lang>.strings`,
  build checks of DESIGN 7.2 (missing keys, placeholder mismatch,
  duplicates across files).
- `src/i18n/localization_manager.hpp/.cpp`: per-session manager in
  `genie::context`; `language()`, `set_language()`, `translate()`,
  `languages()`, language resolution and initial language (DESIGN 7.3),
  `language_changed` event, `locale.language` in `genie.storage`.
- `app/`: `--lang` flag passed to the session language.
- `projects/demo/assets/i18n/` with `strings.meta`, `en.lang`, `es.lang`.

**Tests:** bake round-trip; duplicate key and placeholder mismatch
reported; `pt-BR` -> `pt` -> default resolution; fallback to the default
language and to the bare key; invalid language code rejected;
`make_message()` strings translated; `language_changed` published once
per change.

**Result:** as planned, except:
- The baked records are plain structs encoded with `src/baked/baked_tree`
  (`src/baked/baked_strings.hpp`: `string_table_record`,
  `language_index_record`), like the other binary baked formats of
  spec 40, rather than a registered `StringTable` bison class; the
  toolchain also writes `i18n/strings.languages` (index + build warnings).
- The text helpers (`.lang` parsing on wish rules, plural rules,
  pseudo-localization, number formatting) are the small `genie_i18n`
  library (`src/i18n/i18n_text`), shared by the toolchain and the runtime.
- The language choice is not written to `genie.storage` (a script-owned
  dictionary, see DESIGN 8.2): the manager reports it through
  `set_on_language_chosen()`, wired to the settings store in Step 9.
- The OS-locale step of the initial language runs only in the player app
  (`startup_language()` from `app_client`), keeping tests deterministic.
- The demo strings ship `en`, `es`, `fr` and `ja`.

## Step 2. Live text translation and text layout additions `[DONE]`

**Goal:** a `TextComponent` whose text is `$$KEY` shows the translation
and updates when the language changes; text has alignment and overflow.

**Deliverables:**
- `src/scene/text_component`: runtime displayed-string cache,
  `"text_args"`, `"align"`, `"vertical_align"`, `"overflow"`,
  `"min_font_size"`, `"line_spacing"`, `"uppercase"`.
- `text_layout`: alignment, `Clip`/`Ellipsis`/`Shrink`, CJK line breaking.
- Script API `genie.i18n` (`tr`, `language`, `set_language`, `languages`)
  and the `on_language_changed` route.

**Tests:** layout unit tests for each alignment and overflow mode;
CJK breaking and kinsoku; switching language changes the displayed text
next frame; a saved scene stores the key, not the translation; a
screenshot of `text_ui.scene` in `en` unchanged (regression).

**Result:** as planned, except: `"align"` keeps its existing default
`Left` and `"vertical_align"` defaults to `Top`, so existing text does not
move; `"text_args"` is one `|`-separated string; `Justified` is deferred.
Font fallbacks (planned for Step 3) landed here with the layout work:
`font_asset::"fallback_fonts"` lists font file paths and missing glyphs
are copied into the primary face's pages. `genie.i18n` passes arguments
to the engine joined with U+001F (the script bridge passes only numeric
lists) and reads `languages()` as JSON, like `genie.packages.mounted()`.

## Step 3. Plurals, fonts, assets and pseudo-localization `[DONE]`

**Goal:** the remaining localization features of DESIGN 7.5-7.9.

**Deliverables:** CLDR plural rule table and `translate_plural()` plus
`"plural_count"`; `font_asset::"fallback_fonts"` and per-language font
maps; `@asset` overrides consulted by asset path resolution; `qps`
pseudo-language; `{0:n}`/`{0:p}` formatting; build check that strings used
in scenes/prefabs/scripts exist.

**Tests:** plural categories for en, fr, pl, ru, ar, ja; missing category
falls back to `.other`; glyph from the fallback font when missing in the
primary; language font map swaps the font; an `@` override changes a
mesh image live; `qps` output brackets and padding; number formatting
per language.

**Result:** as planned, except: the bake-time check for `$$KEY`s used in
scenes, prefabs and scripts is deferred (DESIGN 7.2: toolchains see one
asset at a time). `@` overrides reach mesh images through
`localize_mesh_images()`, run each frame before image pivots are synced
(a runtime-only `mesh_component::set_localized_image()`, dropped when
`"image"` changes); animation frames and audio sources are not yet
localized.

## Step 4. Nine-slice, tiled and fill draw modes `[DONE]`

**Goal:** `MeshComponent` draws sliced, tiled and filled sprites on both
backends.

**Deliverables:** `"draw_mode"`, `"border"`, `"border_scale"`,
`"center"`, `"edges"`, `"fill_*"` fields; per-cell UV rectangles in
`mesh_component`; atlas source `"border"` per image, stored in
`atlas_image_entry` by the atlas toolchain; normal/depth maps sliced
alike; Inspector fields.

**Tests:** cell rectangles and UVs for sliced (including borders larger
than the mesh and zero borders), tiled and each fill method; quad-tree
entries match `cell_count()`; screenshots on `sdl3_gl` and `sdl3_gpu` of
a sliced panel at three sizes and radial fills at 0.25/0.5/0.9.

**Result:** as planned, except: the pieces are general quads
(`src/scene/mesh_slicing`: four corners and four image UVs each, so
radial fills are triangle fans) behind `mesh_component::cell_piece()`;
`local_cell_rect()` returns a piece's bounds for the quad tree. The atlas
`.meta` lists borders as `"borders": [{"image", "border": [l, t, r, b]}]`;
`sync_image_pivots()` pushes the image's pixel size and border each frame
and calls `refresh_pieces()`, which re-indexes the object when its pieces
change -- for that, `layer` now binds a mesh's owner when indexing it
(scenes loaded from disk had no component back-pointer). The Inspector
shows the new fields as plain fields (the border editor in the image
preview is left to Step 12). The screenshot check is `ui.scene` (started
here, completed in Step 13), on both backends.

## Step 5. Canvas, rect transform and layout `[DONE]`

**Goal:** UI elements are positioned by anchors and layouts at any window
size.

**Deliverables:** `UiCanvasComponent`, `UiRectComponent`,
`UiLayoutComponent`; `ui_manager` with the dirty-flagged two-pass layout
writing pose position and mesh/text sizes; safe area; `ui.scale`;
re-layout on language change; Inspector anchor presets and driven-field
display.

**Tests:** anchor/offset maths; horizontal, vertical and grid layouts
with padding, spacing, alignment, min/preferred/flexible, `Content` size
mode from text and images; hidden children take no space; canvas scale for
each scale mode at 16:9, 21:9, 4:3 and 9:16; clean canvas does no layout
work (counter); a longer translation grows its button and re-flows the
column.

**Result:** `src/game_ui/` holds the pure geometry (`ui_layout`: anchors,
`resize_about_pivot`, `canvas_scale`, `arrange`, `preferred_size`), the
three components and `ui_manager` (`"__GenieUiManager"`, in
`genie::context`, `find_manager("ui_manager")`, script methods
`set_ui_scale`/`ui_scale`). Deviations: the layout pass runs every frame
from `render_viewport_deferred()` and writes only changed values instead
of dirty flags (the "clean canvas" test counts writes: zero); language
changes need no hook since translated text is re-measured each frame.
`mesh_component::set_box()`/`image_pixel_size()` and
`text_component::set_pivot()` were added for the pass. The safe area is
plumbed (`ui_viewport::safe_insets`) but the renderer passes zero; reading
SDL's safe area, the Inspector anchor presets and driven-field display move
to Step 12. Also fixed: a text box shorter than one line (the demo titles,
one font size tall) drew nothing since Step 2; every overflow mode now
keeps the first line. `ui.scene` gains a Screen canvas with an anchored
menu of content-sized buttons, checked on both backends.

## Step 6. Clipping `[DONE]`

**Goal:** `UiMaskComponent` clips drawing and hit testing.

**Deliverables:** clip rectangles computed in layout, carried by sort
cells, draw-run breaks and scissor on both backends, culling of fully
clipped cells, internal-resolution scaling.

**Tests:** nested mask intersection; screenshot of clipped content on
both backends; batching still merges runs with the same clip rectangle
(draw-call counter); no effect on layers without masks (existing render
tests unchanged).

**Result:** as planned for drawing. The layout pass records each masked
object's clip (layer space, `ui_manager::clip_of()`); the geometry pass
culls cells outside it and tags the rest with a clip-space scissor that is
part of the batch key, and `draw_geometry_runs()` sets
`deferred_renderer::set_gpu_scissor()` when it changes (geometry, aux and
overlay passes). The scissor is given in clip space, so internal
resolution needs no extra scaling. A mask clips its descendants, not its
own object. Hit testing against clips arrives with input routing
(Step 7). Also fixed here: an offscreen render no longer lays the UI out
for its own view (it reuses the last layout), so a render texture of the
same scene cannot move its UI back and forth.

## Step 7. Input routing, interactables and buttons `[DONE]`

**Goal:** buttons react to mouse and touch with state images, sounds and
events, and UI clicks never reach the world.

**Deliverables:** `ui_manager::process_input()` before world picking
(hit test order, consumption, capture); `ui_interactable`
base with states and the `ColorTint`/`SpriteSwap` transitions; `UiButtonComponent`; `ui_click` and
`ui_state_changed` events and script routes; `genie.ui.is_pointer_over_ui`.

**Tests:** injected press/release clicks a button; release outside does
not; `Press` mode; repeat and hold-to-confirm timing with a fixed dt;
disabled ignores input and shows `disabled_image`; a button over a
clickable world object consumes the click (world `on_click` not called);
`"blocks_input"` rect consumes without being interactable.

**Result:** `src/game_ui/ui_widgets.{hpp,cpp}` (`ui_interactable`,
`UiButtonComponent`), `ui_manager::process_input()`, `ui_click` /
`ui_state_changed` routes (`on_ui_click`, `on_ui_state_changed`),
`genie.ui.is_pointer_over_ui()`, `audio_manager::play_ui_sound()`. The
Game view calls `process_input()` before world picking; when it consumes
the pointer, world hover and `pointer_click` are suppressed.
`src/game_ui/tests/test_ui_input.cpp` (9 tests) covers press/release,
release outside, `Press` mode, repeat, hold-to-confirm, sprite swap,
disabled, colour tint, `blocks_input`, masks and `click()` from code;
`test_script_manager.cpp` covers the script routes. The renderer hook
itself (ImGui pointer to `process_input()`, then world suppression) has no
automated test: the windowed `Session` cannot enter the Game view.
Moved on: the touch drag threshold to step 11 (it only matters with a
scroll view); the `"target"` and `"label"` fields and the `Animation`
transition to step 10. The demo HUD's Play/Options buttons are
`UiButtonComponent`s with hover/pressed sprites.

## Step 8. Actions and bindings `[DONE]`

**Goal:** widgets do things and show data without scripts.

**Deliverables:** `UiAction` and the action kinds of DESIGN 8.1 (except
`OpenPanel`/`ClosePanel`/`Back`, step 9); binding sources of DESIGN 8.2;
the `settings_store` and its engine-applied `settings:` keys; game time
scale and audio buses (DESIGN 9.5). (The Inspector action list and binding
editors moved to step 12, with the other editor work.)

**Tests:** each action kind against a test scene; relative and absolute
target paths inside a prefab instance; an action error logs and later
actions still run; two-way binding to `settings:` and `global:`, one-way
from `storage:`; a source
change does not fire `on_changed`; `audio.music_volume` changes the music
bus; time scale 0 stops physics and animation but not UI.

**Result:** `src/game_ui/ui_actions.{hpp,cpp}` (`UiAction`, every kind
but the panel ones; `UiButtonComponent::"on_click"`),
`src/game_ui/ui_bindings.{hpp,cpp}` (all seven sources, run by
`ui_manager::update_bindings()` each running frame after scripts),
`src/persistence/settings_store.{hpp,cpp}` (`genie.settings`,
`settings.json` next to the save slots, engine applier for
`audio.*_volume`, `locale.language`, `ui.scale`),
`src/config/game_time.hpp` (`genie.time.scale`/`unscaled_dt`, honoured by
physics, sprite and property animation, particles, coroutines and
scripts; Stop resets it) and the audio bus tree
(`audio_manager::set_bus_volume()`, `AudioSourceComponent::"bus"`). Tests:
`test_ui_actions.cpp` (9, including LoadScene/Save/SetLanguage against a
real session), `test_ui_bindings.cpp` (7), `test_settings_store.cpp` (5),
bus and settings-applier tests in `test_audio_manager.cpp`, the time
scale in `test_play_mode.cpp`, and `genie.time.scale`/`genie.settings` in
`test_script_manager.cpp`. Not done here: `ui.text_scale`,
`video.fullscreen` and `video.vsync` are stored but not applied yet
(moved to step 12, which owns the window safe area too); the
`"text_args"` collection takes no binding (only scalar fields); the
"source change does not fire `on_changed`" test moves to step 10, which
adds `on_changed` (step 8 checks that binding writes run no action list).
The prefab-instance path test is covered by relative paths, which do not
depend on where the subtree sits.

## Step 9. Panels, focus and navigation `[DONE]`

**Goal:** menus open and close as a stack and are fully usable with a
gamepad or keyboard.

**Deliverables:** `UiPanelComponent` and panel stack with modal
blocking, transitions and `pause_game`; `OpenPanel`/`ClosePanel`/`Back`
actions; built-in `UI` action map; focus, automatic and explicit
navigation, repeat; focus hidden on pointer use; `genie.ui` focus/panel
functions; `ui_focus_changed`, `ui_panel_*` events.

**Tests:** open/close/back order and focus restore; modal blocks pointer
and navigation below; automatic navigation picks the expected neighbour
in a 3x3 grid and a staggered layout; explicit overrides win; hidden and
covered widgets skipped; project `UI` map overrides the built-in one;
panel transitions run on unscaled time while paused.

**Result:** `src/game_ui/ui_panel.{hpp,cpp}` (`UiPanelComponent`:
`open()`/`close()`/`is_open()` requests), `src/game_ui/ui_navigation.{hpp,cpp}`
(neighbour picking, direction repeat, the built-in `UI` map installed by
`genie::context`, `read_ui_nav_input()`), `nav_mode`/`nav_up..right` on every
interactable, and in `ui_manager`: the per-canvas panel stack (hide below,
pop back, focus memory, `pause_game` through `game_time`), modal pointer
blocking, `Fade`/`Scale`/`Slide*`/`Animation` transitions on the unscaled
frame time (slides through layout offsets), one focus scope per session
(front navigable canvas, its top panel), Tab/submit/cancel, and the
`Selected` state. Actions `OpenPanel`, `ClosePanel` (no target: own panel)
and `Back`; `genie.ui.focus/focused/open/close/top_panel/back`; events and
script callbacks `ui_focus_changed`, `ui_panel_opened`, `ui_panel_closed`.
The renderer feeds the `UI` actions to `process_input()`. Tests:
`test_ui_navigation` (6: grid and staggered picks, repeat, built-in map,
project map override), `test_ui_panels` (14: stack order and focus restore,
pop back, requests and actions, modal pointer and focus trap, grid,
explicit/Horizontal overrides, hidden/disabled/None skipped,
Tab/submit/cancel, pointer hides focus, non-navigable canvas, pause with
unscaled fade, slide and scale), script `UiEventsReachTheWidgetsScript`.
Not done: Shift+Tab (no modifier chords in the input map); `Animation`
transitions follow the game time scale like every animation clip (DESIGN
5.6 notes).

## Step 10. Value widgets `[DONE]`

**Goal:** toggles, toggle groups and tabs, selectors, sliders, scrollbars
and progress bars.

**Deliverables:** `UiToggleComponent`, `UiToggleGroupComponent` (radio,
tabs with pages), `UiSelectorComponent` (including the `Languages`
source; `Resolutions` and `DisplayModes` move to step 12 with the
`video.*` appliers, which need the display API), `UiSliderComponent`,
`UiScrollbarComponent`, `UiProgressBarComponent`; the interactable
`"target"` and `"label"` fields and the `Animation` transition
(DESIGN 6.1, moved from step 7); `ui_value_changed` /
`ui_value_committed` events and routes.

**Tests:** toggle on/off with checkmark and image swap; group
exclusivity and `allow_none`; tab pages shown/hidden and paged with
shoulders; selector wrap, ends disabled, translated option labels update
on language change; slider drag, track click, step snapping, all four
directions, navigation stepping and `on_committed` once; progress bar
smoothing, damage trail and gradient with fixed dt.

**Result:** `src/game_ui/ui_value_widgets.{hpp,cpp}` (the six components,
`ui_format_value`, `ui_gradient_at`) and, in `ui_manager`: user edits that
write the value, run `"on_changed"` (toggles also `"on_turned_on/off"`,
sliders `"on_committed"` once per drag or navigation run) and publish
`ui_value_changed`/`ui_value_committed`; a per-frame sync of checkmarks,
on/off images, group exclusivity and `"value"`, tab pages, selector
labels/arrow buttons/pips, slider and scrollbar fills and handles, progress
smoothing, trail and gradient; pointer drag and track clicks; navigation
consumed along a slider's, scrollbar's or selector's axis; shoulders page
tabs. Interactables gained `"target"`, `"label"`, `"label_colors"`,
`"state_animations"` and the `Animation` transition. Script callbacks
`on_value_changed(value)`/`on_value_committed(value)`. Tests:
`test_ui_values` (14: toggle checkmark/image and source writes, radio
exclusivity and `allow_none`, tabs and shoulders, selector ends/wrap/
arrow buttons/by-value and key labels, `Languages` source and
re-translation, slider drag/snap/commit, `Step` track click, navigation
commit, four directions and `fill_amount`, percent format with a two-way
settings binding and no actions on source writes, scrollbar page and
drag, progress smoothing/trail/gradient, value format, target/label/
animation), script `UiEventsReachTheWidgetsScript`. Deviations: DESIGN
6.4 implementation notes (no `checkmark_fade`, selector `"value"` instead
of `"bind_by_value"`, no navigation acceleration).

## Step 11. Scroll view, dropdown, text input, tooltip, input prompt `[DONE]`

**Goal:** the remaining widgets.

**Deliverables:** `UiScrollViewComponent` (drag, wheel, inertia,
elasticity, scrollbars, snap, follow focus, and the touch drag threshold
of DESIGN 5.7), `UiDropdownComponent`,
`UiTextInputComponent` (SDL text input, IME area, editing keys,
selection, content types, suspended text bindings),
`UiTooltipComponent`, `UiInputPromptComponent` (the built-in glyph
atlases moved to Step 12, with the other built-in art).

**Tests:** scroll clamping/elastic/inertia with fixed dt; button inside
a scroll view clicks on tap and scrolls on drag; follow-focus scrolls a
focused item into view; dropdown opens as modal, selects, cancels;
text input editing, max length in code points, `Integer` filtering,
password masking, IME composition event; `w` typed in a field does not
trigger a `w` action; tooltip delay and placement inside the canvas;
prompt glyph switches with the last device.

**Result:** `src/game_ui/ui_complex_widgets.{hpp,cpp}` (the five
components, `ui_prompt_text`), `ui_scroll.{hpp,cpp}` (range, rubber band,
elastic, inertia, reveal), `ui_text_edit.{hpp,cpp}` (code-point caret and
selection, content-type filters, masking) and `ui_manager_widgets.cpp`
(shared helpers moved to `ui_manager_detail.hpp`): drag past 10 units
taking the press from a button, wheel and right stick (`ui_scroll` in the
built-in `UI` map), scrollbar and `normalized_position` sync, snap, follow
focus (and navigation to widgets scrolled out of view); dropdown lists
cloned, sized and opened as modal panels; text editing started by click or
submit, editing keys, clipboard hooks, caret/selection quads, IME area,
`ui_submit` (script `on_ui_submit(text)`); prompt glyphs and inline
`@prompt:` arguments; the canvas tooltip. `input_manager` gained
`set_text_input_active()`, `last_device()`, `gamepad_family()` and
`action_controls()`; the renderer passes the wheel, typed text and editing
keys, starts SDL text input and passes a string measurer to `layout()`.
Tests: `test_ui_complex` (20: scroll math, text editing, prompt text, text
key suspension, last device and bindings, tap vs drag, elastic/clamped,
wheel and scrollbars, follow focus, snap, dropdown select and cancel, text
input edit/IME/submit, caret placement and content types, clipboard,
prompt glyphs, tooltip delay and placement). Deviations: DESIGN step 11
implementation notes (after 6.13): no IME composition from the ImGui
backend, caret/selection as quads, `AutoHideAndExpandViewport` does not
resize, glyph atlases in Step 12.

## Step 12. Built-in prefabs, editor and MCP `[DONE]`

**Goal:** designers build UI from the Create menu and edit it visually.

**Deliverables:** built-in widgets as compiled recipes building unlinked,
untextured subtrees (DESIGN 6.14; the generated textured art moves to
Step 13's demo `ui.atlas`);
Create > UI submenu (creates the UI layer and canvas when missing); Rect
tool gizmo (edge, corner and body handles; anchor handles and sibling
snapping deferred); Inspector anchor presets and "driven by UI layout"
greyed fields (moved from Step 5; greyed rather than read-only, since
wish's inspector has no per-field read-only flag); the window safe area (`SDL_GetWindowSafeArea`)
passed to the layout pass (moved from Step 5); built-in glyph atlases
for `UiInputPromptComponent` (moved from Step 11); Inspector action list
and binding editors and the `ui.text_scale`, `video.fullscreen` and
`video.vsync` settings appliers (moved from Step 8) and the selector's
`Resolutions`/`DisplayModes` option sources (moved from Step 10); Scene bar aspect and language preview; `$$` key picker; MCP
`list_strings`/`get_string`/`set_string`/`preview_language`;
`docs/game_ui.md` and `docs/localization.md`, rows in `README.md`'s
Further Documentation table and its Features list.

**Tests:** each Create > UI entry instantiates a working widget (editor
command tests, undo); Rect tool drag changes offsets with undo; language
preview re-resolves editor text; MCP string tools edit the `.lang`
source and rebake.

**Result:** `src/game_ui/ui_widget_recipes.{hpp,cpp}` (19 compiled
recipes) and `insert_object_command`; Create > UI with canvas/layer
placement in one undo group (`object_templates`). Settings appliers for
`ui.text_scale` and the video keys (`src/render/video_settings.*`,
`src/render/sdl3_window_video.*`, `apply_video_request()`/
`display_modes()`/`window_safe_area()` on both renderers, player only),
`Resolutions`/`DisplayModes` option sources and the safe-area insets.
`ui::anchor_presets()`/`rebase_anchors()` and the Inspector's Anchors combo;
driven fields greyed (`field_decorator_for`); `ui_parent_rect()` and the
canvas's laid-out rect. Rect tool (`transform_tool::rect`, `T`;
`ui::drag_rect_handle`/`hit_rect_handle`). Scene bar Language menu
(shipped languages and `qps`). `src/editor/string_sources.{hpp,cpp}`
(`.lang` discovery and edits, `set_strings_file_command` rebaking in
process) and `src/mcp/tools_strings.cpp`. `docs/game_ui.md`,
`docs/localization.md`, README rows and Features entry. Tests:
`test_object_templates` (Create > UI), `test_ui_complex` (recipes work,
video settings, option sources, text scale), `test_ui_layout` (presets,
rect handles), `test_inspector_window` (presets in one undo step),
`test_transform_gizmo` (Rect tool drags with undo), `test_editor_shell`
(Rect tool and Language menu), `test_mcp_strings` (list, set with rebake,
reload and undo, refusals). Deviations: built-in widgets are untextured
recipes rather than prefab assets, and the textured skin and the
input-prompt glyph atlases move to Step 13's generated art; driven
fields are greyed, not read-only (wish's inspector has no per-field
read-only flag); the Rect tool has no anchor handles or snapping; the
Scene bar aspect preview is deferred (the Game view's own size previews
an aspect, and a second layout size would make the Scene and Game views
fight over the UI); the `$$` key picker and dedicated action list/binding
editors are deferred: action lists and `"<field>_binding"` strings are
edited with the generic Inspector, and keys are found with
`list_strings`.

## Step 13. Demo scene `[DONE]`

**Goal:** the demo shows a complete localized menu and HUD with no UI
scripts.

**Deliverables:** `projects/demo/assets/scenes/ui.scene` per DESIGN
section 14, a generated `ui.atlas` skin and input-prompt glyph atlases
(moved from Step 12), `en`/`es`/`fr`/`ja` strings and a CJK fallback font, hub
link, `.info` sidecar.

**Tests:** `tests/test_demo_ui.cpp` screenshots the scene on both
backends in `en`, `ja` and `qps`, at 16:9 and 4:3; a scripted automation
run (Python `Session`) navigates Options with gamepad actions, moves the
music slider and checks `storage:audio.music_volume`, switches language
and checks a label.

**Result:** `tools/demo_content/scenes/ui.py` builds `scenes/ui.scene`
(the former draw-modes showcase is now `ui_draw_modes.scene`): title menu
with prompt hints, tabbed Options (Audio sliders, Video fullscreen and
resolution dropdown, Game language selector, text-size slider and name
input, all bound to `settings:`), a credits scroll view, a modal Quit
confirmation (LoadScene to the hub) and a sliding HUD (health bar with a
damage trail, plural coin count, formatted score), over a small level.
The `ui` atlas (`sprites/ui.py`) gains the skin (checkbox, slider, tab,
field, scrollbar, arrows, a tintable `solid`) with nine-slice borders and
keyboard/Xbox/PlayStation/Nintendo/generic prompt glyphs named
`<family>-<control>`. Strings in en/es/fr/ja; `GenieSpritePx` gains
Latin-1, Latin Extended-A and the pseudo-localization letters
(`font.py`), and Japanese swaps in a Noto Sans CJK JP subset
(`cjk_font.py`, OFL) through `i18n/ja.fonts`. Hub entry "Game UI",
`ui.info`. Tests: `tests/test_demo_ui.cpp` (both backends: en at 16:9,
ja and qps captions, en at 4:3) and `bindings/python/tests/test_demo_ui.py`
(opt-in automation). Fixes found on the way: unset well-known settings
read the engine's current state (`settings_store` default provider, never
stored), so bound widgets no longer pin the language or window size in
`settings.json`; a selector keeps an unlisted bound value instead of
writing a replacement back; `link_parents()` links deserialized
components to their objects, so a loaded object's pose re-indexes its
culling cells (a sliding panel's meshes had stayed culled). Deviations:
the automation test drives the menu with the pointer (injected keys never
reach `input_manager`, which polls SDL's keyboard state; keyboard/gamepad
navigation stays covered by the C++ navigation tests) and checks
`settings:audio.music_volume` (there is no `storage:` copy); the Game tab
has a text-size slider instead of a UI-scale slider; the HUD shows fixed
values (the demo level has no gameplay to bind to).

## Completion criteria

- Every component of DESIGN section 10.1 is registered, saved with
  scenes and prefabs, editable in the Inspector and reachable from scripts
  and RMI.
- The demo's title, options, credits and HUD work with mouse, touch,
  keyboard and gamepad, with no UI scripts.
- Changing the language at run time updates every visible string and
  re-flows layouts in the next frame; `qps` shows no un-bracketed strings
  in the demo.
- Baked string tables are binary `StringTable` resources; the build
  reports missing keys and placeholder mismatches.
- Existing render, scripting and input tests pass unchanged; new tests of
  every step pass on `sdl3_gl` and `sdl3_gpu`.
- `README.md`, `docs/`, `spec/INDEX.md` and the affected subsystem
  designs (03, 07, 12, 23, 34, 42) note the additions.
