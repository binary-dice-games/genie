# 09_editor — editor windows and tools (`src/editor`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

The editor's workspace and look (the docked `EditorShell`, menus, toolbars,
shortcuts, icons, theme, play mode) are designed in
[../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md); this document keeps
the command/selection/refresh model and each panel's behavior, updated to
the restyled panels.

## 1. Overview

`src/editor/` is a Unity/Godot-style game editor for genie: a Hierarchy
window (scene tree, create/remove, drag-and-drop reparenting, multi-select),
an Inspector window (reflection-driven component/field editor, including
editing a picked asset's settings), a transform-gizmo
toolbar plus viewport click-to-select and camera pan/zoom, an asset browser,
and a navigation-mesh bake/test panel. Editor windows are server-side
`wish::form`s: a `genie::client` instantiates them over RMI (setting at most
a `"scene"` field), and from then on they read and mutate `genie::context`
directly on the server — the client never ships scene data to them (see the
root [DESIGN.md](../01_core_architecture/DESIGN.md#architectural-decisions)).

This directory has its own `DESIGN.md`/`PLAN.md` as a deliberate exception to
genie's normal single-root-`DESIGN.md` convention (see root
[CLAUDE.md](../../CLAUDE.md)): the editor is a distinct subsystem layered on
top of the runtime engine, not part of it.

Two architectural rules apply to every editor component:

1. **No direct field edits.** Every scene mutation goes through
   `bison::dynamic` operations (create/remove object, set a field, call a
   method) recorded as an undoable/redoable command in `editor_manager`
   (§2). The one calibrated exception is continuous drag input: a gizmo
   drag calls `pose_component`'s own setters directly, once per frame, for
   live visual feedback, and defers a single undoable command to the drag's
   end (§5) — an undo entry per dragged frame would be noise, not a
   meaningful edit boundary. The end state is always exactly what the
   command queue would have produced field-by-field; only the granularity
   of what's undoable changes.
2. **No direct component-to-component calls.** UI components talk only
   through `genie::event_manager` pub/sub channels, so e.g. the Inspector
   can react to a selection change without knowing the Hierarchy window
   exists. The one deliberate exception is the `Viewport`: it reads
   `editor_manager::current_selection()`/`current_tool()`/etc. directly,
   every render frame, rather than subscribing to a channel — see §2's
   "why no event" note for why a push notification would be redundant here.

### Object addressing: stable id, not a positional path

A path made of nested collection keys (e.g. "layer L → child 2 → child 0")
breaks the moment an object is reparented — routine once drag-and-drop
reparenting exists — and anything holding that path (a script, a saved
selection, a future prefab link) would silently point at the wrong node.
This is an **engine-level scene-graph property**, not editor-only: gameplay
code needs the same guarantee.

- `object` (`src/scene/object.hpp/.cpp`) has an `"id"` field
  (`bison::key_t`), assigned once by `object::create(name)` and never
  reassigned. Every object-creating call site must go through
  `object::create()` so nothing forgets to set it — a raw
  `dynamic::instantiate<object>(...)` silently leaves `"id"` at its `0`
  sentinel, which cannot be resolved back by `object_ref` (a real bug this
  surfaced once, see §5's picking section).
- `scene` (`src/scene/scene.hpp/.cpp`) holds an id → `object*` index:
  `void reindex_objects();` (O(n) full-tree rebuild) and
  `object* find_object(bison::key_t id) const;` (O(1), `nullptr` if
  unknown). Rebuilt from scratch after every structural change — no
  incremental bookkeeping, no owning-scene backpointers on `object`/`layer`
  — acceptable because structural changes are rare relative to lookups.
- `src/editor/scene_path.hpp/.cpp` is a thin addressing wrapper over that
  index — the id and index themselves live in `src/scene/`, not here:
  ```cpp
  struct object_ref { bison::key_t scene_name; bison::key_t object_id; };
  bool operator==(const object_ref&, const object_ref&); // same scene, same id
  object* resolve_object(context&, const object_ref&);
  layer*  resolve_layer(context&, bison::key_t scene_name, bison::key_t layer_key);
  ```
  Layers keep plain name-based addressing (their own collection key under
  `scene::"layers"`) — layers are a flat, non-reparentable collection, so a
  positional key is already stable for them; only `object` addressing needed
  the id scheme.

Removal needed engine-level primitives that didn't exist before the editor:
`remove_collection_entry(dynamic& owner, key_t field_name, key_t entry_key)`
(`src/scene/object.cpp`, the inverse of `set_collection_entry()`) and
`layer::remove_subtree(object&)` (`src/scene/layer.cpp`, evicts an object's
and its descendants' cells from the layer's quad-tree with no reinsert).

## 2. Command pattern & undo/redo

`editor_manager` (`src/editor/editor_manager.hpp/.cpp`, registered as
`"__GenieEditorManager"`) is a per-session singleton on `genie::context`
alongside `scene_manager`/`asset_manager`/`event_manager`, and is the hub
every editor window routes mutations and selection through.

```cpp
bool execute(context&, std::unique_ptr<editor_command> cmd, uint64_t merge_id = 0);
bool undo(context&);
bool redo(context&);
bool can_undo() const;
bool can_redo() const;
```

Two `bison::synchronized<std::vector<std::unique_ptr<editor_command>>>`
stacks. `execute()` runs `cmd->redo(ctx)` synchronously, pushes onto the
undo stack, and clears the redo stack (standard "a new action invalidates
pending redo"). `undo()`/`redo()` pop/push symmetrically.

History view (spec/29_undo_history/DESIGN.md): `execute()` captures each
command's descriptive `label()` before running it; `history()`,
`jump_to()`, save points (`mark_saved()`, `is_saved()`), `collapse_before()`
and the `"on_editor_history_changed"` channel serve the History panel and
MCP. A non-zero `merge_id` equal to the previous execute's folds a
consecutive edit of the same property into the top entry (`try_merge()`),
so the Inspector's number drags and name typing are one undo step each:
Ctrl+Z undoes the whole edit.

### Command types

`src/editor/editor_command.hpp/.cpp` defines a small, closed set of
primitive kinds — every scene mutation the editor makes goes through one of
these, never a generic closure-based command:

```cpp
class editor_command {
 public:
  virtual void redo(context&) = 0;
  virtual void undo(context&) = 0;
  virtual std::string description() const = 0;
};
class create_object_command;       // parent (layer/optional parent object), new object's class + name
class remove_object_command;       // target; clones before removal for undo
class reparent_object_command;     // moves target between parents, no clone -- id/subtree survive untouched
class add_component_command;       // target, component class key
class remove_component_command;    // target, component class key; clones before removal for undo
class set_field_command;           // target [+ optional component class], field key, new value
class set_asset_field_command;     // (asset_class, asset_name) [+ optional nested field], field key, new value
class call_method_command;         // target [+ optional component class], redo method+params, undo method+params
```

Key design points:

- **Components reuse the create/remove shape one level deeper.**
  `add_component_command::redo()` calls
  `dynamic::create_instance("genie"_key, component_class)` then
  `object::set_component()`; `undo()` calls the same
  `remove_collection_entry()` the object-level commands use, on the
  `"components"` field. `remove_component_command` clones the component
  (preserving field edits) before removing.
- **A component field is still "a field in the object's tree," just one
  level deeper.** `set_field_command`/`call_method_command` take an
  optional `component_class`; when set, `redo()`/`undo()` resolve through
  `object::find_component(component_class)` instead of operating on the
  target directly. This is why there is no separate "set component field"
  command kind.
- **`reparent_object_command` never clones.** Unlike remove (which destroys
  the original, so a clone preserves it for undo), reparenting detaches and
  reinserts the *same* `dynamic_ptr` — the exact object §1's stable-id
  guarantee is about. Built from the same primitives as create/remove:
  `remove_collection_entry()`, `object::add_child()`/`layer::add_object()`,
  and a shared `attach_object()`/`evict_from_quad_tree()` helper pair
  (`editor_command.cpp`, anonymous namespace) — `attach_object()` relinks
  parent/layer backpointers and reindexes after insertion;
  `evict_from_quad_tree()` evicts quad-tree cells before detaching, without
  reindexing (reindexing must happen only after the caller has actually
  removed the object from its old parent's collection). The command does
  **no validation of its own** — self-drop, dropping onto a descendant, and
  no-op drops are the caller's responsibility (§3's "Reparenting via
  drag-and-drop") — the same trust
  boundary `remove_object_command` has with its caller-supplied parent
  addressing.
- **Assets are addressed by `(class, name)`, not `object_ref`.** An asset
  (e.g. a post effect, spec/34) isn't part of any one object's tree —
  several objects may reference it by name — so `set_asset_field_command`
  re-resolves the target via `context::asset_manager::find()` fresh in both
  `redo()` and `undo()` rather than caching a pointer. A sprite's surface is
  not an asset: its image and shader are `sprite_component` fields
  (spec/42_sprite_surface), set through the mesh's `set_image()`/
  `set_shader_name()` with `call_method_command`.
- **`create_object_command` caches its created `dynamic_ptr`** on first
  `redo()` and reuses it on every subsequent `redo()` (e.g. after an
  `undo()`), rather than generating a fresh object each time — otherwise
  redo-after-undo would create an unrelated object. It takes an
  `object_class` key (default `"Object"_key`) so the Hierarchy window's
  create-by-class picker (§3's "Create-by-class picker") can instantiate any registered `object`
  descendant, not just a plain `object`.

### Command groups, revision and active scene

`begin_group(label)`/`end_group()`/`abort_group(ctx)` collect the commands
`execute()` runs in between into one `group_command`, so a multi-step action
(an MCP tool call, `spec/22_mcp_server/DESIGN.md`) is one undo step. Commands
run immediately while grouped; `abort_group()` undoes them in reverse. The
caller holds the session write lock for the whole group, and only one group
may be open. `revision()` counts every `execute`/`undo`/`redo`;
`active_scene()` is the scene tools default to, which the EditorShell follows
(and sets). `create_scene_command` covers scene creation. `set_field_command` also marks the object dirty in its
layer's quad-tree.

### Selection is not undo-tracked

`select()`/`toggle_selection()`/`set_selection()`/`clear_selection()` are
deliberately outside the command queue — selection is transient UI state,
not a scene mutation (matches how Unity treats
`Selection.activeGameObject`).

The selection is really an **ordered set**
(`bison::synchronized<std::vector<object_ref>>`, insertion order, no
duplicates enforced by the manager):

```cpp
void select(object_ref);                        // replace-with-one (plain click)
void toggle_selection(object_ref);               // add/remove one (ctrl-click)
void set_selection(std::vector<object_ref>);      // wholesale replace (shift-click range, computed by caller)
void clear_selection();
std::optional<object_ref> current_selection() const;  // the *primary* selection: selected_objects().back()
std::vector<object_ref> selected_objects() const;
bool is_selected(const object_ref&) const;
```

`current_selection()` keeps a single-object contract for consumers that
only ever care about one object regardless of how many are selected (the
Inspector's field display, the transform gizmo, viewport click-to-select):
it returns the most recently added entry, the same object a single plain
`select()` would have produced — so none of those consumers needed to
change when the selection became a set. Only the Hierarchy window (which
owns row order) computes shift-click ranges; `editor_manager` has no notion
of "rows" and cannot compute a range itself.

Other transient, non-undo-tracked, no-event state lives alongside selection
on `editor_manager`, each mirroring the same pattern (`synchronized<T>`,
explicit constructor initialization — see the gotcha below):

```cpp
void set_tool(transform_tool tool);              // none | move | rotate | scale
void set_debug_view(viewport_debug_view view);    // normal | wireframe | color_buffer | normal_buffer
void set_show_grid(bool show);
void set_show_nav_overlay(bool show);
void set_nav_test_path(std::vector<vec2> path);
```

None of these publish an event: `render_viewport_deferred()` already
re-derives everything they draw from
scratch on **every** render frame, so they read `current_tool()` etc.
synchronously each frame regardless of whether anything changed — a push
notification would be a strictly redundant second delivery path for
information the very next frame reads anyway. This is why the `Viewport` is
the one deliberate exception to rule 2 above.

**Gotcha**: `bison::synchronized<T>`'s default construction does not
reliably value-initialize a bare `enum class` the way it does
`std::optional`/`std::vector` (both always safely "empty" by construction).
`editor_manager`'s constructor explicitly sets `transform_tool`/
`viewport_debug_view` members rather than relying on default
initialization — a real bug (`current_tool()` returning uninitialized
garbage) was caught by a unit test before this fix landed. Any future
`synchronized<T>` member whose `T` has no inherently-empty default must do
the same.

### Event delivery is enqueue-only

Every mutating call ends with `event_manager::send(...)` — **never
`dispatch()`**. Dispatching synchronously at the point of `send()` would
risk deadlock (a handler could re-enter `editor_manager`/`event_manager`
while a caller up the stack still expects to be mid-mutation) and couple
every call to however long subscribers take to run.

Channels published: `"on_editor_scene_changed"_key` (payload-free; every
subscriber does a full refresh rather than interpreting a diff) after
`execute()`/`undo()`/`redo()`, and `"on_editor_select_object"_key` (payload
`{scene_name, object_id}`, or a null payload meaning "selection cleared")
after `select()`/`toggle_selection()`/`set_selection()`/`clear_selection()`.

**Dispatch has two drivers.** `hierarchy_window::on_event()` calls
`dispatch()` itself, *after* releasing its own session-lock scope (mirrors
how `FileDialog`'s own handlers mutate `ui_objects` only after a scoped lock
ends) — every other editor window's `on_event()` follows the identical
pattern, and this is still what delivers an event triggered by an editor
widget's own click. But a mutation triggered from *outside* any editor
widget's own event — e.g. `Viewport` click-to-select
(`try_select_object_at()`, `genie_ui_renderer.cpp`) — has no widget click of
its own to piggyback a `dispatch()` on. `render_viewport()` runs *inside*
`render_session()`'s `context_wlock`, and the handler both editor channels
ultimately drive (`refresh_from_scene()`) needs to acquire that same lock to
rebuild `ui_objects`/`children` — dispatching from inside a render function
would be a same-thread re-lock of a non-recursive `std::shared_mutex`, so
`render_viewport()` cannot dispatch its own selection change either.

This is what `genie::server::pump_editor_events()` (`src/server/`) is for:
a genuine per-session-per-frame hook, independent of any single widget's
event, callable from outside any render/dispatch context. It acquires each
session's write lock only long enough to read `event_manager`, then calls
`dispatch()` after releasing it — the same pattern
`hierarchy_window::on_event()` uses. `genie::server` runs it from its own
thread every 16 ms (~60 Hz), so a Viewport click-to-select reaches the
Hierarchy window/Inspector within a frame or two, the same as a Hierarchy
row click does, with no application code involved (tests turn the thread
off with `set_editor_event_pump(false)` and pump explicitly). Any future non-widget-triggered mutation (a timer, a call
from the host application through the C ABI) is covered by the same hook —
it does not need its own dispatch path.

### Recorded edits

While `animation_session` records, `execute()` turns a command that reports
`edited_properties()` (field writes and `ScriptSetter` method calls) into
animation keys: it undoes any live gesture value (`revert_live()`), applies
the command on screen and runs an `edit_animation_command` in its place. See
spec/37_animation_system/DESIGN.md section 7.2.

## 3. Hierarchy window and Layers panel

The scene tree is split over two panels: `layers_window` lists the scene and
its layers, `hierarchy_window` the objects of the **active layer** only, so a
large scene stays manageable. The active layer is `editor_manager`'s
(spec/25_camera_parallax/DESIGN.md section 3.3): clicking a layer row sets it, and
selecting an object anywhere, e.g. in a Scene view, makes its layer active, so
the Hierarchy always shows the primary selection.

`hierarchy_window` (`src/editor/hierarchy_window.hpp/.cpp`, registered as
`"HierarchyWindow"`) visualizes the layer's object tree and drives
create/remove/select/reparent, all through `editor_manager`. Built like
`FileDialog` (`wish::form`, hardcoded JSON layout via `wish::import_json()`
in `on_init()`), but reads `genie::context::scene_manager` directly
in-process rather than receiving pushed data, since genie's app has no RMI
transport between "editor" and "engine".

### Row model and rebuild flow

`refresh_from_scene()` reads `rows_` from the live scene and rebuilds the
widgets only if `tree_signature()` changed, that is, anything the tree shows
except names and the selection, which are written to the existing nodes. A
selection event does not even read the scene again, unless the selection
opened a collapsed row, moved to another layer, or the game plays
(`refresh_selection()`). Rebuilding on every click took 0.4 s with 500
objects (spec/68_editor_ui_performance). The tree has one nested
`TreeNode` per object of the active layer, each with its type icon
(`editor_icons.hpp`'s `object_icon()`), `open_on_arrow` (a label click
selects, only the arrow toggles) and `double_click_toggles: false` (a double
click frames the object instead). An empty tree says why (no objects, a sketch
layer, no match), and the search field's hint names the layer. In play mode a
locked `Globals` heading and its objects follow (spec/43_persistence). `rows_`
(a flat `std::vector<hierarchy_row>`) lists every node, collapsed or not, in
DFS pre-order, carrying just enough addressing (`object_ref`, owning layer
key, parent's `object_ref`, own collection key) to act on it; a subtree is
therefore always the contiguous run of rows after a node with greater depth.

It is called once at the end of `on_init()` and from the
`"on_editor_scene_changed"`/`"on_editor_select_object"` subscriptions.
There is deliberately no inline "I just mutated, let me refresh" branch:
every mutation goes through `editor_manager`, whose enqueued event triggers
the refresh. Expand/collapse is local UI state: a node's `toggled` event
updates the server-side `collapsed_` set (object ids) without a
rebuild, and a rebuild reads it for each node's `open`. Selecting a row
expands its ancestors, so wish's `TreeNode` can scroll it into view. A
non-empty search filter shows matching objects plus their ancestors, all
expanded.

`Table`/`TableRow` (the original row model) was replaced once wish's
`TreeNode` gained `clicked` with modifiers, `activated`, row-level
drag/drop and a `ContextMenu` child (21_editor_ux §12, W1).

### Layers panel

`layers_window` (`src/editor/layers_window.hpp/.cpp`, `"LayersWindow"`) is
docked above the Hierarchy. Its top line is the **scene row**: clicking it
selects the scene, whose fields the Inspector then shows, a `.prefab` dropped on
it becomes an instance in the active layer, and its two buttons add a layer and
a sketch layer. Below, one row per layer in draw order (the pencil icon marks a sketch, the
label shows its parallax); the active layer's row is cyan. A click selects the
layer and makes it active. The context menu has Frame Layer, Rename and Delete.
Rows reorder by drag and drop, and an object dragged onto one from the Hierarchy
moves to the top level of that layer (its own layer: un-nests it).

*Why the scene row is there:* the scene owns the layers, so it heads their
list, stays visible whichever layer is active, and keeps being the drop target
for prefabs. Considered: a button in the main toolbar or an Edit > Scene
Settings item (hidden from the tree it belongs to), and selecting the scene by
clicking empty space in the Scene view (nothing hints at it, and such a click
keeps the selection now).

Edits both panels and the shell's menus offer (delete, duplicate, add layer,
move dragged objects) are functions in `src/editor/scene_edits.hpp`. They walk
the scene rather than a panel's rows, so they also reach selected objects of
layers the Hierarchy does not show.

### Layer keys

`create_layer_command` keys a layer by its name. Renaming changes the name only,
so references stay valid, and the key of a free name can then still be in use:
the new layer, a sketch too, takes another one (`scene::free_layer_key()`)
rather than replace the renamed layer.

### Layer visibility and lock

Each layer row carries two icon buttons at its right end, via wish
`TreeNode`'s `row_buttons` (Button children drawn on the node's own row,
not as content): an eye toggling the layer's `"visible"` and a padlock
toggling its `"locked"`. Each click is one undoable
`set_layer_field_command`; the non-default state (hidden, locked) draws the
button `checked`. Hiding a layer hides it in every render pass, from
picking and from the viewport's component icons.

`layer::"locked"` (serialized, default `false`, no effect on the running
game) makes the layer and its whole subtree read-only in the editor. The
rule is enforced in one place, `editor_manager::execute()`: every command
answers `edits_locked_layer(ctx)` (create/remove/duplicate/reparent by
their source and destination layers; component, field, method and prefab
commands by their target's layer, via `is_object_locked()` in
`scene_path.hpp`), and a command that would edit a locked layer is refused
-- it never runs, never enters the undo stack, `execute()` returns `false`
and logs a warning. `set_layer_field_command` exempts `"locked"` and
`"visible"` so the row buttons keep working on a locked layer. Undo/redo of
commands already on the stack is not checked: the history stays consistent
and locking is itself an undoable step. MCP tools see a refusal as a
`wrong_state` error, which aborts their group.

The UI then avoids offering what would be refused: a locked layer's rows are
neither drag sources nor drop targets and their context menus keep only
Frame Selected; the Viewport neither picks its objects (a click falls
through to an unlocked object behind) nor draws a gizmo for them; the
Inspector shows them (and a locked layer) with `read_only`
`object_inspector`s, no Add Component and "locked" in the header line.

### Multi-selection

Ctrl-click toggles a row and Shift-click selects a range of visible rows; see
the "Multi-selection" section at the end for dragging, transforms and the
Inspector.

### Reparenting via drag-and-drop

Every object node is a drag source (`drag_type`/`drag_payload` carrying the
object's stable id as a decimal string) and a drop target: the middle of a row
nests the dragged object under it, its top or bottom edge places it beside it.
A layer row of the Layers panel makes it a top-level object of that layer.
`move_dragged_objects()` (`scene_edits.hpp`) serves both. It rejects sketch and
locked layers, a self-drop and a drop onto the dragged object's own
descendant before executing any `reparent_object_command`.

**Context menu.** Each node's `ContextMenu` is empty and `lazy`: the items of
the one menu the user asked for are built on its `opening` event
(`fill_context_menu()`), since the class menu alone has some 40 of them. It offers Create Child (the
category-grouped class menu, creating under that node), Rename (asks the
Inspector to focus its name field via `editor_manager::request_rename()`),
Duplicate (`duplicate_object_command`), Delete and Frame Selected
(`editor_manager::request_frame()`, handled by the EditorShell's Scene
panel). Acting on a row outside the selection selects it first. The
displayed shortcuts (F2, Ctrl+D, Del, F) are bound app-wide by the shell's
Edit menu.

**Remove, extended to the whole selection**: removing iterates every
selected object but skips one if another selected object is its ancestor —
the ancestor's own `remove_object_command` already deletes the whole
subtree, so removing a selected descendant separately would try to resolve
an object that's already gone (`delete_selection()`).

### Create-by-class picker

The `+` button is an icon-only `MenuButton` (§7's wish primitive); it
creates under the primary selection (Unity), or in the active layer when
nothing is selected. Clicking it shows a category-grouped menu of every registered `genie::object` descendant (see
`object.hpp`'s "Subclassing for scripting/extension" doc comment), and
picking one creates that concrete type via `create_object_command`'s
`object_class` parameter. `populate_create_choices()` (called once from
`on_init()` — the class registry never changes after
`register_engine_classes()` runs) walks each class's `PARENT` chain
*transitively* to find every class that is `"Object"_key` or descends from
it (unlike the Inspector's one-level check for direct `Component`
subclasses, since an `object` descendant may itself be subclassed further),
grouped into one `Menu` per distinct `Category` (sorted), each holding one
`MenuItem` per class (labeled by `DisplayName`, sorted, with its
`EditorIcon`), via `editor_icons.hpp`'s `classes_by_category()`. Each `MenuItem`'s
`__wish_id` maps directly to its class key — no shared "selected index"
state to read back, unlike a `Combo`.

### Automation observability: two registrations, not one

Every dynamically-created row/label/menu-item element needs **both**:

1. `ctx().put_object(id, elem)` + `elem["__wish_id"] = id` — makes it
   resolvable by wish's own object id, which widget click routing and
   wish's hit-test capture key on (a server-side object registry lookup;
   these rows are never reached by a client proxy).
2. `context::ui_objects[path] = elem` — makes it resolvable by dot-path,
   which is what `automation::build_tree_snapshot()` (wish's `get_tree()`)
   walks. It does **not** consult `ctx().objects`; a `__wish_id` stamp alone
   does not make a dynamically-created element visible to `get_tree()`.

This was discovered the hard way (rows were clickable but invisible to
`get_tree()` with only registration (1)) and is now the standard pattern
every editor window's rebuild follows: register both, and erase the
previous rebuild's ids *and* paths before handing out fresh ones.

### Stamped elements must be their real concrete C++ type

Create dynamically-stamped elements with `wish::ui_element_ptr::create(ns,
klass)`, **not** the `ui_element_ptr{dynamic&&}` constructor. The latter
always yields a plain `ui_element` carrying only the right `CLASS` field
(its doc comment calls this out), but nearly every wish widget class is
registered with a *typed* factory (`HorizontalLayout` → `ui_horizontal_layout`,
`TableRow` → `ui_table_row`, `Label` → `ui_label`, `Button` → `ui_button`,
…). wish's per-class `render_*` functions `static_cast` the node to that
subclass and read members off it (e.g. `render_horizontal_layout()` reads
`ui_horizontal_layout`'s cached-`field*` member for `"align"`), which is an
out-of-bounds read — and a hard crash on the first frame — when the object
is a type-sliced plain `ui_element`. `create()` routes through the registered
factory and falls back to a plain `ui_element` only for classes that really
are registered that way (`VerticalLayout`, `Spring`, `Separator`, …).

### Destructor: dispatch-context-aware unsubscribe

`~hierarchy_window()` must unsubscribe from both event channels but cannot
unconditionally acquire a fresh `context_rlock` — `bison::rmi::server`'s
disconnect-cleanup path destroys session objects (including this one)
*while already holding the session's wlock*, with
`wish::detail::current_context` already set, so an unconditional new lock
acquisition would self-deadlock. The destructor checks
`wish::detail::current_context` first and reuses it if set, falling back to
a fresh `context_rlock` only when genuinely outside dispatch — the same
branching `wish::form::remove_objects_at()`/`emit()` use.

## 4. Inspector window

`inspector_window` (`src/editor/inspector_window.hpp/.cpp`, registered as
`"InspectorWindow"`) shows every component attached to the currently
selected object plus the object's own class and fields, lets the user edit
field values, attach/detach components, and edit a mesh's sprite shader
fields — all reflection-driven, no component or field name
hardcoded anywhere in this file. Built the same way `hierarchy_window` is;
subscribes to both `"on_editor_select_object"_key` and
`"on_editor_scene_changed"_key` (the latter so field edits/undo from
elsewhere, or the selected object being removed, also refresh this window),
mirroring the enqueue-then-dispatch flow (§2) exactly.

### Delegated to `wish::object_inspector`

Every field row (name, description, type-appropriate value widget) is built
by `wish::object_inspector` (`extern/wish/src/ui/ui_elements/
object_inspector.{hpp,cpp}`, `extern/wish/docs/object-inspector.md`) — a
reusable, wish-level reflection-driven field-table widget: point it at a
`bison::dynamic_ptr` and it walks the target's class prototype chain
(most-derived field wins on a name collision), reads each field's
`DisplayName`/`Description`/`Order`/`Range`/`Enum`/`EnumFlags`/`ColorField`/
`Multiline`/`DropTarget` attributes, and stamps a `Table` (Field | Value
columns, matching a Unity/Visual-Studio-style inspector) plus a description
`Label` below it that shows the selected row's field description. This
file used to hand-roll one `Label` + editor-widget pair per field with no
column alignment and no description panel at all — a wish-side gap (wish
had no widget for "table of named fields"), not a genie bug; fixing it
generically in wish benefits every app doing this, not just genie's
Inspector.

This file's job shrank to genie's own policy, which `object_inspector`
cannot know: **which sections exist** (the object's own fields, one per
attached component, plus a picked asset's section —
`build_object_section()`/`build_component_section()`/the asset
sections, each calling `stamp_object_inspector()` then
`object_inspector::set_target()`), and **routing** the `field_edit`/
`field_drop` results `object_inspector::handle_changed()`/`handle_dropped()`
hand back (via `on_event()`) through genie's undo/redo commands
(`editor_command.hpp`) and asset-manager resolution.

`object_inspector::handle_row_event()` is also forwarded every event
unconditionally (a no-op unless it belongs to that instance's own `Table`)
so the description panel updates on row selection — behavior this file gets
for free, not something it implements itself.

### A field needing a bespoke widget is tagged `Hidden`

`object_inspector`'s generic dispatch handles "one value in, one value out"
fields; a handful of genie's own fields need a populate/commit contract it
can't produce generically, so their declarations carry `attr<Hidden>()`
(`bison::Hidden`, `bison_object.hpp`) to exclude them from the reflected
table, and this file appends its own hand-built row for each after the
`object_inspector`'s table, exactly as it always did:

- `animated_sprite_component::"animation"` — an atlas-driven `Combo`
  (`build_animation_combo_row()`): the choice list depends on which atlas is
  *currently* referenced elsewhere on the object, not statically knowable
  from the field's attributes.
- `particle_emitter_component::"frame_curve"`/`"tint_curve"` — a
  `ParticleCurve`-tagged `CurveEditor` (`build_particle_curve_row()`,
  milestone (g), `spec/19_particles/DESIGN.md`'s "Inspector curve editing"
  section): `CurveEditor`'s populate contract
  (`value_components`/`domain_max`/...) comes from the `ParticleCurve`
  attribute directly, not `object_inspector`'s "one value in, one value
  out" shape. Commits directly via `render_curve_editor()`
  (`genie_ui_renderer.cpp`), not through `on_event()`.
- `sprite_component::"shader_params"`/`"shader_textures"` — rows built per
  shader slot (`build_mesh_shader_rows()`): their shape comes from the
  assigned shader, not the prototype. A parameter is a comma-separated
  float `InputText`, a texture a `TextureAsset` drop slot; both commit the
  whole nested object through `set_field_command`
  (`commit_mesh_shader_slot()`).
- `object::"components"`/`"children"` — structural, already shown elsewhere
  in the tree, not a value a user edits here.

`object::"components"`/`"children"` and `sprite_component::"color"` (an RGBA
tint) additionally show the two other new attributes in use:
`ColorField` (`attr<ColorField>()`) makes a `std::vector<float>` field
render as `wish::ColorEdit`'s color-picker swatch instead of a raw
comma-separated-float `InputText` — the concrete "color picker for a
`vector<float>` named color" case the widget was built for — and every
`dynamic_ptr` asset-reference field (`TestDropComponent::"asset_ref"` in
the test suite) carries `attr<DropTarget>("GenieAsset")` so `object_inspector`
renders it as a drop-target reference `Button` instead of a plain read-only
one.

The "Add Component" list comes from `dynamic::getRegistry()`, filtered to
the `"genie"` namespace's classes whose `PARENT` is `"Component"_key`
(every real component class sets this), excluding classes already attached,
sorted alphabetically by `DisplayName`.

### Object class + fields section

`build_object_section()`, built first in `refresh_from_selection()`, above
the per-component sections. The header shows the *instance's own runtime
class*'s `DisplayName` (`obj.as<key_t>(dynamic::CLASS)`). The
`object_inspector` it stamps reflects over the object's *whole* `PARENT`
chain (base `object` fields — `"name"`, `"id"` — plus anything a registered
subclass adds), since `object_inspector::reflect_fields()` already merges
fields across the prototype chain by key with the most-derived level
winning. A field edit here routes through `set_field_command` with
`component_class` left unset, the same command class used everywhere else.

### Header row and collapsible component sections

The window opens with a Unity-style header row: the object's icon, its
name as an `InputText` (commits a `set_field_command` on Enter or focus
loss; Rename/F2 bumps its `focus_request`), and a "more" `MenuButton`
(Duplicate, Delete, Copy ID), with a dim `Class | #id` line below. The
object's `name`/`id` fields are `Hidden`, so a plain `Object` shows no
field table of its own; a registered subclass gets a section of its own
fields named after its class.

Each component is a `CollapsingHeader` with its class icon and a
`ContextMenu` (Remove Component), also opened by the header's "more"
button (`menu_button`). Collapse state is kept per class in
`collapsed_sections_` (updated from `toggled`, read on every rebuild), so a
commit's rebuild never reopens a collapsed section. wish's
`CollapsingHeader.open` is server-authoritative (forced every frame), which
removed the open/close oscillation that once ruled collapsing out here.

Every stamped `ObjectInspector` uses `label_ratio: 0.4` (stretching,
resizable name/value columns) and no description panel (descriptions are
name tooltips). "Add Component" is a full `MenuButton` grouped by class
`Category`, with icons; already-attached classes are listed disabled.

### Widget rebuild, automation visibility, and `object_inspector` lifetime

Component sections and field widgets are rebuilt from scratch on every
refresh (mirrors `hierarchy_window::rebuild_table_rows()`) — including on
every single field commit, since a commit goes through `editor_manager` and
comes back around as `"on_editor_scene_changed"`. Every dynamically-created
widget — including each section's `object_inspector` instance itself — gets
both registrations described in §3's "Automation observability", tracked in
`dynamic_widget_ids_`/`dynamic_widget_paths_` and erased before the next
rebuild. An `object_inspector` instance additionally owns its *own* built
children (the `Table`/rows/description `Label` it constructs internally,
under a synthetic path unrelated to wherever the instance itself is
registered — see `object_inspector.hpp`'s doc comment on why): the
`sections_`/`asset_settings_`/`script_sections_` hold every live instance from the last
refresh, and `object_inspector::release()` is called explicitly on each one
before it's dropped or replaced, since that cleanup is deliberately not
automatic on destruction (destroying it from a destructor during whole-session
teardown is undefined behavior — see `release()`'s doc comment). A caller
that captures a field widget returned by an `object_inspector`'s table
across a commit is holding a pointer that the *next* commit's rebuild can
invalidate — the test suite (`test_inspector_window.cpp`,
`DroppingOntoAFieldWithAnExistingValueReplacesIt`) re-resolves the widget
between two drops for exactly this reason.

### Editing keeps its widgets

An edit committed from this window's own generic field widgets (and the name
box) sets `suppress_refresh_` before dispatching, so the
`on_editor_scene_changed` event it raises does not rebuild the sections: a
rebuild recreates every widget and drops keyboard focus, which made text
fields accept one character at a time. Other sources of change (selection,
undo, MCP, a shader assignment that changes the row set) still rebuild.

### Asset field editing

A `dynamic_ptr` field tagged `DropTarget` renders as a `Button` labeled
with the referenced asset's `"name"` (or `"(none)"`), carrying
`drop_type = "GenieAsset"`; dropping an asset tile from the Asset window
(§6) onto it resolves the asset via `asset_manager->load(path, class)` and
commits a plain `set_field_command` with the loaded `dynamic_ptr` as the
new value — no new command type needed, since `dynamic_ptr` was already one
of `set_field_command`'s supported value types.

`AssetRef` slots and shader-texture rows use the same idea
through `inspector_window::build_asset_slot()`: a caption above a framed
full-width `Selectable` target (not a `Button`) that shows the assigned
asset or a "None - drop image here" hint, with a tooltip explaining the drag.

**Assets panel to Inspector.** File tiles are clickable and draggable (each
type's drag class, e.g. `"AtlasImage"` for an atlas image); a click, or
clicking any file's caption (a `Selectable`), calls
`editor_manager::select_asset()`, which replaces the object selection;
`inspector_window::refresh_from_selection()` then shows every asset the
same way: its type/file/toolchain info, a section of editable settings
(below), then its agent info. Loading is
asynchronous, so the load callback only calls
`editor_manager::notify_asset_loaded()`, which republishes the selection event
if that asset is still the selected one. The panel creates no assets: a source and its
`.meta` are written outside the editor, then baked by Refresh or Rebuild.

**Rebuild.** The panel's "Rebuild" menu (Selected Asset / Current Folder / All
of the Selected Type / All Assets) runs `genie_asset_processor` forced
(`--only_meta` / `--only_dir` / `--only_toolchain`) from the source directory
into the sandbox, logs its output, calls `asset_manager::reload_all()` so
loaded assets pick up the new files, re-reads the package declarations, and
rescans. A baked file maps to its
`.meta` as `<dir>/<name up to the first '.'>.meta`. GPU texture caches in the
renderer are not refreshed by a rebuild.

**Asset-reference fields.** A component string field naming an asset is
tagged `Hidden` plus `AssetRef(drag_class, setter)` (`src/assets/asset_ref.hpp`):
Mesh image (`AtlasImage`, setter `set_image`) and shader (`ShaderAsset`,
setter `set_shader_name`), Text font (`FontAsset`), Audio source
(`SoundAsset`), Video (`VideoAsset`), Animated sprite and Particle emitter
image (`AtlasImage`), Animation (`AnimationAsset`), Tilemap tileset
(`TilesetAsset`). `build_component_section()` walks the class prototype
and stamps one `build_asset_slot()` per such field; a drop
(`on_asset_ref_dropped()`) checks the tile's class, loads the file and
commits `call_method_command` through the setter (so the component's cache
is invalidated) or `set_field_command` when there is none. MCP shows these
fields without `include_hidden`. The resolvers of `font_name`/`sound_name`/
`video_name` use `asset_manager::load()` so a freshly dropped file works.
Slots are ordered by field category and `Order`; an assigned slot without
a setter has a clear button.

**Object-reference fields.** A component string field holding an object path
is tagged `Hidden` plus `ObjectPath(required_component)`
(`src/scene/object_path.hpp`). Its slot takes a Hierarchy row
(`on_object_path_dropped()`), refuses an object without the required
component or with no unambiguous path, and stores the path relative to the
owning object. So that the drag does not change the selection (and replace
the slot), Hierarchy clicks select when the button is released without a
drag (`editor_manager::run_on_click_release()`; the renderer reports the
mouse through `update_pointer()`).

**Hand-built rows and rebuilds.** Picker and combo rows are appended to the
component's `object_inspector` table (`share_property_table()`), so one
column separator serves them all; script and post-effect list rows keep
their own tables beside their parameters. A rebuild copies each widget's
last drawn size to its successor (`drawn_sizes()`/`restore_drawn_sizes()`):
an unmeasured widget takes no room for a frame, which would collapse the
panel and lose its scroll position.

A mesh's Shader slot takes a `ShaderAsset` tile (`.shader` files);
`set_shader_name()` rebuilds `"shader_params"`/`"shader_textures"`, whose
rows (`build_mesh_shader_rows()`) follow the slot. Undo restores the old
shader and its values in one step.

**Opening an asset.** Every file tile in the Assets panel (click its caption,
or its icon tile) calls `editor_manager::select_asset(class, path)` and the
Inspector shows the asset: `build_asset_info_section()` (type, file,
toolchain and source files from its `.meta`), then its settings (below). A
referenced asset is not drawn inline under its
component: each asset slot with a value has an "open" button beside it
(`asset_open_buttons_`) that selects that asset the same way.

**Show in Explorer.** The Assets toolbar button reveals the selected asset in
the OS file manager (`asset_source_location()`): its first `.meta` source file,
else the baked file, else the current folder.

An `animated_sprite_component::"animation"` field is a further special case
(tagged `Hidden`, hand-built by `build_animation_combo_row()`): a `Combo`
populated from the referenced atlas's `animation_names()`, routed through
its own `on_animation_combo_changed()` (a `Combo`'s `"changed"` payload is
`{value: index, text: string}`, not the plain `{value: ...}` shape
`object_inspector::handle_changed()` expects) but still committing through
the ordinary `set_field_command` — writing `"animation"` invalidates no
cache of its own.

**No per-field expected-asset-class validation.** Any recognized asset drop
is accepted onto any drop target; a mismatched drop (e.g. some future
non-texture asset onto an image field) is a real, open gap, not a rejected
one — closing it would need a new field attribute carrying the expected
class, out of scope for now.

### Asset settings

Clicking any file tile (picture or caption) selects the asset, and the
Inspector edits what that asset itself owns: a post effect's parameters (spec/34 section 5.6), a texture atlas's `filter` /
`padding` / `page_size`, a shader's parameter defaults. The last two rewrite
the `.meta` only (see "Deferred bakes"). Types with no settings (fonts, sounds,
video, scripts) show a preview (see "Asset previews"), their source and Agent
Info; tilesets and prefabs keep their own editors.

Post effects and shaders also have a **Preview** section above their parameters
(`build_asset_preview_section()`), which plays them on a built-in scene and
follows a parameter while it is dragged:
[../63_shader_thumbnails/DESIGN.md](../63_shader_thumbnails/DESIGN.md) section 8.

### Asset previews

Every other file with something to show has a **Preview** section too
(`build_file_preview_section()`). `file_preview_of()` (`file_preview.hpp`)
chooses it:

| File | Element | |
|---|---|---|
| `.ttf`, `.otf` | `FontPreview` | A text box and a size; an empty box shows a default text. The text is kept from font to font, for comparing. |
| `.wav`, `.mp3`, `.flac`, `.ogg` | `AudioPreview` | The wave of the whole file, played from where it is clicked; Play/Pause, Stop. A file miniaudio cannot decode (Vorbis) says so. |
| `.ogv` | `VideoPreview` | Rests on the first frame until played; a slider of the position, Play/Pause, Restart, Mute. A seek starts a new track there (`video_manager::set_start_time()`); while the slider is dragged the video stands still. |
| `.scene`, `.prefab` | wish's `Image` | The same thumbnail as in the Assets panel, requested if missing; until there is one, a label that `"on_asset_thumbnails_ready"` replaces. |
| `.world` | `WorldPreview` | The whole map with the scenes' pictures, drawn by the World panel's own code. Read-only. |
| `.strings`, `.languages` | `StringTableEditor` | Localization, the one preview that edits: search, change, add and remove strings of a language beside the default language's. An index has a language list. Read-only without `.lang` sources (a package). |
| `.inputmap` | wish's `TextEditor` | The baked maps decoded back to the source's JSON (`input_maps_to_json()`), read-only, so a file with no source (a package) shows too. The text is written under `genie/decoded/` in the sandbox. |
| any other text file | wish's `TextEditor` | Read-only, highlighted by extension. Text is recognised by content, so `.meta`, notes and new formats need no list and binary files get no preview. Above 1 MiB a label replaces it. |

- **State outlives the elements.** The Inspector rebuilds its elements on every
  selection or scene change, so what must survive lives in
  `context::media_preview`. The `TextEditor` keeps its text and scroll by
  element, so the Inspector reuses one element, and makes a new one only when
  the file was written meanwhile (the editor reads a file when its path changes).
- **Sound ends with its picture.** `media_preview::collect()` runs once per
  frame before the UI and ends a sound or video that was not drawn in the last
  one. That covers another selection, a closed section and a hidden Inspector
  without any of them knowing about playback.
- **A video plays in a scene of its own**, with its own `video_manager`: the
  session's keeps only tracks of objects in the edited scene. To get the first
  frame it runs muted, then pauses.
- **The wave is decoded on a worker thread**, cancelled when the sound is no
  longer shown (spec/10_audio "Asset preview").
- **Strings are edited in their `.lang` source**, never in the baked file, with
  the command of the MCP `set_string` tool (`make_set_string_command()`): it
  rewrites one line, rebakes and reloads the tables, so the Scene view shows the
  new text at once. Each edit is one undo step, also "Remove from All Languages"
  (a command group). It does not make the scene unsaved.
- The editor draws only when something changes, so previews ask for frames
  while they load or play.

### Deferred bakes

Baking a texture atlas takes seconds, so `.meta` edits (the settings above and
the sprite section's pivots and colliders, spec/27) never bake. The command
records the edit in `editor_manager::unbaked_assets()` (`pending_bakes`): an
asset is pending while its `.meta` differs from what its baked file was built
from, until undo restores the text or any bake writes the baked file after the
`.meta`. The Assets panel colors the names of pending files and the folders
above them and shows **Bake Changes**, which runs the processor on just those assets.
Until then the game (play mode included) uses the old bake; the sprite section
reads pivots and colliders from the `.meta`. The list is not persisted: opening
a project (`--rebake`) and a package build bake stale assets anyway.

### Asset lists

A component field that is an ordered list of assets (script slots, camera
effects) uses one UI, `inspector_window::build_asset_list_row()` /
`edit_asset_list()`: per entry a drop target (replaces the asset) with open,
enable (eye), up, down and remove icon buttons on the same line, then an
"Add" drop target. Each action is one undoable `set_field_command` on the
whole list. A new list describes itself with an `asset_list` record (field,
path key, accepted drag class, entry defaults).

## 5. Viewport interaction

Everything in this section lives in `src/imgui/genie_ui_renderer.cpp`,
called from `render_viewport_deferred()` — see
`spec/07_rendering/DESIGN.md` for the render pipeline itself.

### Transform gizmo

The `EditorShell`'s toolbar and Edit menu pick the tool
(Pan/Move/Rotate/Scale, `editor_manager::set_tool()`) and, from the toolbar's
pivot button, the `pivot_mode` of multi-object transforms. (A separate
"Transform Tools" window did this before the shell and has been removed.)

The gizmo overlay itself is drawn and driven directly in
`render_viewport()` (`draw_and_handle_gizmo()`), for whichever object is
currently selected — not a `wish::form`, since there is no per-Viewport C++
object. Per-Viewport drag state lives as `userdata` on the `Viewport` node
(`gizmo_drag_state`), the same transient-node-scoped convention
`object_parent`/`component_owner` already use in `src/scene/`.

**View directions.** A gizmo is drawn and dragged in a `gizmo_frame`: a plane
about the pivot, which is drawn where the object's origin is (an upright
sprite's above its floor pivot, a Point light's above its floor point).

- **Move** has x (red) and y (green) on the ground raised to the pivot, and z
  (blue, `move_z`) straight up the screen, dragging the pose's height only
  (Ctrl: whole levels). From the side the ground is edge on, so only the world
  axis running across the screen is shown, with z; the free handle moves both
  and never changes depth. Side views use the world axes even in local space,
  because position is x, y and height there. Where a turned top view points a
  ground axis up too, the z arm is longer so both can be grabbed. Layers
  without heights (screen space) have no z arm.
- **Rotate and Scale** act on what is drawn: an upright sprite or text faces
  the viewer, so its ring and arms stand in the screen's plane; anything else,
  and a group moved about its pivot, uses the ground, where the ring is
  foreshortened like the floor. From the side everything stands.

The frame is held from the drag's start (`hold_frame()`), because the dragged
object moves away from under it.

Alignment is **local-space** by default (the toolbar can switch to world): the
Move/Scale arms and the Rotate ring's tick are drawn along the selected object's own
`world_transform()`-derived axes, so dragging the local-X arm always changes
only `"position"`'s X component regardless of the object's or its parent's
rotation — no
separate alignment-mode toggle needed. Three drag families:

- **Move**: the free/center handle applies the full world-space mouse delta
  since drag-start; an axis handle projects that delta onto the axis first.
  The parent's world transform is cached at drag-start (not re-read every
  frame), so a hypothetically-moving parent mid-drag can't change the
  conversion out from under an in-progress move.
- **Rotate**: `new_rotation = start_rotation + (current_mouse_angle -
  start_mouse_angle)`, exact when the parent chain has no shear.
- **Scale**: ratio-based (`current_distance_from_pivot /
  distance_at_drag_start`), matching Unity's scale handles;
  `clamp_scale()` keeps magnitude away from zero (a collapsed object would
  break the next drag's ratio basis) while preserving sign, so dragging past
  the pivot can still flip the object negative.

**Live feedback vs. the undo boundary**: `update_gizmo_drag()` calls
`pose_component::set_position()`/`set_rotation()`/`set_scale()` directly,
once per frame, for the whole drag — not through `editor_manager`.
`commit_gizmo_drag()`, on mouse-release, records exactly one
`call_method_command` whose params are the drag's start/end values, so the
net effect is a single undo/redo step regardless of drag length. A no-op
drag records nothing. `call_method_command`, not `set_field_command`, is
used for the commit because a raw field write does not mark the owning
`layer`'s quad-tree cells dirty — only `pose_component`'s own setters do.

**Grid snap** (Ctrl held, or the toolbar's Snap to Grid): Move places the
object's floor pivot on the scene grid, in world space (before converting to
local space, which would only line up for an unparented object); the rules are
in 21 section 4.2. Rotate/Scale have no grid of their own, so Ctrl instead
rounds to a fixed step (15°, 0.1 respectively).

Hit-testing only runs to *start* a new drag; once in progress, continuation
tracks `ImGui::IsMouseDown`/`IsMouseReleased` globally, independent of
hover, so the cursor can leave the viewport mid-drag without interrupting
it. All screen-space handle sizes are constants divided by `camera_zoom`
before conversion, so the gizmo is the same pixel size at any zoom level.

### Reparenting keeps the world transform

`reparent_object_command` rewrites the moved object's pose so it stays where it
was, and undo restores the old pose. An unevenly scaled parent can need shear,
which a pose cannot hold; it is dropped.

### Bone tool

`transform_tool::bone` (`Y`) draws bones between posed parents and children
and on drag rotates the parent so the bone follows, solves two-bone IK or moves it
(spec/37_animation_system/DESIGN.md section 8, solvers in
`src/math/bone_ik.hpp`).

### Rect tool

`transform_tool::rect` (`T`) edits a UI element's `UiRectComponent`
offsets by its edges, corners or body (spec/44_game_ui/DESIGN.md
section 11).

### Click-to-select and alpha-aware picking

Clicking an object in the Viewport selects it through the exact same
`editor_manager::select()` call the Hierarchy window's row click makes —
the Hierarchy window's existing selection subscription (§2/§3) picks this up
with no new subscription needed.

`find_object_at_point(scene&, vec2 world_point)` walks every visible layer's
quad-tree cells for a zero-size (point) query, inverse-transforms the point
into each candidate's local space, and tests it against the object's exact
(rotated/scaled) mesh-cell rect, not just the quad-tree's conservative AABB.
Only requires a `SpriteComponent` — an untextured object is still selectable
by its footprint. Candidates are tried front to back in draw order: front
layer first, then the reverse of `sort_cells()` order inside a layer (pose
depth, smaller in front, on a `Depth` layer) -- exactly what is drawn on
top (spec/28_unified_deferred_rendering).

**Alpha-aware picking**: rather than stopping at the first (smallest-depth)
geometric hit, `find_object_at_point()` walks candidates in depth order and
returns the first for which `object_passes_alpha_test(gs, obj, mesh,
cell_index, local_point)` is true — seeing through a textured object's
transparent margin to whatever solid object is behind it. **Fallback-to-solid**:
an object whose mesh shows no image always passes (this only
narrows an already-solid mesh-only result, never rejects an untextured
object). Alpha is sampled via a small decode cache
(`sample_texture_alpha()`, keyed by resolved file path,
`bison::synchronized<std::unordered_map<...>>`) since no existing GPU
texture path retains raw pixels after upload; a path that fails to resolve
or decode is cached as zero-size so it's only attempted once per session.
The sampled texel alpha is multiplied by the mesh's tint alpha
before the threshold comparison (`kAlphaPickThreshold = 0.01f`), so an
object made invisible purely by tint is exactly as unselectable-through as
one made invisible by its texture's alpha channel.

**Click dispatch**: grabbing a gizmo handle takes priority over
click-to-select. Otherwise click-to-select always runs (even with a
transform tool active, so clicking a different object re-selects it,
matching Unity). A miss (nothing under the cursor) is a deliberate no-op,
not a deselect — a plain click also arms the "Pan" tool's camera-drag, and
an accidental deselect mid-pan-attempt would be surprising. There is
currently no marquee/rubber-band selection and no deselect-by-clicking-empty-space.

### Light gizmo

A selected Point or Directional `LightComponent` (unlocked layer, edit mode,
"Lights" category visible) gets its own handles whatever the transform tool
is, and grabbing one takes priority over the transform gizmo and the Rect
tool (`gizmo_handle::light_edit`, `try_begin_light_drag()`). A Point light
shows its outer/inner radius and outer/inner angle (the Unity 2D point light
model: `range`, `inner_range`, `outer_angle`, `inner_angle`); a Directional
light shows an aim handle (rotates the object) and an elevation arc. The
handle positions and drag results are world-space math in
`src/imgui/light_gizmo.{hpp,cpp}` (exact under the ground perspective,
unit-tested without ImGui); `genie_ui_renderer.cpp` draws and hit-tests them.
They lie on the light's floor, or from the side in the view plane at the
light's height, pointing the way the lighting pass turns them.
Like the transform gizmo, a drag writes the fields live and
`commit_light_drag()` records one undo step ("Edit light": the changed
`set_field_command`s, or `set_rotation` for an aim). Inner values never exceed
the outer ones. See `docs/lights.md`.

### Shape gizmos and the particle preview

Every component with shape fields (found by its `ShapeFields` attribute) gets
the handles of `src/imgui/shape_gizmo.*`, which work as the light handles do;
which of an object's shapes has them, and the Inspector's Shape group, are in
spec/74_shapes/DESIGN.md section 5. While an object with emitters is selected
outside play mode, `particle_manager::preview()` runs their effect without
writing to the scene (spec/73_particle_shapes/DESIGN.md section 5).

### Component icons

Components with no mesh (light, audio source/listener, trigger, particle
emitter/attractor/force field, nav blocking/terrain) carry a `ViewportIcon(
category, tint_field)` class attribute (`editor_icons.hpp`). In edit mode
(not while playing) `render_viewport_icons()` draws the class's `EditorIcon`
at the owning object's position (fixed 28 px, on a dark disc, tinted by the
named color field -- a light's `"color"`; a ring marks the selected object).
`collect_viewport_icons()` is shared with click-to-select, so a click on an
icon selects its object before any object picking. The Scene bar's "Icons"
menu lists `viewport_icon_categories()` (reflection) as check items bound to
`editor_manager::set_gizmo_category_visible()` (transient, all on initially).

### Camera pan/zoom (the "Pan" tool)

With parallax layers (spec/25_camera_parallax/DESIGN.md), pan and wheel
zoom are anchored to the active layer: its content stays under the cursor
(`camera -= mouse_delta / (camera_zoom * s_active)`). The gizmo, selection
outline, icons and click-to-select each use the view of the object's own
layer.

When `current_tool() == transform_tool::none`, click-drag directly mutates
the `Viewport` node's own `"camera_position"`/`"camera_zoom"` fields (see
`spec/06_viewport/DESIGN.md`) — never through `editor_manager`, since camera
position/zoom is transient UI state. Left-drag pans (`camera -= mouse_delta / camera_zoom` per frame,
using `ImGuiIO::MouseDelta` directly — no persisted start state needed,
unlike the gizmo, since panning has no undo entry to compute a start/end
value for); right-drag zooms (`camera_zoom *= exp(-mouse_delta.y *
kCameraZoomDragSpeed)`, clamped to a min/max). Both are gated strictly to
the Pan tool — with a transform tool active, click-drag off the gizmo is
inert, so a missed gizmo grab can't accidentally start panning. There is no
mouse-wheel zoom (click-drag already covers position and scale; a second,
always-on zoom input would add its own interaction-with-active-drags
questions).

### Render-mode debug view + grid overlay

The EditorShell's Scene panel bar and View menu carry a render-mode control
(Normal/Wireframe/Color Buffer/Normal Buffer, driving
`editor_manager::set_debug_view()`) and a "Show Grid" `Checkbox` (driving
`set_show_grid()`). Both are read every frame by
`render_viewport_deferred()`, right after the scene's own composite:

- **Grid**: Scene views draw the edited plane of the scene grid (21 section
  4.2); `render_grid_overlay()` draws the Game view's debug grid, scene cells
  of the editor's **active layer** across that layer's visible rect. A nearer
  layer gets bigger cells, a farther one smaller; cells under 4 px are decimated by powers of
  two (spec/25_camera_parallax/DESIGN.md section 6.3).
- **Wireframe**: outlines sprites where each view draws them (`drawn_corners()`,
  shared with the selection outline). Implemented as an overlay (`render_wireframe_overlay()`
  dims the composite with a scrim, then draws every visible mesh cell's
  outline via `ImDrawList::AddQuad()`) rather than a real GPU polygon-mode
  switch — a true wireframe fill mode would need new renderer-interface
  support on *both* `sdl3_gpu_renderer` and `sdl3_gl_renderer` (whose
  WebGL2/GLES profile has no polygon-mode primitive at all) for what is
  scoped as a debug view. The overlay needs only a mesh cell rect and `world_transform()` — the
  same "requires only a mesh" contract click-to-select's hit-test has.
- **G-buffer debug views**: `color_buffer` composites the geometry pass's
  albedo target instead of the lighting pass's result; `normal_buffer` runs
  the lighting pass in its normal-decoding mode (the normal target is
  packed, spec/07_rendering/DESIGN.md "Composite, debug views"). There is no
  depth view: there is no depth buffer (spec/28_unified_deferred_rendering).
  `lighting` ("Lighting Only") is the same pass with white albedo and no
  emissive, so only the light contribution is visible.
- **World** (`editor_manager::show_world()`, View > Show World): the previews
  of the world's other scenes are drawn over the composite, so that content
  sticking out of the scene's bounds does not hide its neighbours; only those
  overlapping its bounds go before it, where it is transparent. Bounds and
  names come last. Only in views that face the world's map plane
  ([docs/worlds.md](../../docs/worlds.md)).
- **Flat overlays in side views**: the nav overlay draws the focused depth
  row's cells edge on, as lines. Sketches lie on the ground or stand facing a
  side view, and hide where they are seen edge on
  (spec/32_sketch_layer/DESIGN.md section 3.1a).
- **Collider overlay**: `editor_manager::show_physics_overlay()` (View menu /
  toolbar "Show Colliders", transient like the grid) outlines rigidbody
  shapes (including their `"offset"`; green static, orange dynamic, blue
  kinematic), trigger volumes (cyan) and the collision polygons of tilemaps
  (every level's floors, walls and ramps) and tile sprites, drawn by
  `render_physics_overlay()` from the same fields `physics_manager` reads.
  The scene's `"physics_plane"` decides which shapes there are, never the
  view: simulated shapes are flat, so each view projects them from where they
  lie. In a floor-plane scene they lie on their level's ground, so Front and
  Side views show them edge on, as lines; in a vertical-plane scene they stand
  at their depth (a tilemap row on its edge nearest the viewer, where its
  faces are painted), and a view facing them shows the focused row only.
- **Play mode and physics**: entering and leaving play mode calls
  `physics_manager::reset_worlds()`, so every Play starts from the edit-time
  scene instead of continuing the previous simulation.

### NavMeshEditorWindow

`nav_mesh_editor_window` (`src/editor/nav_mesh_editor_window.hpp/.cpp`,
registered as `"NavMeshEditorWindow"`) is a bake/test panel for a scene's
navigation grid — structurally the simplest editor window: it has no `editor_manager` event subscription and no
scene-tree refresh, since **Bake** and **Find Path** are one-shot button
actions, not something needing to stay in sync with a live event stream. It
reads a `"scene"` field (set by the client, e.g. `app/app_client.cpp`), the same
external-scene-name contract `hierarchy_window` uses.

**Bake** uses the scene's own `"nav_*"` fields, edited in the Inspector with
the scene selected; the panel holds no settings of its own.
**Find Path** runs between the pivots of two objects referenced by
`object_ref_field`s (`src/editor/object_ref_field.hpp`), filled by dragging
from the Hierarchy; a found path's waypoints go to
`editor_manager::set_nav_test_path()`, drawn by `render_nav_overlay()`
whenever `editor_manager::show_nav_overlay()` is on.

`show_nav_overlay()`/`nav_test_path()` are kept independent of
`show_grid()`/`current_debug_view()` (not folded into either) so the
reference grid and the nav overlay can be shown together — e.g. to
sanity-check the nav grid's cell size against it. `render_nav_overlay()`
tints every visible baked cell (walkable/cost/blocked) and draws the last
test path as a polyline. Full navigation-system detail (bake parameters,
grid representation, pathfinding) lives in `spec/17_navigation/DESIGN.md`, not
here.

### Tile tool and Tiles panel

With a tile tool selected (`editor_manager::set_tile_tool()`: brush,
rectangle, fill, eraser, picker; keys B/R/G/E/I, Alt-click picks) and a
`TilemapComponent` object selected on an unlocked layer, left clicks in the
Viewport paint instead of selecting, and the gizmo ignores them. The tool
lives in `genie_ui_renderer.cpp` beside the gizmo and shares its
`gizmo_drag_state` userdata. While dragging it paints in-process (live,
like the gizmo's pose writes); on release the stroke's net diff is
committed as one `call_method_command(set_tiles)`, so a stroke is one
undo step and redo is exact despite random variants. It also draws the
tile grid (`set_show_tile_grid()`), a translucent ghost of the resolved
tiles or stamp, and red outlines for erasing. Selecting a tile tool
clears the transform tool and vice versa.

`tile_palette_window` ("Tiles", docked beside the Inspector) sets the
brush (`set_tile_brush()`: terrain group, stamp group and variant, or
exact tile) and the brush size. Tilesets themselves are generated assets
with no editor panel. See
[spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) sections 5.6 and 6.

## 6. Asset window

`asset_window` (`src/editor/asset_window.hpp/.cpp`, registered as
`"AssetWindow"`) browses every file under the session's sandboxed
`resource_dir`, draggable onto a compatible Inspector field. Two panes in a
`Splitter`: a folder tree (`TreeNode`s, atlases shown as virtual folders)
and a toolbar (refresh, breadcrumb, tile-size slider, search) over a
`WrapLayout` of tiles for the current folder -- subfolders first, then files;
a non-empty search lists matching files from every folder. A file without a
thumbnail shows its type icon (`type_icon()`). Refresh re-scans on demand (no
filesystem watch) and runs `genie_asset_processor` unforced, so sources added
or changed outside the editor are baked and listed as when the project opens;
loaded assets are reloaded only if it baked something. The panel also re-scans
on a finished thumbnail, a bake or an edited `.info`
(`set_asset_info_command::kInfoChannel`).

genie has no persistent "project directory" concept — only the per-session
`resource_dir` sandbox every other file-accessing feature already uses.
`scan_disk()` walks it directly with
`std::filesystem::recursive_directory_iterator`, excluding wish's own
embedded-resource subdirectory and genie's icon/play-snapshot directory
`genie/` (`under_embedded_resource_dir()`) so engine-internal files never
appear as spurious tiles.

### Scan and view

- **The scan holds no lock.** `refresh_from_disk()` runs `scan_disk()` (the
  directories, atlas manifests, `.info` records, stale thumbnails) on a worker
  thread and takes the session lock only for `show_disk()`. One scan runs at a
  time; a request during it starts another after it. Only the first scan, when
  the panel opens, is waited for. The worker holds a `background_scan` whose
  back-pointer the destructor cuts, as `rebuild_job` does.
- **The view is updated, not rebuilt.** `rebuild_view()` keeps the widgets of
  every folder and file that is still listed, matched by path, and sets their
  fields; only new entries get widgets. So an open menu, a drag and the folders
  the user expanded survive a refresh. A widget's path in `ui_objects` follows
  its position (`grid.t<n>`, `folders.n<n>`).
- **Tile menus** are filled when they open (wish's `ContextMenu.lazy`).

### Thumbnails and drag payload

Per file `xxx` (excluding `*.thumbnail.png` sidecars, never listed on their
own): (1) if `xxx` is itself an image file, it's its own thumbnail; else (2)
if a sibling `xxx.thumbnail.png` exists, that's the thumbnail; else (3) a
generic placeholder `Button` shows the file's extension in place of an
icon (genie has no icon-image asset pipeline).

Each tile's draggable element is whichever single widget renders it (an
`Image` for a real thumbnail, a `Button` for the generic fallback),
carrying `drag_type = "GenieAsset"` and `drag_payload = "<class>|<path>"`.
This is a per-leaf-widget field rather than a whole-tile/row mechanism
specifically because wish's drag-and-drop hook is wired into
`imgui_renderer::render_node()` (§7), and an ordinary leaf widget goes
through that path for free. Image files carry class `"TextureAsset"`;
other files carry their asset class (`"FontAsset"`, `"ShaderAsset"`,
`"AnimationAsset"`, ...) or, when none fits, an empty class
(`inspector_window` treats an empty-class drop as a no-op).

### Texture atlas tile expansion

A `*.atlas` manifest (`src/toolchains/texture_atlas_toolchain.hpp`) is never
shown as a row of its own — `scan_disk()` decodes the manifest
and appends one tile per contained logical image, captioned `"<image name>
(<atlas name>)"`, carrying `drag_class = "AtlasImage"` and
`relative_path = "<atlas path>#<image name>"` (`atlas_asset.hpp`'s
`split_atlas_reference()` form) — dropped onto a mesh's Image slot (an
`AssetRef("AtlasImage", "set_image")` field, §4). The atlas's own packed page images and per-image thumbnail crops are
excluded from the flat listing — they're atlas-internal data, not
independently browsable assets.

### Tile-size slider

The size slider fires `changed` on every drag step. `on_event()` calls
`resize_tiles()`, which restyles the existing tile widgets (kept in
`tiles_`); it does not call `rebuild_view()`.

### Drag source on an Image

A tile's Image carries `drag_type`/`drag_payload`. Images have no ImGui
ID, so wish's `handle_drag_drop()` passes
`ImGuiDragDropFlags_SourceAllowNullID`; without it ImGui asserts on the
first click of a texture tile.

## 6b. Log panel

`src/logging/genie_log.hpp` is a process-wide, thread-safe ring buffer
(`kLogCapacity` = 5000 entries) of `log_entry` {seq, time, `log_level`
(debug/info/warning/error), component, message}. Any subsystem writes with
`log_info("physics", "...")` etc. (well-known component tags `kLogPhysics`,
`kLogRendering`, `kLogAssets`, ...; free-form strings work). It never
throws and takes no session lock, so asset-decode and render threads may
call it. Warnings and errors also go to stderr.

`log_window` ("LogWindow", docked next to Assets/Navigation, Window > Log)
shows the newest 500 matching entries as a colored table with filters for
minimum level, component and message text, a Clear button and a Follow
(auto-scroll) checkbox. The log is outside any session, so the panel polls:
`server::pump_editor_events()` sends `"on_editor_log"` to every session when
`log_sequence()` advanced, at most every `kLogRefreshInterval` (100 ms), and
the panel appends the new rows and removes those over the limit. Only a
filter change rebuilds the table. A hidden panel does nothing; the shell sends
the same event when it shows a panel, so that it catches up.

## 7. wish-level UI primitives added for the editor

Four capabilities the editor needed didn't exist in wish before and were
added there (see root `CLAUDE.md`'s bison/wish modification-approval
workflow — each was proposed and implemented in `extern/wish` directly, not
worked around in genie). Full field/event contracts live in wish's own
`docs/ui-elements.md`; only *why genie needed them* is noted here.

- **Generic drag-and-drop** (`Element::drag_type`/`drag_payload`/
  `drop_type`, wired into `imgui_renderer::render_node()` via
  `ImGui::BeginDragDropSource`/`BeginDragDropTarget`, firing a `"dropped"`
  event on a successful drop). wish had no drag-and-drop at all before the
  Asset window needed a way to drop an asset tile onto an Inspector field.
- **`TableRow` drag/drop call site**: the generic mechanism above is wired
  into `render_node()`, but `Table`'s own render function never calls
  `render_node()` for its `TableRow` children (it draws each row's hit-test
  `Selectable` and cell content inline — the same reason `Table` was chosen
  over `TreeNode` in the first place). The Hierarchy window's row-level
  reparenting needed this fixed: the drag/drop block was extracted from
  `render_node()` into a standalone `handle_drag_drop(node, s)` free
  function, called both from `render_node()` (unchanged for every other
  element) and directly from `render_table()`'s row loop. The same commit
  added `ctrl`/`shift` booleans to `Table`'s `row_selected`/`row_activated`
  payload, captured at click time (needed for multi-selection, since a
  `Table`-backed list has no other way to distinguish a plain click from a
  modified one once the event is enqueued and drained later).
- **`MenuButton`**: wish had `Menu`/`MenuItem`/`MenuBar` but no way to open a
  popup menu from an ordinary toolbar button (only from a `Window`'s
  reserved menu-bar strip or an already-open `Menu`) — needed for the
  Hierarchy window's category-grouped create-by-class picker. `MenuButton`
  renders an ordinary `Button` and, on click, opens a popup around its own
  children, reusing `Menu`/`MenuItem`'s existing render/event logic
  entirely.
- **`wish::object_inspector` + `ColorEdit` + `InputText.multiline`**: wish
  had no widget for "show/edit a reflection-driven table of named fields"
  at all — this Inspector used to hand-roll one `Label` + editor pair per
  field (§4's old "Reflection, not hardcoding" text, now superseded), with
  no column alignment and no per-field description panel. `object_inspector`
  (§4 above, `extern/wish/docs/object-inspector.md`) is a genuine
  `ui_element` subclass, built via an explicit `set_target()` call (not
  self-populating on `set()`) because building its child rows means
  creating new elements, which — per wish's session locking model
  (`extern/wish/CLAUDE.md`'s "Session threading model") — only the write
  lock permits; a render function only ever holds the read lock. `ColorEdit`
  (new leaf widget, `ColorEdit3`/`4`) and `InputText`'s new
  `multiline`/`height` fields back two of `object_inspector`'s dispatch
  cases (`ColorField`-tagged `vector<float>` fields, `Multiline`-tagged
  `string` fields) but are ordinary standalone widgets any wish app can use
  directly. Backed by five new bison attributes (`Hidden`, `Order`,
  `ColorField`, `Multiline`, `DropTarget`, `bison/src/bison/
  bison_object.hpp`) that `object_inspector`'s dispatch reads — all
  advisory, UI-agnostic hints, the same shape as bison's pre-existing
  `DisplayName`/`Range`/`Enum`/etc.

## 8. Wiring

- `genie::context` (`src/server/genie_context.hpp`): `editor_manager_ptr editor_manager;`.
- `genie::context::attach_managers()` constructs
  `editor_manager::instantiate(scene_manager, event_manager)` after both
  dependencies exist; `context::find_manager()` maps
  `"__GenieEditorManager"_key` to it for `on_create_object()`.
- `src/server/genie_registry.cpp`: `register_editor_manager()`,
  `register_hierarchy_window()`, `register_inspector_window()`,
  `register_asset_window()`,
  `register_nav_mesh_editor_window()`, `register_editor_shell()` in
  `register_engine_classes()`. `MenuButton` is registered by wish's own
  `register_menu()`.
- `app/app_client.cpp` instantiates one `EditorShell` over RMI once the
  project's scene is loaded and sets its `"scene"`. The shell
  (`spec/21_editor_ux/DESIGN.md` section 3) creates the Hierarchy,
  Inspector, Assets and Navigation panels server-side (their layouts carry
  no `pos_x`/`pos_y`, so they dock), owns the menu bar, toolbar, Scene panel
  and `DockLayout`.

### Window move/resize vs. Viewport input

Every editor window is an ordinary wish `Window`; ImGui's own title-bar
drag (move) and edge-hover drag (resize) work on all of them unmodified,
*except* that the demo window's `Viewport` content is itself a
click-and-drag surface (camera pan/zoom, the transform gizmo,
click-to-select — §5 above). `Viewport`'s composited scene image
(`ImageWithBg(..., 0)`, `genie_ui_renderer.cpp`) is an ImGui item with no
id, so without countermeasures a click-drag on it falls through to ImGui's
own default "click-drag empty window body moves the window" behavior,
dragging the whole demo window instead of (or on top of) whatever the
click was actually for.

The fix lives at the renderer level, not on any one `Window` descriptor:
all three of genie's own renderers (`sdl3_gpu_renderer.cpp`/
`sdl3_gl_renderer.cpp`/`web_deferred_renderer.cpp`) set
`io.ConfigWindowsMoveFromTitleBarOnly = true` at ImGui setup, so a
click-drag only moves a window when it starts on the title bar —
never from a body click, `Viewport` or otherwise. Border-hover resize is
unaffected by this flag either way. This replaced an earlier
per-`Window` `"flags": 4` (`NoMove`) workaround on the demo window, which
worked but also made that one window impossible to move by its title bar;
`ConfigWindowsMoveFromTitleBarOnly` fixes the actual conflict (body clicks
vs. title-bar clicks) instead of disabling window movement outright.

The same three renderer setup blocks also add
`io.ConfigFlags |= ImGuiConfigFlags_DockingEnable` — off by default for
genie's own renderers since they don't share wish's `sdl3_renderer.cpp`/
`web_renderer.cpp` setup code, unlike a generic wish app.

## Multi-selection

`editor_manager` holds an ordered selection set; the last entry is the primary.

- **Selecting.** Ctrl/Shift click in the Hierarchy (toggle / range); Ctrl or
  Shift click in the Scene view (toggle). A plain click on an object that is
  already part of a multi-selection keeps the selection, so the group can be
  dragged; in the Hierarchy a double click narrows it to that row. (The tree
  reports the press, not the release, so a press cannot both keep a group for
  dragging and collapse it.)
- **Hierarchy drag.** Dragging a selected row moves every selected row, in
  listed order, as one undo step; rows inside a moved subtree travel with it.
- **Multi-selection transforms.** The gizmo applies to every selected object
  with a pose on an unlocked layer, skipping those inside another selected
  object (they follow their parent). Move shifts all by the same world delta.
  `pivot_mode` (the editor toolbar's pivot button) decides rotate and scale: `center`
  (bounding-box center of the objects' origins, world axes) and `active` (the
  primary object's pivot and axes) also move the others around that point;
  `individual` turns/scales each in place. Scale factors apply to each object's
  own axes. Ctrl-snap measures on the primary object for moves, and snaps the
  angle or factor applied for rotate/scale. One drag is one undo step.
- **Inspector.** With more than one object selected it shows only a message;
  editing needs a single selection.
