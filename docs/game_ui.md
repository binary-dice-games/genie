# Game UI

Menus, HUDs and dialogs built from scene components, with no UI scripts.
Widgets are ordinary objects on a layer: they render, sort, animate, save and
instance as prefabs like everything else. Design and field reference:
[spec/44_game_ui/DESIGN.md](../spec/44_game_ui/DESIGN.md).

## Quick start

1. **Create > UI > Button** in the editor. Without a canvas this also
   creates a screen-space `UI` layer and a `Canvas` object; with a canvas (or
   anything inside one) selected, the widget goes there.
2. Select the button and pick the **Rect tool** (`T`) to drag its edges,
   corners or body, or choose an **Anchors** preset in the Inspector.
3. Add a script to the button that defines `on_click(event)` (for example
   `genie.ui.open_panel(...)`).
4. Press Play: the button works with mouse, touch, keyboard and gamepad.

The demo's `scenes/ui.scene` (hub entry "Game UI") is a complete title menu, tabbed options
screen bound to the settings, credits scroll view, confirm dialog and HUD,
skinned from the `ui` atlas and localized in en/es/fr/ja (the Game tab's
Language selector switches it).

## Building blocks

| Component | Role |
|---|---|
| `UiCanvasComponent` | Root of a UI tree. `Screen` canvases follow the window (reference resolution, safe area); `World` canvases have a size in world units. |
| `UiRectComponent` | Anchors, offsets and pivot inside the parent rect. Writes the object's pose position and its mesh/text box, so every other system keeps working. |
| `UiLayoutComponent` | Arranges the children: horizontal, vertical or grid, with padding, spacing and size modes. |
| `UiMaskComponent` | Clips descendants to the rect (scissor). |
| `UiPanelComponent` | A screen or popup on the canvas's panel stack: open on start, modal, transitions, pause the game, back closes. |
| `UiButtonComponent`, `UiToggleComponent`, `UiToggleGroupComponent` | Clickable and on/off widgets; a toggle group makes radio buttons and tabs. |
| `UiSelectorComponent`, `UiDropdownComponent` | Pick one option from a list (arrows or a popup list). |
| `UiSliderComponent`, `UiScrollbarComponent`, `UiScrollViewComponent` | Ranges and scrolling content. |
| `UiProgressBarComponent` | A filled bar driven by a value or a binding. |
| `UiTextInputComponent` | Single- or multi-line text entry (IME, clipboard). |
| `UiInputPromptComponent` | Shows the key or button bound to an input action for the current device. |
| `UiTooltipComponent` | A delayed popup on hover or focus. |

Text is a `TextComponent`; images and nine-sliced frames are a
`SpriteComponent` with `"draw_mode"` `Sliced`, `Tiled` or `Filled`.

Use `sort_mode` `Index` on screen-space UI layers so elements draw in
hierarchy order.

## Layout

An element's rect is its anchors (fractions of the parent rect) plus its
offsets (units): equal anchors pin a fixed-size element to a point, apart
anchors stretch it. Layout is y-down; `offset_min` is the top-left corner.
Under a `UiLayoutComponent` the layout places the children instead, and the
Inspector greys the fields it drives ("Driven by UI layout"). Edits to those
fields are overwritten by the next layout pass.

A `ReferenceResolution` canvas authors everything at its
`"reference_resolution"` and scales with the window (`"match"` chooses
between width and height). The player's `ui.scale` and `ui.text_scale`
settings scale the whole UI or only its text.

## Widget events

Widgets raise events on their own object; a script on it handles them in
code. There are no editor-side action lists.

| Handler | Called when |
|---|---|
| `on_click(event)` | A button (or any widget) is clicked. |
| `on_toggle(value)` | A toggle is turned on or off by the player. |
| `on_value_changed(value)` / `on_value_committed(value)` | A widget's value changes / settles. |
| `on_submit(text)` | A text input is submitted. |
| `on_scrolled(position)` | A scroll view or scrollbar moves. |
| `on_ui_panel_opened(event)` / `on_ui_panel_closed(event)` | A panel is opened or closed. |

References between UI objects are stable object ids, set with the
Inspector's object picker (drag from the Hierarchy).

**Bindings.** A widget value bound with `"<field>_binding": "{{source}}"`
follows (and for two-way sources writes) the source:

| Source | Example |
|---|---|
| `settings:<key>` | `settings:audio.music_volume` (two-way, saved) |
| `storage:<key>` | `storage:best_time` (script storage, read only) |
| `global:`/`scene:`/`self:` + `<path>.<component>.<field>` | `scene:/Player.HealthComponent.hp` |
| `loading:progress`, `engine:<name>` | `engine:fps`, `engine:language` |

The engine applies the well-known settings itself: `audio.master_volume`,
`audio.music_volume`, `audio.sfx_volume`, `locale.language`,
`video.fullscreen`, `video.vsync`, `video.resolution`,
`video.display_mode`, `ui.scale` and `ui.text_scale`. Selectors list
`Languages`, `Resolutions` and `DisplayModes` as option sources, so an
options screen is pure data.

## Input and focus

Pointer input goes to the UI first, then to the world. Keyboard and gamepad
move focus with the `ui_navigate`, `ui_submit` and `ui_cancel` actions
(automatic spatial navigation, or explicit neighbours per widget). A modal
panel blocks everything below it and traps focus. `ui_cancel` closes the top
panel when it has *Close On Back*, but not with the press that opened it, so
Escape can be a game's pause key too.

## Scripts and events

Scripts receive `on_ui_click`, `on_value_changed`, `on_value_committed`,
`on_ui_submit`, `on_ui_state_changed`, `on_ui_focus_changed`,
`on_ui_panel_opened`/`on_ui_panel_closed` and `on_language_changed`.
`genie.ui` offers `focus`, `focused`, `open`, `close`, `back`, `top_panel`
and `is_pointer_over_ui`. See [scripting.md](scripting.md).

## Editor

- **Create > UI**: Canvas and the built-in widgets (Panel, Text, Image,
  Button, Toggle, Switch, Radio Group, Tabs, Selector, Dropdown, Slider,
  Scrollbar, Scroll Views, Progress Bar, Text Input, Input Prompt, Tooltip,
  Modal Dialog). They are untextured, tinted meshes: restyle them, then save
  your skin as prefabs.
- **Rect tool** (`T`): edge, corner and body handles; Ctrl rounds to whole
  units; one undo step per drag. Diamonds mark the anchors.
- **Inspector**: the Anchors preset combo keeps the element where it is.
  Drag images and sounds from the Assets panel, and referenced objects
  (target, page, handle, Focus Up/Down/Left/Right, ...) from the Hierarchy,
  onto their slots; the trash button clears one.
- **Scene bar > Language**: preview the game's text in any shipped
  language or in the pseudo-locale `qps` (see
  [localization.md](localization.md)).

## Testing a UI

Automation (see `CLAUDE.md`) drives a running game from C++ tests: pointer
events on the Game view (the renderer's `automation_backend`), and the
`ui_manager` RMI methods `request_focus`, `request_open`/`request_close`, `back`,
`focused` and `top_panel` (object ids) for deterministic checks. Injected
key events reach ImGui but not `input_manager`, which polls SDL's keyboard
state, so drive the game with the pointer.
`tests/test_demo_lighting.cpp` and `tests/test_demo_ui.cpp` show how to
screenshot a scene on both renderers.
