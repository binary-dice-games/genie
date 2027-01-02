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
| `UiTouchControlsComponent`, `UiTouchButtonComponent`, `UiTouchStickComponent` | On-screen buttons and analog sticks for touch screens ([below](#touch-controls)). |

Text is a `TextComponent`; images and nine-sliced frames are a
`SpriteComponent` with `"draw_mode"` `Sliced`, `Tiled` or `Filled`. Without an
image it is an area in its color: a bar, a backdrop, a curtain.

### Pictures from one sheet

Asset packs often put frames, bars and icons of many sizes on one image. Keep it whole
and name the rectangles to cut out in the `.meta` of the atlas:

```json
{"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "ui"}],
 "output_name": "ui", "filter": "nearest", "padding": 2,
 "slices": [{"image": "sheet", "pieces": [
   {"name": "window", "rect": [16, 16, 48, 48]}, {"name": "bar", "rect": [16, 80, 48, 16]}]}],
 "borders": [{"image": "window", "border": [8, 16, 8, 8]}]}
```

`rect` is `[x, y, width, height]` in pixels from the top left. Each piece is then an image like
any other (`textures/ui.atlas#window`): `borders` makes it a nine-slice, `pivots` moves its
pivot. Names cannot contain `_`. A sheet of equal cells needs no names:
`"tile_size"`, with `"offset"` and `"spacing"`, cuts them all ([tilemaps.md](tilemaps.md#making-a-tileset)).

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

## Touch controls

Buttons and analog sticks on the screen, like those of other phone games. They
drive [input actions](../spec/12_input/DESIGN.md), so the game's scripts stay as they are.

1. **Create > UI > Touch Controls** makes the usual set: a stick at the left and two
   buttons at the right. *Touch Stick* and *Touch Button* add one more.
2. Set the **Action** of each: `Player/Move`, `Player/Jump`, ...
3. Give them your pictures: a stick is a *Base* and a *Knob* in it, a button one image
   and a label. Their *Pressed* and *Disabled* looks work like those of a button.
4. Try it with `--platform=android`: the mouse is one finger then.

| Component | Field | Meaning |
|---|---|---|
| `UiTouchControlsComponent` | `show` | `Touch`: on touch screens, unless a gamepad is in use; a computer shows them once its screen is touched. They stay while a [local player](input.md#local-players) has the device `touch`, whatever the others use. `Always`: on every device. |
| Button and stick | `action` | `"<map>/<action>"`, or an action's name in any map. The control is *Disabled* while no enabled map has it. |
| `UiTouchButtonComponent` | `value` | What an axis action gets while it is held, e.g. -1 for left. |
| `UiTouchStickComponent` | `axes` | `Both`, `Horizontal` or `Vertical`. |
| | `floating` | The base jumps to where the finger goes down. Make the stick's rect large, e.g. the left half of the screen. |
| | `travel` | The knob's way to full tilt; 1 is the radius of the base. |
| | `dead_zone` | The tilt that counts as none. |

- A finger takes a control where it goes down in the control's rect, and keeps it
  wherever it moves until it lifts. Several fingers hold several controls.
- What a finger holds is no touch, gesture or click for the rest of the game. A
  widget drawn in front of a control keeps its own touches.
- The group shows and hides its object while the game runs, so set `visible` on a
  control in it and not on the group. It also hides while a panel is open in front of it,
  and after `genie.input.show_touch_controls(False)`.
- The canvas keeps them out of notches (*Respect Safe Area*).
- While the first finger holds a control, the next one beside them is the pointer: it
  presses ordinary widgets, such as a pause button, and clicks in the world. There is one
  pointer at a time.

A game that needs no look of its own can have plain controls from its settings alone:
[platforms.md](platforms.md#touch-controls).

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
  Modal Dialog, Touch Controls, Touch Button, Touch Stick). They are untextured, tinted meshes: restyle them, then save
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
