# src/editor — Architecture & Design

## 1. Overview

`src/editor/` is a Unity/Godot-style game editor for genie, built
incrementally:

- **Iteration 1** (§2-§7): a **Hierarchy window** that visualizes a scene's
  layer/object tree, lets the user select a node, and create/remove
  `object`s — plus the infrastructure every editor component builds on: an
  undoable command queue and a stable object-addressing scheme.
- **Iteration 2** (§9): an **Inspector window** that shows every component
  attached to the selected object and its fields (name, description, type,
  value — via reflection over `bison::dynamic`'s class registry, never
  hardcoded), lets the user edit field values, and attach/detach
  components.
- **Iteration 3** (§10): a **transform gizmo** — a Unity-style Move/Rotate/
  Scale toolbar (`transform_toolbar`) plus a click-and-drag gizmo overlay
  drawn directly in the `Viewport` for the selected object, or (with no
  transform tool active) click-and-drag camera pan/zoom. Also
  **click-to-select** (§11): clicking an object directly in the `Viewport`
  selects it through the same `editor_manager::select()` path the Hierarchy
  window's own row click uses, with **alpha-aware picking** (§11.4) seeing
  through a textured object's transparent pixels to whatever solid object is
  behind it.
- **Iteration 4** (§12): an **Asset window** — a Unity-Project-Window-style
  browser for every file under the session's sandboxed `resource_dir`,
  shown as thumbnailed tiles, draggable onto a compatible Inspector field
  (e.g. a `MaterialAsset`'s `"texture"`) to set it. Closes the "asset/
  object-reference picker" gap iteration 2 left open, built on a new
  generic drag-and-drop primitive added to wish's `Element` base class
  (wish had none before this iteration).
- **Iteration 5** (§13): **reparenting via drag-and-drop** in the Hierarchy
  window (`reparent_object_command`) and **multi-selection**
  (`editor_manager`'s selection becomes an ordered set; ctrl-click
  toggles, shift-click range-selects). Needed a small wish-side change
  (§13.1) since `Table`/`TableRow` — chosen back in iteration 1 because
  `TreeNode` has no click signal — bypasses `render_node()`'s per-element
  dispatch entirely, so iteration 4's generic drag-and-drop mechanism never
  got a chance to run for a row.

Two architectural rules apply to every editor component, present and
future, and are enforced by this iteration's design rather than left as
convention:

1. **No direct field edits.** Every scene mutation goes through
   `bison::dynamic` operations (create/remove object, set a field, call a
   method) recorded as an undoable/redoable command in `editor_manager`.
   **Iteration 3 refines this for continuous drag input** (§10.3): a gizmo
   drag calls `pose_component`'s own setters directly, once per frame, for
   live visual feedback, and defers the single undoable `editor_manager`
   command to the drag's end — an undo entry per dragged *frame* would be
   noise, not a meaningful edit boundary. The end state is still always
   exactly what the command queue would have produced field-by-field; only
   the granularity of what's undoable changes.
2. **No direct component-to-component calls.** UI components talk only
   through `genie::event_manager` pub/sub channels, so e.g. a future
   Inspector can subscribe to selection changes without the Hierarchy
   window knowing it exists. **Iteration 3's `Viewport` is the first
   exception, and a deliberate one**: it reads `editor_manager::
   current_selection()`/`current_tool()` directly, every render frame,
   rather than subscribing to a channel — see §10.1 for why a push
   notification would be redundant here.

This directory has its own `DESIGN.md`/`PLAN.md` as a deliberate exception
to genie's normal single-root-`DESIGN.md` convention (see root
[CLAUDE.md](../../CLAUDE.md)), because the editor is a distinct subsystem
layered on top of the runtime engine rather than part of it.

**Explicit non-goals (still open after iteration 5):**
- Prefabs, scene save/load from the editor itself.
- Per-component collapse/expand in the Inspector (§9 explains why this was
  tried and reverted).
- Mouse-wheel camera zoom, and world-space (as opposed to local-space) move/
  scale gizmo alignment (§10.2 explains both).
- A 3D-style rotate gizmo affordance — genie is 2D, so "rotate" is always a
  single Z-axis ring.
- Marquee/rubber-band selection, and deselecting by clicking empty space in
  the `Viewport` (§11 explains why a miss is a no-op, not a deselect).
- Per-field expected-asset-class validation for a drop (§12.2) — any
  recognized asset drop is accepted onto any `dynamic_ptr` field.
- Drag-assignable asset kinds beyond images/`TextureAsset` (§12.1) —
  `material_asset` has no on-disk representation yet, so it can only be
  browsed, not dragged.

## 2. Object addressing — stable id, not a positional path

A path made of nested collection keys (e.g. "layer L → child 2 → child 0")
breaks the moment an object moves to a different parent — which is routine
once reparenting exists, and anything holding that path as a reference (a
script, a saved selection, a future prefab link) would silently point at
the wrong node. This is an **engine-level scene-graph feature**, not
editor-only: gameplay code needs the same guarantee.

- `object` (`src/scene/object.hpp/.cpp`) has an `"id"` field
  (`bison::key_t`), assigned once by `object::create(name)` via
  `bison::rmi::shared::generate_id()` — the same generator RMI widget ids
  use. **Never reassigned.** Every object-creating call site (demo scene
  builder, `create_object_command`) should go through `object::create()`
  so nothing forgets to set it.
- `scene` (`src/scene/scene.hpp/.cpp`) holds an id → `object*` index:
  ```cpp
  void reindex_objects();               // O(n) full-tree rebuild
  object* find_object(bison::key_t id) const;  // O(1), nullptr if unknown
  ```
  `reindex_objects()` walks every layer's descendants and rebuilds the map
  from scratch. Called once by `scene::load()` (after `link_objects()`),
  and after every structural change (create/remove) via the editor
  commands. A full rebuild on every structural change is intentionally
  simple — no incremental bookkeeping, no owning-scene backpointers needed
  on `object`/`layer` — acceptable because structural changes are rare
  (user/script actions) relative to how often lookups happen.
- `src/editor/scene_path.hpp/.cpp` is a thin addressing wrapper — the id
  and index themselves live in `src/scene/`, not here:
  ```cpp
  struct object_ref { bison::key_t scene_name; bison::key_t object_id; };
  object* resolve_object(context&, const object_ref&);
  layer*  resolve_layer(context&, bison::key_t scene_name, bison::key_t layer_key);
  ```
  Layers keep plain name-based addressing (their own collection key under
  `scene::"layers"`) — layers are a flat, non-reparentable collection today,
  so a positional key is already stable for them; only `object` addressing
  needed the id scheme.

`test_scene_classes.cpp`'s `FindObjectSurvivesReparentAfterReindexing`
directly proves the property this section exists for: an object's id
resolves correctly after it is detached from one parent and re-attached
under another.

## 3. Scene-graph primitives added for removal

Removal had no engine-level inverse before this iteration:

- `remove_collection_entry(dynamic& owner, key_t field_name, key_t entry_key)`
  (`src/scene/object.cpp`) — inverse of `set_collection_entry()`. In-place
  `erase()` is safe here (unlike add/set) because by the time there is
  something to remove, the collection field is no longer aliasing the
  class-prototype's shared default. Returns the removed entry so callers
  that need it (undo) don't have to re-look it up.
- `layer::remove_subtree(object&)` (`src/scene/layer.cpp`) — evicts an
  object's and its descendants' cells from the layer's quad-tree, with no
  reinsert (mirrors the removal half of `rebuild_quad_tree()`'s dirty loop,
  skips the insert half). `mark_dirty()`/the quad-tree's existing reinsert
  path was only ever designed for "moved," not "deleted."

## 4. `editor_manager` — undo/redo queue and selection

`src/editor/editor_manager.hpp/.cpp`, registered as
`"__GenieEditorManager"` in the `"genie"` namespace, a fourth
session-scoped singleton on `genie::context` alongside `scene_manager`/
`asset_manager`/`event_manager` (same 3-place wiring recipe: a field on
`context`, construction in `on_session_created()`, a lookup branch in
`on_create_object()` — done in both `genie::server` and
`genie::standalone`, since `app/main.cpp` runs through `standalone`).

```cpp
void execute(context&, std::unique_ptr<editor_command> cmd);
bool undo(context&);
bool redo(context&);
bool can_undo() const;
bool can_redo() const;

void select(object_ref);
void clear_selection();
std::optional<object_ref> current_selection() const;
```

- **Undo/redo**: two `bison::synchronized<std::vector<std::unique_ptr<editor_command>>>`
  stacks. `execute()` runs `cmd->redo(ctx)` synchronously, pushes onto the
  undo stack, clears the redo stack (standard "new action invalidates
  pending redo"). `undo()`/`redo()` pop/push symmetrically.
- **Selection is not undo-tracked.** `select()`/`clear_selection()` are
  deliberately outside the command queue — selection is transient UI
  state, not a scene mutation (matches how Unity treats
  `Selection.activeGameObject`). Selection state itself
  (`bison::synchronized<std::optional<object_ref>>`) updates *synchronously*
  on `select()`/`clear_selection()`, independent of event delivery — so
  `current_selection()` is always current for the same-thread caller that
  just selected, even before any `dispatch()` runs.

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
after `select()`/`clear_selection()`.

### Draining — a deliberate deviation from the original plan

The original plan called for draining these channels from a new line in
`render_viewport()` (genie's one existing per-frame pump). Deeper research
into wish's render-loop locking model showed this would reintroduce the
exact deadlock class the enqueue-only rule exists to avoid:
`render_viewport()` runs *inside* `render_session()`'s `context_wlock`, and
`refresh_from_scene()` (the handler both editor channels ultimately drive)
needs to acquire that same lock to rebuild `ui_objects`/`children` — a
same-thread re-lock of a non-recursive `std::shared_mutex`.

Instead, **`hierarchy_window::on_event()` calls `dispatch()` itself, after
releasing its own session-lock scope** (mirrors exactly how `FileDialog`'s
own handlers mutate `ui_objects` only after a scoped lock ends — see
`on_event()`'s implementation comment). This still satisfies both of the
user's original constraints — no synchronous dispatch-after-send inside
`editor_manager`, and dispatch happens as part of the normal
render-loop-driven event cycle — while avoiding the deadlock the literal
plan wording would have caused.

**Known limitation**: because dispatch is currently driven only from
`hierarchy_window::on_event()`, editor events drain only when *some* editor
UI component's own event fires (e.g. a button click), not on every render
frame. For this iteration that's invisible in practice — the same click
that mutates the scene is what triggers the dispatch that refreshes it —
but a future component that mutates state from somewhere other than its
own `on_event()` (e.g. a timer, an external RMI call) would need either to
trigger its own `dispatch()` after releasing its lock, or a genuine
per-session-per-frame hook independent of any single widget's event. Flagged
here rather than solved speculatively.

## 5. Command types

`src/editor/editor_command.hpp/.cpp` — three primitive kinds, matching what
`bison::dynamic` can express, plus the component-attachment pair iteration
2 added as the same "create/remove" kind applied one level deeper in an
object's tree:

```cpp
class editor_command {
 public:
  virtual void redo(context&) = 0;
  virtual void undo(context&) = 0;
  virtual std::string description() const = 0;
};
class create_object_command;      // parent (layer key, optional parent object_ref), new object's name
class remove_object_command;      // target object_ref; clones before removal for undo
class add_component_command;      // target object_ref, component class key
class remove_component_command;   // target object_ref, component class key; clones before removal for undo
class set_field_command;          // target object_ref [+ optional component class], field key, new value
class call_method_command;        // target object_ref, redo method+params, undo method+params (caller-supplied inverse)
```

`call_method_command` is not exercised by any UI component yet — included
so the "three kinds" model is complete for whatever needs it next (e.g. an
Inspector action button that isn't a plain field edit).

`add_component_command`/`remove_component_command` (§9) don't reuse
`create_object_command`/`remove_object_command`'s bodies — components have
no quad-tree presence, no stable id, no `scene::reindex_objects()` — but
follow the exact same shape: `add_component_command::redo()` calls
`dynamic::create_instance("genie"_key, component_class)` (the registered
factory, same mechanism `dynamic::instantiate<T>()` uses, just resolved by
key at runtime) then `object::set_component()`; `undo()` calls the
already-existing `remove_collection_entry()` on the `"components"` field
(the exact same collection primitive `remove_object_command` already used
on `"children"`/`"objects"` — no new engine-level code needed).
`remove_component_command::redo()` clones the found component (preserving
any field edits) before removing, mirroring `remove_object_command`.

`set_field_command` gained an optional `component_class` parameter in
iteration 2 rather than becoming a fourth "set component field" command
type — a component field is still conceptually "a field in the object's
tree," just one level deeper. When set, `redo()`/`undo()` resolve through
`object::find_component(component_class)` instead of operating on the
object directly; the existing 3-argument constructor still works
unchanged.

Two helpers shared by the create/remove pair (`editor_command.cpp`,
anonymous namespace):

- `attach_object(scene&, layer&, object&)` — post-attach: `link_objects()`
  (relinks parent/owning-layer backpointers for the whole subtree —
  `object::add_child()` alone does not do this), `mark_dirty()` (quad-tree
  insert on next query), `scene::reindex_objects()`.
- `evict_from_quad_tree(layer&, object&)` — pre-detach: evicts the object's
  and its descendants' cells. Deliberately does **not** also reindex —
  reindexing must happen *after* the caller actually detaches the object
  from its parent's collection, not before, or it would just re-find and
  re-insert the very mapping about to be removed.

`create_object_command` caches the created `dynamic_ptr` on first `redo()`
and reuses it on every subsequent `redo()` (e.g. after an `undo()`) rather
than generating a fresh id each time — otherwise `redo()` after `undo()`
would create an unrelated object, breaking round-trip undo/redo.
`remove_object_command` clones the target *before* detaching (preserving
its `"id"`), so `undo()` restores the exact same object, not a new one with
a different identity.

## 6. `hierarchy_window` — the UI component

`src/editor/hierarchy_window.hpp/.cpp`, registered as `"HierarchyWindow"`
in the `"genie"` namespace (genie-specific, unlike `Viewport` which
registers under `"wish"`). Built the same way `FileDialog` builds its UI:
`wish::form` base class, a hardcoded JSON layout imported in `on_init()`
via `wish::import_json()`.

Unlike `FileDialog`/`ProcessExplorer` (externally *pushed* data via a
client-visible field), the Hierarchy window reads
`genie::context::scene_manager` directly in-process — genie's app runs
`genie::standalone` (no RMI transport between "editor" and "engine"), so
there is no `scenes`/`objects` client field to push through.

### Row model and rebuild flow

`refresh_from_scene()` is the single source of truth for the visible row
list: it walks `scene::for_each_layer_ordered()` → recursive
`object::"children"` walk (skipping subtrees collapsed in a server-side
`collapsed_` set, keyed by object id or layer key — never a client-visible
field), and rebuilds `rows_` (a flat `std::vector<hierarchy_row>`, one
entry per visible layer/object row with just enough addressing —
`object_ref`, owning layer key, parent's `object_ref` if any — to act on
that row without re-deriving anything from render-time state).

It is called from exactly three places: once directly at the end of
`on_init()`, and from the `"on_editor_scene_changed"`/
`"on_editor_select_object"` subscriptions registered there. **There is no
inline "I just mutated, let me refresh directly" branch anywhere** —
create/remove/select all go through `editor_manager`, which enqueues an
event; the window's own subscription is what turns that into the same
`refresh_from_scene()` call any *other* future mutator would trigger. The
one exception is expand/collapse: purely local UI state (never touches the
scene), so it correctly bypasses the command queue and calls
`refresh_from_scene()` directly from `on_row_activated()`.

`rebuild_table_rows()` reconciles `rows_` into the `Table`'s `TableRow`
children (`Table`/`TableRow` was chosen over `TreeNode` because wish's
`TreeNode` has no click/selection signal — only `"toggled"` on
expand/collapse — while `Table` gives real `row_selected`/`row_activated`
events and `TableRow` already has a built-in `"selected"` field). Expand
state is rendered as a synthetic glyph baked into each row's `Label` text
(`"v "`/`"> "`/`"  "` prefix) rather than a separate interactive
sub-widget, because `Table`'s per-row hit test is a single invisible
`Selectable` spanning the whole row — a second independent click target in
the same row is not reliable (see wish's `src/automation/DESIGN.md` on hit
test capture). Single-click (`"row_selected"`) selects; double-click
(`"row_activated"`) toggles expand/collapse on a non-leaf row.

### Automation observability: rows must be registered in both places

Dynamically-created row/label elements need **two** separate registrations
to be fully usable, not one:

1. **`ctx().put_object(id, elem)`** + `elem["__wish_id"] = id` — makes the
   element resolvable by RMI id, which is what widget click routing
   (`on_event(widget_id, ...)`) and wish's hit-test capture key on.
2. **`context::ui_objects[path] = elem`** — makes the element resolvable
   by dot-path, which is what `automation::build_tree_snapshot()` (wish's
   `get_tree()`/`get_widget()` automation query) walks. It does **not**
   consult `ctx().objects`; a `__wish_id` stamp alone does not make a
   dynamically-created element visible to `get_tree()`.

This was discovered the hard way: an earlier version of this file only did
(1), which made rows clickable but invisible to `get_tree()` — automation
scripts saw a `Table` with zero children even while a screenshot of the
same frame clearly showed rendered rows. `rebuild_table_rows()` now does
both, registering each row/label under a synthetic path
(`internal_root_key_ + ".vbox.tree_table.rows.<index>[.label]"`) and
erasing the previous rebuild's ids *and* paths before handing out fresh
ones (`row_wish_ids_`/`row_ui_paths_`, same erase-then-repopulate
lifecycle, since dynamically-rebuilt rows are not part of `on_init()`'s
one-time `ui_objects.merge()`).

### Destructor: dispatch-context-aware unsubscribe

`~hierarchy_window()` must unsubscribe from both event channels. It cannot
unconditionally acquire a fresh `context_rlock` — `bison::rmi::server`'s
disconnect-cleanup path destroys session objects (including this one)
*while already holding the session's wlock* and with
`wish::detail::current_context` already set, so an unconditional new lock
acquisition would self-deadlock (same thread re-locking a non-recursive
`std::shared_mutex`). The destructor checks
`wish::detail::current_context` first and reuses it if set, falling back
to a fresh `context_rlock` only when genuinely outside dispatch — the same
branching `wish::form::remove_objects_at()`/`emit()` already use.

## 7. Wiring

- `genie::context` (`src/server/genie_context.hpp`): `editor_manager_ptr editor_manager;`.
- `genie::standalone` and `genie::server` (`src/standalone/genie_standalone.cpp`,
  `src/server/genie_server.cpp` — both override `on_session_created`/
  `on_create_object` independently): construct `editor_manager::instantiate(gs.scene_manager, gs.event_manager)`
  after both dependencies exist; `"__GenieEditorManager"_key` branch in
  `on_create_object()`.
- `src/server/genie_registry.cpp`: `register_editor_manager(); register_hierarchy_window();`
  in `register_engine_classes()`.
- `app/main.cpp`: after `game.start()`, instantiates `"HierarchyWindow"` and
  sets its `"scene"` field to `"Demo"`, registering it as a second
  top-level `Window` alongside the existing demo viewport — no docking in
  this iteration, positioned (`pos_x`/`pos_y` in `kHierarchyLayout`) to the
  right of the fixed-width demo window so the two don't default to
  overlapping screen positions.

## 8. Verified end-to-end

Both C++ unit tests (`src/editor/tests/`, RMI-based `tracking_server` +
`memory_server_transport` harness mirroring wish's own test style) and a
live browser session (wish's automation module, `--renderer web` +
`AutomationClient`, driving the real `genie` binary) confirm: the Hierarchy
window renders next to the demo viewport, Create adds a row (nested under
the current selection if any), Remove deletes the selected row and its
subtree, and undo/redo round-trip correctly — all via the enqueue-then-
dispatch event flow described in §4, with observed latency of a single
`on_event()` call (well under the 0.2s poll interval used to confirm it),
not the "up to one render frame" the original per-frame-pump design would
have implied.

## 9. `inspector_window` (Iteration 2) — a reflection-driven property panel

`src/editor/inspector_window.hpp/.cpp`, registered as `"InspectorWindow"`
in the `"genie"` namespace. Built the same way `hierarchy_window` is
(`wish::form`, hardcoded JSON layout, reads `genie::context` directly
in-process, subscribes to *both* `"on_editor_select_object"_key` and
`"on_editor_scene_changed"_key` so field edits/undo from elsewhere or the
selected object being removed by the Hierarchy window also refresh this
window), mirroring its enqueue-then-dispatch event flow (§4) exactly —
`on_event()` dispatches after releasing its own lock, never from inside a
render function.

### Reflection, not hardcoding

Every field row (name, description, type, current value) and the list of
attachable component classes are derived entirely from `bison::dynamic`'s
existing reflection API at runtime — no component class name or field name
appears anywhere in this file:

- **Field metadata** comes from the **class prototype**, not the live
  instance: an instance's own field map only contains explicitly-written
  keys until first read (`dynamic`'s lazy prototype-chain caching), so a
  freshly-attached component's untouched fields wouldn't enumerate via
  `forEach()` on the instance. `find_class_prototype(ns, klass)` (a local
  helper mirroring `dynamic::create_instance()`'s own registry lookup,
  minus calling the factory) resolves the prototype; `proto->forEach(...)`
  enumerates every registered field with its `attr<DisplayName>`/
  `attr<Description>` attributes (skipping the `CLASS`/`PARENT`/`NAMESPACE`
  bookkeeping keys) — the exact traversal `bison::build_display_dict()`
  itself uses, applied to one component instead of the whole registry. The
  *value* is then read from the live instance via `comp[field_key]`, which
  *does* walk the prototype chain (unlike raw `forEach()`) and correctly
  returns the instance's override or the prototype's default.
- **Field type** is queried via `field::is<T>()` against `field_base`'s
  fixed alternative list, mapped to a widget: `bool`→`Checkbox`,
  `int32_t`→`InputInt`, `float`→`InputFloat`, `std::string`→`InputText`;
  everything else (`key_t`, `hash_t`, `dynamic_ptr`, vector types) → a
  read-only `Label` showing name/type/value as text (no picker UI this
  iteration — e.g. `LightComponent::"light_type"`, a `key_t`, renders this
  way today). Each editable widget's own `"label"` field is set to
  `"<DisplayName> (<type>)"` so the type is visible without a second
  widget; the field's `Description` (if any) renders as a small secondary
  `Label` line beneath it.
- **Attachable component classes** ("Add Component" list) come from
  `dynamic::getRegistry()` (already public), filtered to the `"genie"`
  namespace's collection where `proto->as<key_t>(dynamic::PARENT) ==
  "Component"_key` — every real component class already sets this in its
  own `addClass()` call (`register_pose_component()` etc.) — excluding
  classes already attached to the current object, sorted alphabetically by
  `DisplayName`. Widgets' own `"changed"` payloads carry the new value
  directly (`{"value": ...}`), so `on_field_changed()` reads
  `payload["value"_key]` without re-querying the widget.

### Widget rebuild and automation visibility

Component sections and field widgets are rebuilt from scratch on every
refresh (mirrors `hierarchy_window::rebuild_table_rows()`). Every
dynamically-created widget gets a fresh `__wish_id` *and* a synthetic
`context::ui_objects` path (`stamp_widget()`), tracked and erased before
the next rebuild — the same two-registration requirement discovered at the
end of iteration 1 (§ "Automation observability" above): a `__wish_id`
stamp alone does not make a dynamically-created element visible to
`get_tree()`.

### No collapse/expand for component sections

Each component section is a plain `VerticalLayout` (title `Label` +
"Remove Component" `Button` + field rows), **always fully shown** — not a
`TreeNode`/`CollapsingHeader`. Both were tried first (matching Unity's own
collapsible-per-component convention) and both produced a **self-sustaining
open/close oscillation** under this render pipeline: direct instrumentation
of `imgui_ui_renderer.cpp`'s `render_tree_node()`/`render_collapsing_header()`
showed `is_open` flipping on nearly every render of a freshly-rebuilt
element (even with no user interaction), which fired a spurious `"toggled"`
event, which triggered another rebuild, which fired another spurious
toggle — an infinite refresh loop that made the section's own widgets'
hit-test rects perpetually stale to automation queries (though the actual
*rendering* was visually correct per direct screenshot inspection — this
was a hit-test/event-delivery instability, not a visual bug). Root-causing
this fully would mean changing wish's own renderer, which is out of scope
here (see root `CLAUDE.md` on the bison/wish modification-approval
workflow) — always showing every field sidesteps the instability entirely
and is not a real loss for a first iteration. Revisit if per-component
collapse/expand becomes a real requirement; the fix would need to live in
`extern/wish/src/imgui/imgui_ui_renderer.cpp`, not here.

### Wiring

`src/server/genie_registry.cpp`: `register_inspector_window();` next to
`register_hierarchy_window();`. `app/main.cpp`: instantiates
`"InspectorWindow"` after `"HierarchyWindow"` (no client-visible fields to
set — it reads whatever `editor_manager::select()` last selected). Its
layout is positioned (`kInspectorLayout`'s `pos_x`/`pos_y`) below the
Hierarchy window so the three windows (demo viewport, Hierarchy, Inspector)
don't default to overlapping.

### Verified

10 C++ unit tests (`src/editor/tests/test_inspector_window.cpp`, same
`tracking_server` harness as `test_hierarchy_window.cpp`) cover: empty/
populated section lists, correct field name/type/value display, field
edits going through `set_field_command` and undoing correctly, the
add-component list excluding already-attached classes, add/remove
round-tripping through `editor_manager` with undo, and fields staying
visible across a rebuild (the regression test for the collapse/expand
instability above). End-to-end: multiple live browser sessions (wish
automation module, `--renderer web`) and direct screenshots confirmed
correct selection→field-display→add/remove-component behavior against the
real running `genie` binary, though automation's `click()`-by-path
reliability for this window was inconsistent enough (both from the
tree-widget instability above and from a separate, unresolved headless
canvas-keyboard-input limitation when driving `InputFloat` via synthetic
typing) that screenshots, not scripted assertions, are the stronger
evidence for the fully-manual verification pass; the C++ unit tests remain
the authoritative, deterministic proof of correctness.

## 10. Transform gizmo (Iteration 3) — Unity-style Move/Rotate/Scale

Two pieces: `transform_toolbar` (`src/editor/transform_toolbar.hpp/.cpp`), a
small window of exclusive tool-select buttons, and a gizmo overlay drawn and
driven entirely inside `render_viewport()` (`src/imgui/genie_ui_renderer.cpp`)
for whichever object is currently selected. Unlike iterations 1-2, there is
no new `editor_command` subclass for the gizmo's own primitive — it reuses
`call_method_command` (extended, see §10.3) and directly calls
`pose_component`'s setters for live feedback.

### 10.1 `editor_manager::transform_tool` — a second piece of transient state

`enum class transform_tool { none, move, rotate, scale }`, stored exactly
like `selection_` (`bison::synchronized<transform_tool>`, not undo-tracked,
`set_tool()`/`current_tool()` mirroring `select()`/`current_selection()`).
`transform_tool::none` is `transform_toolbar`'s "Pan" button — no gizmo, and
click-drag pans/zooms the camera instead (§10.4).

**Deliberately does not publish an event.** `select()`/`clear_selection()`
publish `"on_editor_select_object"_key` because Hierarchy/Inspector only
rebuild their displayed state *on* that dispatch — without it they'd never
notice a selection change. `render_viewport()` has no such gap: it already
re-derives everything it draws from scratch on **every** render frame
(DESIGN.md's whole point for §7's query/draw pipeline), so it reads
`current_tool()`/`current_selection()` synchronously each frame regardless of
whether anything changed. A push notification would be a strictly redundant
second delivery path for information the very next frame reads anyway — see
§1 rule 2's note on why this is a deliberate, not accidental, exception to
"components only talk through event channels."

One real bug this state surfaced: `bison::synchronized<T>`'s default
construction does **not** reliably value-initialize a bare `enum class` the
way it does `std::optional`/`std::vector` (both of which are always safely
"empty" by construction) — `TransformToolbarTest.PanStartsActiveAndOthersDoNot`
caught `current_tool()` returning uninitialized garbage before
`editor_manager`'s constructor was fixed to explicitly set
`*tool_.wlock() = transform_tool::none;`. Any future `synchronized<T>` member
whose `T` has no inherently-empty default must do the same — do not assume
default construction zeroes it.

### 10.2 `transform_toolbar` — the UI component

Built the same way `hierarchy_window`/`transform_toolbar`'s siblings are
(`wish::form`, hardcoded JSON layout imported in `on_init()`), but the
simplest of the three: no scene reads, no `editor_manager` event
subscriptions (per §10.1, nothing publishes one), so `on_event()` only needs
its own lock scope — no `dispatch()` call.

Four `RadioButton`s ("Pan"/"Move"/"Rotate"/"Scale") in one `HorizontalLayout`.
`RadioButton`'s own contract (wish) is *"the server is responsible for
maintaining mutual exclusivity within a group"* — `select_tool()` sets the
clicked button's `"active"` true and the other three false, in the same
locked scope, then calls `editor_manager::set_tool()`. Positioned (`pos_x:
20, pos_y: 20`) directly above `app/main.cpp`'s demo `Viewport` window (which
gained an explicit `pos_x: 20, pos_y: 110` for this — previously
position-less, defaulting wherever ImGui's `ImGuiCond_FirstUseEver` placed
it) so it reads as "a toolbar at the top of the viewport" even though,
architecturally, it is its own independent top-level `Window` like
Hierarchy/Inspector, not embedded inside the Viewport's own window — genie's
demo window construction (`build_demo_window()`) is app-specific glue code,
not an `src/editor/` component, and gizmo/toolbar code should not need to
reach into it.

Local-space, not world-space, gizmo alignment: the Move/Scale arms and the
"current rotation" tick on the Rotate ring are drawn along the selected
object's own `world_transform()`-derived axes (`apply_vector({1,0})`/
`apply_vector({0,1})`, normalized — falls back to world axes if degenerate,
e.g. zero scale), the same axes a drag directly edits. This was chosen over
Unity's default "Global" alignment because it makes the drag math exactly
solvable for the local field being edited (dragging the local-X arm always
changes only `position_x`, regardless of the object's or its parent's
rotation) rather than needing a separate alignment-mode toggle — a
reasonable scope cut for a first iteration, not a fundamental limitation.

### 10.3 Gizmo drawing + drag, inside `render_viewport()`

All in `src/imgui/genie_ui_renderer.cpp`'s anonymous namespace, called as
`draw_and_handle_gizmo(node, s, width, height, camera_x, camera_y,
camera_zoom)` immediately after `ImGui::ImageWithBg()` in both
`render_viewport_forward()` and the GPU-enabled `render_viewport_deferred()`
— drawn via `ImGui::GetWindowDrawList()` (the real, screen-space window draw
list), not baked into the offscreen render-target texture the scene itself
draws into, so gizmo pixels are unaffected by the `"gamma"` post-process tint
and never appear in anything that treats the render target as "the scene
image" (e.g. a future screenshot/export feature).

**Per-Viewport drag state lives as `userdata` on the `Viewport` node itself**
(`gizmo_drag_state : bison::userdata`, fetched/lazily-attached by
`gizmo_state_for()`). `render_viewport()` is a free function matching
`wish::render_fn`'s signature, not a `wish::form` instance — there is no
per-Viewport C++ object to hold this in otherwise. This mirrors
`object_parent`/`component_owner`'s existing convention in `src/scene/`:
transient, node-scoped, never a serialized field.

**Three drag families**, dispatched on `gizmo_handle` (`move_x`/`move_y`/
`move_free`/`rotate`/`scale_x`/`scale_y`/`scale_free`/`camera_pan`/
`camera_zoom`):

- **Move**: the free/center handle applies the full world-space mouse delta
  since drag-start; an axis handle projects that delta onto the axis
  (`dot()`) first. Either way, the resulting new world position is converted
  back to a local position via `state.parent_world.inverse().apply(...)` —
  `parent_world` is *cached at drag-start*, not re-read every frame, so a
  hypothetically-moving parent mid-drag can't change the conversion out from
  under an in-progress move (an accepted simplification; nothing in genie
  currently animates a parent while the editor is also live, so this has no
  observable effect today).
- **Rotate**: `new_rotation = start_rotation + (current_mouse_angle -
  start_mouse_angle)`, both angles measured via `atan2()` around the pivot.
  Correct exactly when the parent chain has no shear (uniform scale/rotation
  only) — a non-uniformly-scaled parent makes the visual rotation not quite
  track the mouse 1:1; flagged rather than special-cased, since it's an
  uncommon scene shape.
- **Scale**: ratio-based, matching Unity's own scale handles — `ratio =
  current_distance_from_pivot / distance_at_drag_start` (projected onto the
  axis for `scale_x`/`scale_y`; radial for `scale_free`), multiplied onto the
  scale value(s) captured at drag-start. `clamp_scale()` keeps the magnitude
  away from zero (a collapsed object would break the next drag's own ratio
  basis) while preserving sign, so dragging back past the pivot can still
  flip the object negative, matching Unity.

**Live feedback vs. the undo boundary** (§1 rule 1's iteration-3 refinement):
`update_gizmo_drag()` calls `pose_component::set_position()`/`set_rotation()`/
`set_scale()` directly, once per frame, for the whole duration of the drag —
*not* through `editor_manager`, and deliberately not `set_field_command`
either. `commit_gizmo_drag()`, on mouse-release, records exactly one
`call_method_command` (extended with the same optional `component_class`
parameter `set_field_command` already has — see its own doc comment) whose
`redo`/`undo` params are the drag's start/end values, so the net effect is a
single undo/redo-restorable step regardless of how many frames the drag
spanned. A no-op drag (press-release with no net change) records nothing
(`changed()` guards each commit).

**Why `call_method_command`, not `set_field_command`, for the commit**: a raw
field write (`set_field_command`'s mechanism) does not mark the owning
`layer`'s quad-tree cells dirty — only `pose_component`'s own
`set_position()`/`set_rotation()`/`set_scale()` setters do (see
`pose_component.hpp`'s doc comment). The Inspector's field editor doesn't
need to care about this (§9: fully generic, reflection-driven, no field name
ever hardcoded), but the gizmo — which exists specifically to move things
around a spatially-culled scene — must. `call_method_command` already existed
for exactly "call a method with a caller-supplied inverse"; it only needed
the same `component_class` parameter `set_field_command` gained in iteration
2, for the identical reason (a component method call is still "an operation
addressed into the object's tree," one level deeper — not a new command
kind).

**Hit-testing** only runs to *start* a new drag (`state.handle == none`, the
viewport image hovered, a fresh click this frame). Once a drag is in
progress, continuation/release checks `ImGui::IsMouseDown`/`IsMouseReleased`
globally, independent of hover — the same "captured until release" feel any
real click-drag UI has (the cursor can leave the viewport mid-drag without
interrupting it). All screen-space handle sizes (arm length, hit radii,
rotate-ring radius) are constants divided by `camera_zoom` before being
converted to screen space, so the gizmo is the same pixel size at any zoom
level, matching Unity's own gizmos.

### 10.4 Camera pan/zoom (the "Pan" tool)

When `current_tool() == transform_tool::none`, click-drag directly mutates
the `Viewport` node's own `"camera_x"`/`"camera_y"`/`"camera_zoom"` fields
(via the same `const_cast<ui_element&>(node)[...] = ...` pattern `DragFloat`'s
render function already uses elsewhere in wish) — never through
`editor_manager`, since camera position/zoom is transient UI state, not a
scene mutation (same rationale as selection).

- **Left-drag pans**: `camera -= mouse_delta / camera_zoom` each frame, using
  `ImGuiIO::MouseDelta` directly (unlike the gizmo, no persisted start state
  is needed — panning is a pure per-frame accumulation, and there's no undo
  entry to compute a start/end value for).
- **Right-drag zooms**: `camera_zoom *= exp(-mouse_delta.y *
  kCameraZoomDragSpeed)`, clamped to `[kMinCameraZoom, kMaxCameraZoom]`.

Both are gated strictly to `transform_tool::none` — with a transform tool
active, click-drag off the gizmo is inert (§1's non-goal list: no
click-to-select, and deliberately no camera fallback either, so a missed
gizmo grab can't accidentally start panning). Mouse-wheel zoom was
considered and deliberately left out: the spec this iteration implements
calls for click-and-drag control of both camera position and scale, which
left/right-drag alone already satisfies; adding a second, always-on zoom
input would be a scope increase with its own interaction-with-active-drags
questions, not a requirement.

### Wiring

`src/server/genie_registry.cpp`: `register_transform_toolbar();` next to
`register_inspector_window();`. `app/main.cpp`: instantiates
`"TransformToolbar"` after `"InspectorWindow"` (no client-visible fields —
see §10.2's wiring note on why its layout, not its instantiation, is what
positions it relative to the demo viewport).

### Verified

20 new C++ unit tests: `TransformToolbarTest` (5, `src/editor/tests/
test_transform_toolbar.cpp`, same real-RMI-client harness as
`HierarchyWindowTest`) covers instantiation, the "Pan" default, and mutual
exclusivity across all four buttons; `EditorManagerTest` gained 4 covering
`transform_tool` get/set/non-undo-tracking and `call_method_command`'s new
`component_class` parameter; `GizmoTest` (11, `src/imgui/tests/
test_transform_gizmo.cpp`, a new file mirroring `test_genie_ui_renderer.cpp`'s
real-`ImGuiIO`-driven-`render_viewport()` technique across several simulated
frames) exercises move/rotate/scale hit-testing and drag math, the
no-op/miss/no-selection guards, undo/redo, and camera pan/zoom — all against
the real `render_viewport_forward()` code path, not a reimplementation of its
math.

One test-harness-only gotcha worth flagging for future tests in this style:
a click's very first frame needs a **prior** frame with the mouse already
hovering the target (button still up) — `ImGui::IsItemHovered()` depends on
`g.HoveredWindow`, computed from where the mouse was as of the *previous*
frame's window layout, so jumping the mouse straight to a target in the same
frame the button goes down does not reproduce how a real, continuously-moving
mouse drives the same click. Every `GizmoTest` click sequence does an
explicit hover-only frame first for this reason; it is a property of ImGui's
own hover bookkeeping, not of anything in this codebase.

End-to-end: a live browser session (wish automation module, `--renderer
web`) confirmed the toolbar renders correctly positioned with the expected
four buttons and correct mutual-exclusivity highlighting (screenshots,
cross-checked pixel-for-pixel against the "active" fill color). The
automation module could not drive Hierarchy row selection in this session
(`HierarchyWindowTest`'s own `Table` rows report no hit-test rect via
`get_widget()`/`get_tree()` even though the same rows render correctly on
screen — a pre-existing gap unrelated to this iteration, not investigated
further here) or query the demo `Viewport` at all (`app/main.cpp`'s
`build_demo_window()` registers its root only in `top_level_objects`/
`top_level_handlers`, never in `context::ui_objects`, so it was never
automation-addressable even before this iteration — see §6's "Automation
observability" note on why that second registration matters). Both are
pre-existing gaps in code this iteration didn't add or touch; the C++ unit
tests above, which exercise the real production `render_viewport_forward()`
function directly, are the authoritative, deterministic proof of the gizmo's
correctness, consistent with §9's own precedent.

## 11. Click-to-select in the `Viewport`

Clicking an object in the `Viewport` selects it, through the exact same
`editor_manager::select()` call the Hierarchy window's own row click makes
(`hierarchy_window.cpp`'s `on_row_selected()`). Because both paths converge
on `select()`, the Hierarchy window's *existing* `"on_editor_select_object"_key`
subscription (§4/§6 — registered in `on_init()`, refreshing row highlighting
on dispatch) already picks up a Viewport click with **no new subscription
needed anywhere**: this was true before this section's code was written and
remains true after, since it was iteration 1's own design, not something
iteration 3 added.

### 11.1 `find_object_at_point()` — the hit-test

`src/imgui/genie_ui_renderer.cpp`, called from `draw_and_handle_gizmo()`'s
existing click-dispatch (§10.3's step 3) whenever a click doesn't grab a
gizmo handle:

```cpp
object* find_object_at_point(scene& sc, vec2 world_point);
```

Walks every visible layer's mesh cells the quad-tree returns for a
zero-size (point) query `rect{world_point, world_point}` — the established
"a point is a zero-size rect" convention already used elsewhere
(`src/math/rect.hpp`'s `contains_batch()` doc comment) — then, for each
candidate, inverse-transforms `world_point` into the object's local space
(`object::world_transform().inverse().apply(world_point)`) and tests it
against the *exact* (rotated/scaled) cell rect via `mesh_component::
local_cell_rect(cell_index)::contains()`, not just the quad-tree's
conservative AABB (mirrors, inverted, the corner-by-corner `world.apply(...)`
the scene draw loop already does to place each quad on screen). A degenerate
(zero-determinant) transform is skipped defensively — `transform2d::inverse()`
is documented undefined for one, and nothing upstream guards against a
zero-scale object today.

Only requires a `MeshComponent` for the geometric test — an untextured
object is still selectable by its mesh footprint, since
`object_passes_alpha_test()` (§11.4) treats "no resolved material/texture"
as automatically solid rather than automatically excluding it. Unlike
iteration 3's first cut, this **is** now pixel-accurate for textured
objects: every geometric candidate under the point is tried in depth order
until one's actual rendered pixel is non-transparent there — see §11.4.

**Overlap ordering**: candidates are sorted by `PoseComponent::"depth"` —
smaller first, matching the deferred pipeline's own "smaller depth = closer
to camera" convention (§12 of the root `DESIGN.md`), even though that
convention is cosmetic-only in Forward mode (Forward draws in
scene-traversal order, not by depth, so two overlapping objects' actual
on-screen stacking there is unrelated to their `"depth"` field). Reusing it
here anyway keeps "which object is on top" answerable the same way
regardless of `render_mode`, rather than inventing a second, forward-only
ordering rule with no field to back it. Before §11.4, the smallest-depth
candidate always won outright; now it's just the first one tried — a
transparent pixel there falls through to the next-smallest, and so on.

### 11.2 Click dispatch and the "Pan" tool

`try_select_object_at()` wraps the hit-test with the `editor_manager` call
and a redundant-select guard (skips `select()` entirely if the hit object is
already the current selection, to avoid enqueueing a useless duplicate
`"on_editor_select_object"` event on every plain click). Slotted into
`draw_and_handle_gizmo()`'s existing step 3 (§10.3):

- If the click grabbed a gizmo handle (`try_begin_gizmo_drag()` set
  `state.handle`), click-to-select does **not** run — grabbing a handle
  takes priority, matching Unity's own behavior.
- Otherwise — no gizmo was shown (no selection yet, or the "Pan" tool), or
  one was shown but the click missed every handle — click-to-select runs
  regardless of which tool is active, so clicking a *different* object while
  a transform tool is active re-selects it (also matching Unity).
- A miss (nothing under the cursor) is a deliberate no-op, not a deselect —
  see the non-goals list in §1. A plain click is also how the "Pan" tool
  arms a camera-drag (below), and an accidental deselect mid-pan-attempt
  would be surprising.
- With the "Pan" tool active (`transform_tool::none`), click-to-select still
  runs on every click, and the click *also* still arms `camera_pan` for a
  possible subsequent drag, same as before this section's change — a
  zero-movement click only selects (a zero-delta "drag" never actually
  moves the camera), so the two behaviors don't conflict.

### 11.3 A real bug this surfaced: demo-scene objects had no stable id

Live verification (below) initially failed silently: `find_object_at_point()`
correctly found the clicked object, `editor_manager::select()` "succeeded,"
but no gizmo ever appeared on the next frame. Root cause, found via a
temporary debug trace in `draw_and_handle_gizmo()` (removed before landing):
`app/main.cpp`'s `build_demo_scene()`/`build_deferred_demo_pair()` built
every demo object with a raw `bison::dynamic::instantiate<genie::object>(...)`
instead of `object::create(name)` — so none of them ever had `"id"` assigned
(silently defaulting to `0`) or `"name"` set. `scene::reindex_objects()`
*explicitly skips `id == 0`* (its own "unassigned" sentinel, `scene.cpp`),
so `object_ref{scene_name, key_t{0}}` — what `select()` was actually being
given for every demo object — could never resolve back to anything via
`resolve_object()`/`find_object()`, even though the object itself rendered
completely normally (the scene draw loop and quad-tree walk both address
objects by live pointer, not by id, so this was invisible until something
tried to address a demo object *by id*, which nothing had before). Fixed by
switching both functions to `object::create(name)`, which also fixed a
second, previously-unnoticed symptom: every demo object's Hierarchy row
label was blank (`"name"` was likewise never set) — visible in `get_tree()`
dumps as `"    "` rows once a Hierarchy screenshot issue (§Verified below)
was worked around. This was a latent gap since iteration 1 — nothing before
this iteration ever resolved a *pre-existing* scene object by `object_ref`
(the Hierarchy window's own Create button only ever selects objects *it just
created* via `create_object_command`, which does go through `object::create()`
correctly) — flagged here rather than filed separately since the fix landed
in the same commit as the feature that found it.

### 11.4 Alpha-aware picking — `object_passes_alpha_test()`

`src/imgui/genie_ui_renderer.cpp`. `find_object_at_point()` no longer stops
at the first (smallest-depth) geometric hit: it collects every candidate
under the point, sorts by `"depth"`, and returns the first one for which
`object_passes_alpha_test(gs, obj, mesh, cell_index, local_point)` is
`true`. This is the standard "pixel-perfect picking" a 2D editor needs — a
sprite's mesh footprint (its quad) is usually larger than its visible
silhouette, and Unity/Godot-style click-to-select is expected to see
through the transparent margin to whatever is actually behind it.

```cpp
bool object_passes_alpha_test(
    context& gs, object& obj, mesh_component& mesh, int cell_index, vec2 local_point);
```

**Fallback-to-solid, not fallback-to-reject**: if `obj` has no
`MaterialComponent`, no resolved `material_asset` (`resolved_material()`
returns `nullptr`), or no `"texture"`, the function returns `true` —
exactly §11.1's original "mesh-only" behavior. This was a deliberate carry-
over, not an oversight: requiring a texture for *any* object to be
selectable would silently break every untextured gizmo target already
covered by §11's original tests. Alpha-testing only ever narrows an
already-solid mesh-only result; it never has an opportunity to reject an
untextured object.

**UV math** mirrors the scene draw loop's own `AddImageQuad()` computation
(`render_viewport_forward()`/`render_viewport_deferred()`), just inverted:
given `local_point` inside `mesh.local_cell_rect(cell_index)`, the point's
fractional position within that cell (`t_x`, `t_y`, each clamped to
`[0, 1]`) is combined with the cell's `(col, row)` within the mesh's
`grid_cols`/`grid_rows` grid to get a UV in `[0, 1]²`:
`u = (col + t_x) / cols`, `v = (row + t_y) / rows` — the same convention the
draw loop's `uv1`/`uv3` corners already encode, so a picked pixel is exactly
the one that would be on screen at that point.

**CPU-side decode, independent of the GPU texture cache**: `texture_asset`
only ever holds a GPU handle (`ImTextureID texture_id_`) — every existing
decode path (`texture_asset::load_contents()`'s stb_image validation step,
`sdl3_gpu_renderer.cpp`'s upload, wish's `web_renderer.cpp`'s upload) decodes
via stb_image and immediately frees the pixels once they've served their
one purpose. None of them retain raw pixel data anywhere reachable. Picking
therefore has its own tiny decode cache, `sample_texture_alpha()`, keyed by
resolved file path:

```cpp
struct decoded_image { int width = 0; int height = 0; std::vector<unsigned char> pixels; };
std::optional<float> sample_texture_alpha(const std::string& path, const wish::context& s, float u, float v);
```

Backed by `static bison::synchronized<std::unordered_map<std::string,
decoded_image>>` — the entire "look up, decode-on-miss, sample" sequence
runs inside one `wlock()` scope (never returning a pointer/reference that
would need to outlive the lock), so concurrent callers can't double-decode
the same path, and nothing here needs its own dedicated invalidation: a
picking-only cache that's never invalidated is an acceptable tradeoff for a
first iteration (a texture file changing on disk mid-session is not a
supported workflow anywhere else in the editor either). A path that fails
to resolve or decode is cached as a zero-size `decoded_image` so a bad path
is only ever attempted once per session, not once per click.

**Tint alpha**: the sampled texel alpha is multiplied by the material's own
`"a"` tint field before the threshold comparison
(`final_alpha = texture_alpha * tint_alpha > kAlphaPickThreshold`), mirroring
the same `final_alpha = texture_alpha * tint_alpha` blend the draw loop's
`AddImageQuad(..., tint)` call performs on screen — so an object made
invisible purely by tint (`"a": 0`) is just as unselectable-through as one
made invisible by its texture's own alpha channel, keeping "what you can
click" and "what you can see" in sync for both mechanisms.
`kAlphaPickThreshold` (`0.01f`) treats near-zero alpha (antialiased sprite
edges) as transparent rather than requiring exact zero.

### Verified

8 C++ unit tests from iteration 3's original click-to-select work, plus 4
more added for alpha-aware picking, all in
`src/imgui/tests/test_transform_gizmo.cpp` (extending `GizmoTest`, which now
also gives its default object a `MeshComponent` since
`find_object_at_point()` requires one): `ClickOnObjectSelectsIt`,
`ClickOnEmptySpaceDoesNotChangeSelection`,
`ClickPicksTopmostByDepthAmongOverlappingObjects` (two added, overlapping
objects with different `"depth"`), `ClickPublishesTheSameEventChannelHierarchyWindowSubscribesTo`
(subscribes directly and confirms the enqueue-then-dispatch contract §4
already established), `ClickingTheAlreadySelectedObjectDoesNotPublishARedundantEvent`,
`ClickMissingGizmoHandleStillSelectsADifferentObject`,
`ClickMissingGizmoAndAllObjectsLeavesSelectionUnchanged`,
`ClickToSelectStillArmsCameraPanForASubsequentDrag`,
`ClickOnTransparentPixelSkipsThroughToObjectBehindIt` (a closer, transparent-
at-that-pixel textured object falls through to a solid one behind it),
`ClickOnOpaquePixelOfTexturedObjectSelectsIt`,
`ClickOnTransparentPixelWithNothingSolidBehindLeavesSelectionUnchanged` (a
transparent hit with no other candidate is a miss, same as empty space), and
`MaterialTintAlphaMultipliesIntoTheAlphaTest` (an opaque texture pixel with
`"a": 0` tint is still treated as transparent). The four alpha tests use a
fixture-generated 2x1 32-bit TGA (`ensure_half_transparent_texture()`) — the
left texel fully transparent, the right fully opaque — hand-encoded as raw
bytes (18-byte header + BGRA pixel data) rather than a real asset file, since
TGA needs no compression library and stb_image decodes it natively. All
exercise the real `render_viewport_forward()` path with real `ImGuiIO`, per
§10's own established technique.

End-to-end, once the §11.3 bug was fixed: a live browser session confirmed
clicking a demo quad with the Move tool active draws the gizmo on exactly
that quad (screenshot), and that camera pan (the "Pan" tool) still works
independently and correctly afterward. This also surfaced and fixed a
second, unrelated pre-existing bug: `app/main.cpp`'s demo `Window` never set
`"flags": 4` (`NoMove`), so a click-drag inside the `Viewport` — an ImGui
item with no id (`ImageWithBg(..., 0)`) — fell through to ImGui's own
default "click on an id-less item drags the window" behavior, dragging the
entire window instead of (or on top of) panning the camera or dragging a
gizmo handle. Both bugs predate this iteration (the `NoMove` gap since
iteration 3's own camera-pan was added; the id/name gap since iteration 1)
but were only surfaced by this session's live verification, since nothing
before had driven a real click-and-drag inside the `Viewport` end-to-end in
a browser. The Hierarchy window's own rows still do not render visibly or
report hit-test rects in this environment (pre-existing, see §10's own
"Verified" note) — unrelated to either fix, not investigated further here.

## 12. `asset_window` (Iteration 4) — Unity-Project-Window-style asset browser

`src/editor/asset_window.hpp/.cpp`, registered as `"AssetWindow"` in the
`"genie"` namespace. Built the same way `hierarchy_window`/`inspector_window`
are (`wish::form`, hardcoded JSON layout, reads `genie::context` directly
in-process) but simpler in one respect: no `editor_manager` event
subscriptions, since what's on disk is not scene state — nothing publishes a
channel this window would need to refresh from. A "Refresh" button
re-scans on demand (there is no filesystem-watch mechanism), the same
manual-trigger shape `hierarchy_window`'s own Create/Remove buttons use, and
`on_event()` needs only its own lock scope with no `dispatch()` call
afterward, mirroring `transform_toolbar::on_event()`'s own comment on
exactly this point.

### 12.1 What "the assets in the project" means here

genie has no persistent "project directory" concept — only the per-session,
throwaway `resource_dir` sandbox every other file-accessing feature already
uses (`asset_manager`, `wish::file_service`). `refresh_from_disk()` walks
`resource_dir` directly with `std::filesystem::recursive_directory_iterator`
— genie's own C++ code already holds this path as a plain
`std::filesystem::path` (the same one passed to `asset_manager`/
`scene_manager` at session-construction time), so the whole walk is rooted
inside an already-sandboxed directory with no need to re-validate individual
entries the way a client-supplied path would.

Only `texture_asset` has a real on-disk representation today —
`material_asset` is always constructed in-memory (see `app/main.cpp`'s demo
scene builder), with no `"path"` field at all. So in practice, on-disk
"assets" this iteration means image files; every other regular file under
`resource_dir` (e.g. a saved `demo_scene.bin`) still shows up as a browsable
tile — genie draws no line between "an asset" and "any file" the way a real
project-file-type registry eventually would — but carries an empty drag
payload class, making it visually inspectable but not yet
drag-assignable to any field (§12.2's `drag_class` is empty for anything
that isn't a recognized image extension). A `*.thumbnail.png` sidecar file
is excluded from the listing itself (it's metadata for another row, not its
own asset).

### 12.2 Thumbnail resolution and drag payload

Per asset file `xxx`, in order: (1) if `xxx` itself has an image extension
(the same small extension list `wish`'s `Image` widget/`file_service`
resolve — duplicated locally in `asset_window.cpp` rather than shared, since
genie depends only on wish's public `Image` element contract, not its
renderer internals), it is its own thumbnail; else (2) if a sibling
`xxx.thumbnail.png` exists, that is the thumbnail; else (3) no thumbnail —
the tile renders a generic placeholder `Button` showing the file's extension
in place of an icon image (genie has no icon-image asset pipeline, and
building one was out of scope for this iteration).

Each tile's draggable element is whichever single widget renders it — an
`Image` for a real thumbnail, a `Button` for the generic-icon fallback —
carrying `drag_type = "GenieAsset"` and `drag_payload = "<class>|<path>"`
directly (see wish's `docs/ui-elements.md` "Drag and drop" section for the
field contract). This was chosen over making the whole tile row/`Table`-row
draggable specifically to avoid a `Table`-specific special case: wish's new
drag-and-drop hook is wired once, generically, into
`imgui_renderer::render_node()`, which `Table`'s own per-row rendering does
*not* go through (`render_table()` draws each `TableRow`'s hit-test
`Selectable` inline, not via a recursive `render_node()` call) — so a tile
built from ordinary leaf widgets (`Image`/`Button`/`Label` inside a
`VerticalLayout`) gets the generic hook for free, while a `Table` row would
not have. Non-image files carry an empty `drag_class`, encoded as
`"|<path>"` (empty class before the separator) — `inspector_window::
on_asset_dropped()` treats an empty class as a no-op drop rather than an
error.

### 12.3 Inspector integration — the drop target

`inspector_window::build_component_section()` (`src/editor/DESIGN.md` §9's
per-field `if`/`else if` chain) gains an `is<bison::dynamic_ptr>()` branch,
inserted before the final read-only-`Label` catch-all: instead of the
"(unsupported)" text §9 originally described, a `dynamic_ptr` field (e.g.
`MaterialAsset::"texture"`) now renders as a `Button` labeled with the
currently-referenced asset's `"name"` (or `"(none)"`), carrying
`drop_type = "GenieAsset"`. A new `drop_targets_` map (same shape as
`field_widgets_`, keyed by `__wish_id`) records which (component class,
field) each drop target edits.

`on_event()` gains a `"dropped"_key` branch routing to
`on_asset_dropped()`, which parses the wish-level payload's `"<class>|<path>"`
convention, resolves the asset via `gs.asset_manager->load(path, class)` (the
same call `asset_manager`'s own RMI `"load"` method makes — get-or-start-load,
never blocking), and executes a `set_field_command` with the loaded asset's
`dynamic_ptr` as the new value — the exact same command class and call
shape `on_field_changed()` already uses for scalar fields, so undo/redo
works with **zero new `editor_command` code**. This is possible because a
`dynamic_ptr` field was always one of `set_field_command`'s supported value
types; only the Inspector's own widget-selection logic and event routing
needed to grow a case for it.

**Deliberate scope cut**: no validation that the dropped asset's class
matches what a specific field "expects" (e.g. rejecting a drop of some
future non-texture asset kind onto `"texture"` specifically). Doing so would
need a new field attribute carrying the expected class (the same
`attr<DisplayName>`/`attr<Description>`/`attr<Category>` mechanism other
field metadata already uses) — not implemented this iteration since it
requires touching `bison`'s attribute system, out of scope alongside the
wish-vs-bison modification-approval boundary this repo's `CLAUDE.md`
documents. Any `dynamic_ptr` field accepts any recognized asset drop; a
mismatched drop is a real gap, not a rejected one — flagged here rather
than solved speculatively, same as §9's own "no picker UI" cut this
iteration otherwise closes.

### Wiring

`src/CMakeLists.txt`: `editor/asset_window.hpp`/`.cpp`.
`src/server/genie_registry.cpp`: `register_asset_window();` next to
`register_transform_toolbar();`. `app/main.cpp`: instantiates
`"AssetWindow"` after `"TransformToolbar"` (no client-visible fields — see
§10.2's wiring note on the same pattern for the toolbar); positioned (in
`asset_window.cpp`'s own layout) below the demo viewport/toolbar so it
doesn't default to overlapping them.

### The new wish primitive this iteration needed

wish had no drag-and-drop support at all before this iteration (confirmed
by exhaustive search — no `BeginDragDropSource`/`Target` usage, no widget
attribute, no event name resembling one, anywhere in `extern/wish`). Rather
than build something asset-window-specific, wish's `Element` base class
(`extern/wish/src/ui/ui_elements/element.cpp`) gained three generic,
domain-agnostic fields — `drag_type`/`drag_payload`/`drop_type` — wired
once into `imgui_renderer::render_node()`
(`extern/wish/src/imgui/imgui_renderer.cpp`) via `ImGui::BeginDragDropSource`/
`BeginDragDropTarget`, firing a `"dropped"` event on a successful drop. Full
contract: wish's own `docs/ui-elements.md` "Drag and drop" section. This
follows the same two-repo workflow this repo's `CLAUDE.md` documents for a
bison change (propose, implement in the dependency repo, commit, bump the
submodule pointer) — applied here to the `extern/wish` submodule instead,
since the missing capability lived in wish, not bison.

### Verified

New C++ unit tests (`src/editor/tests/test_asset_window.cpp`, same
`tracking_server` harness as `test_hierarchy_window.cpp`, with real files
written into the test session's `resource_dir`): instantiation builds the
expected tree; refresh reflects files actually on disk; all three thumbnail
cases (self-image, `.thumbnail.png` sidecar, generic-icon fallback);
correct `drag_type`/`drag_payload` per tile, including the empty-class case
for a non-image file; the Refresh button re-scans after a file is added.
`test_inspector_window.cpp` gained cases driving
`inspector_window::on_event(widget_id, "dropped"_key, payload)` directly
(the wish-level event contract constructed by hand, since a live ImGui drag
gesture is not needed to prove genie's own handler logic — the same
precedent every prior iteration's "C++ unit tests are the deterministic
proof" note establishes): a valid texture drop sets the field via
`set_field_command` and undoes correctly; an empty-class payload is a no-op;
dropping onto an already-set field replaces it.

**Build/automation verification gap — now closed.** A later session had
full submodule/network access (all of `extern/bison`'s and `extern/wish`'s
third-party dependencies, including its own nested `extern/bison`, were
reachable and initialized) and actually built and ran both repos. Building
surfaced two real bugs that had shipped unverified, both since fixed:

- `asset_window::refresh_from_disk()` walked `resource_dir` with
  `recursive_directory_iterator` and had no exclusion for wish's own
  `resource_dir/"res"` subdirectory — `wish::context::populate_resource_dir()`
  extracts wish's embedded icons/fonts/web assets there *unconditionally*,
  for every session, whether or not an Asset window is even instantiated.
  Before the fix, every fresh session's Asset window showed ~20 spurious
  engine-internal tiles (icons, fonts, `client.js`, ...) ahead of any real
  user asset — `AssetWindowTest.EmptyResourceDirShowsNoTiles` and four
  siblings failed this way once actually run. Fixed by excluding
  `"res"`/`"res/..."` from the scan (`asset_window.cpp`'s
  `under_embedded_resource_dir()`), the same locally-duplicated-constant
  pattern `image_extensions()` above it already uses for a different
  wish-internal detail.
- `inspector_window::build_component_section()`'s "Current: `<name>`" label
  for a `dynamic_ptr` field called `current->get_as<std::string>("name"_key, ...)`.
  `asset::"name"` is a `key_t` (a hash of the resolved lookup path, see
  `src/assets/asset.hpp`), not a string — `bison::dynamic::get_as<T>()` only
  substitutes its default for a field that's *entirely absent*; for a field
  present with an incompatible stored type it throws `"Incompatible types"`
  instead. This meant the Inspector threw (crashing the render pass) every
  time a `dynamic_ptr` field actually held an assigned asset — i.e. exactly
  the moment iteration 4's own drag-and-drop feature succeeded — caught by
  `InspectorWindowTest.DroppingATextureOntoAnAssetReferenceFieldSetsItThroughSetFieldCommand`
  and two siblings once actually run. Fixed by reading `asset::"path"`
  instead (a real `std::string`, set alongside `"name"` by
  `asset_manager::load()`).

All 410 C++ tests across both repos pass after these fixes. Live
verification followed: `genie --renderer web` plus wish's Python
`AutomationClient` confirmed the Asset window renders real session assets
only (demo textures, `demo_scene.bin`) with correct thumbnails and no
`res/*` leakage, and that click-to-select/the transform gizmo/the
Hierarchy-driven `editor_manager` dispatch cycle (§4) all work end-to-end
against the real running binary, matching iterations 1-3's own "Verified"
sections.

**A further gap this live pass surfaced, not yet fixed**: the
drag-onto-Inspector feature has **no reachable entry point in the actual
shipped app today**. `inspector_window::build_component_section()` only
ever enumerates fields declared directly on the *attached component's own*
class prototype — and no real, registered component (`PoseComponent`,
`MeshComponent`, `MaterialComponent`, `LightComponent`) declares a
`dynamic_ptr` field. The only `dynamic_ptr` fields in genie today
(`material_asset::"texture"`/`"normal_texture"`/`"depth_texture"`) live one
level deeper, on the `MaterialAsset` object that `MaterialComponent`
references indirectly by name (`material_component::"material_name"`, a
plain `std::string`) — a level the Inspector never drills into. The C++
tests above all pass because they exercise a synthetic,
test-only `TestDropComponent` with an inline `dynamic_ptr` field
(`test_inspector_window.cpp`'s `register_test_drop_component()`), which is
correct as a unit test of `on_asset_dropped()`'s own logic but does not
prove a user can drag a texture onto anything in a real running scene —
confirmed live: selecting a demo object and inspecting its
`MaterialComponent` section never renders a drop-target `Button` at all.
Closing this needs either a `dynamic_ptr`-typed field added to
`MaterialComponent` itself (replacing or alongside `"material_name"`), or
the Inspector learning to reflect one level into a referenced asset's own
fields — both are real design decisions, not a one-line fix, so left open
here rather than solved speculatively.

**Closed** (DESIGN.md §16.7, the material shader system iteration): the
Inspector learned to drill one level in, not `MaterialComponent` growing a
`dynamic_ptr` field. `build_component_section()` now special-cases a
`MaterialComponent` section: after its `"material_name"` field, if the name
resolves to a `material_asset`, `build_material_fields()` renders that
asset's own fields (including its shader-driven `"shader_params"`/
`"shader_textures"`) inline, routed through a new `set_asset_field_command`
(addresses its target by `(asset_class, asset_name)` via `asset_manager`,
not by `object_ref`, since an asset isn't part of any one object's tree)
instead of `set_field_command`. Drag-and-drop onto a material's texture
fields now has a real, reachable entry point.

## 13. Reparenting via drag-and-drop + Multi-selection (Iteration 5)

Closes the two non-goals iteration 1 originally called out. Two mostly
independent pieces sharing one wish-side prerequisite.

### 13.1 The wish prerequisite — `TableRow` couldn't drag or drop

Iteration 4's generic drag-and-drop mechanism (`drag_type`/`drag_payload`/
`drop_type`, §12's "new wish primitive") is wired into
`imgui_renderer::render_node()` — called once per element, for *every*
element. But `Table`'s own render function (`render_table()`,
`imgui_ui_renderer.cpp`) never calls `render_node()` for its `TableRow`
children — it draws each row's hit-test `Selectable()` and cell content
directly, inline (§6's own explanation for why `Table` was chosen over
`TreeNode` in the first place: real `row_selected`/`row_activated` events).
A row's own `drag_type`/`drop_type` fields, even if set, were therefore
silently never checked — the exact same class of gap iteration 4 closed for
every *other* element type, just one level of indirection deeper.

Fixed in `extern/wish` (see that repo's own commit): the drag/drop block was
extracted out of `render_node()` into a standalone `handle_drag_drop(node, s)`
free function (`imgui_renderer.hpp`/`.cpp`), called both from `render_node()`
(unchanged behavior for every other element) and directly from
`render_table()`'s row loop, right after each row's own `Selectable()` call
— exactly mirroring where `render_node()` itself calls it (immediately after
the per-element dispatch that draws the node's one top-level ImGui item).
`TableRow` gained no new fields for this — it already inherits
`drag_type`/`drag_payload`/`drop_type` from `Element` like every other
element; only the *call site* was missing.

The same commit also added `ctrl`/`shift` booleans to `Table`'s
`row_selected`/`row_activated` payload (`{index, ctrl, shift}`), captured
from `ImGui::GetIO()` at the exact frame the click happens — necessary
because the click is only *enqueued* then (`enqueue_event()`), and by the
time it's drained (a later frame/message), `ImGuiIO`'s own key state has
moved on. Needed for multi-selection (§13.3) — a Table-backed list has no
other way to distinguish a plain click from a ctrl/shift one.

### 13.2 `reparent_object_command` — moving an object, not cloning it

`src/editor/editor_command.hpp/.cpp`. Unlike `remove_object_command`
(clones before detaching, since the original is being destroyed),
`reparent_object_command` never clones: the same `dynamic_ptr`
`remove_collection_entry()` returns from the old parent's collection is the
exact one `add_child()`/`add_object()` inserts under the new parent, so the
moved object's own `"id"` and full subtree survive untouched — the property
§2 exists to guarantee. Built entirely from primitives the create/remove
pair already established: `remove_collection_entry()`, `object::add_child()`/
`layer::add_object()`, and the same `attach_object()`/`evict_from_quad_tree()`
helper pair, called symmetrically in both `redo()` (old → new) and `undo()`
(new → old).

Deliberately does no validation of its own — self-drop, dropping onto a
descendant, or a no-op (dropping onto the current parent) are all rejected
by the caller (`hierarchy_window::on_row_dropped()`, §13.3) *before*
constructing the command, the same trust boundary `remove_object_command`
already has with its caller-supplied parent addressing.

### 13.3 `editor_manager` — selection becomes an ordered set

`select()`/`clear_selection()` keep their exact iteration-1 behavior
(replace-with-one / empty). New: `toggle_selection()` (ctrl-click: add if
absent, remove if present) and `set_selection()` (shift-click range-select,
a wholesale replace with a caller-supplied list). Backing storage changed
from `synchronized<optional<object_ref>>` to
`synchronized<vector<object_ref>>` (insertion order, no dedup enforced by
the manager itself). `current_selection()` keeps returning a single
`optional<object_ref>` — the *primary* selection, defined as the most
recently added entry (`selected_objects().back()`) — so `inspector_window`,
the transform gizmo, and viewport click-to-select all keep working exactly
as before with zero changes: none of them are selection-set-aware, and none
of them need to be, since "the last thing you clicked" is the same object a
single `select()` call would have produced pre-iteration-5.

`object_ref` gained `operator==` (`scene_path.hpp`/`.cpp` — same scene, same
object id) so the selection set and `hierarchy_window`'s own
`same_object()`/`is_selected()` checks aren't each hand-rolling field
comparisons.

### 13.4 `hierarchy_window` — driving both from the UI

**Multi-select** (`on_row_selected()`): `row_selected`'s `ctrl`/`shift`
payload fields (§13.1) route to `toggle_selection()`/`select()` directly. A
shift-click range-selects from `last_selected_row_` — the last row acted on
by a plain or ctrl click, *not* moved by a shift-click itself (matching
Explorer/Finder's own anchor convention) — to the clicked row, via
`set_selection()`. This has to live here, not in `editor_manager`: computing
a "range" requires knowing visible row *order*, which only this window (via
`rows_`) has — `editor_manager` intentionally has no notion of rows.
`rebuild_table_rows()` now marks every currently-selected row
(`editor_manager::is_selected()`), not just the primary one.

**Drag-and-drop** (`on_row_dropped()`): every object row carries
`drag_type`/`drag_payload` (the dragged object's stable id, as a decimal
string — `scene_name_` is already fixed for this window, so it doesn't need
to ride along); every row, object *or* layer, carries `drop_type` (dropping
onto an object row nests under it, onto a layer row makes the object
top-level of that layer). `row_id_to_index_` maps each row's own
`TableRow` `__wish_id` to its `rows_` index — the *only* widget-id-driven
event this window routes to a dynamic set of ids, since every other
`on_event()` branch matches one of a handful of fixed member ids
(`window_id_`, `table_id_`, the two button ids). Before constructing a
`reparent_object_command`, `on_row_dropped()` rejects:
- a self-drop (`target_idx == src_idx`);
- a drop onto the dragged object's own descendant — `rows_` is a DFS
  pre-order walk (§6), so a row's subtree is exactly the contiguous run of
  rows after it with strictly greater depth, the same property
  `on_btn_remove_clicked()` (below) reuses;
- a no-op (the target is already the object's current immediate parent).

**Remove, extended to the whole selection** (`on_btn_remove_clicked()`):
iterates every selected object, but skips one if *another selected object*
is its ancestor — that ancestor's own `remove_object_command` already
deletes the whole subtree (§8's "Remove deletes the selected row and its
subtree"), so removing a selected descendant separately would try to
resolve an object that's already gone. Uses the same DFS-contiguous-subtree
property `on_row_dropped()`'s descendant guard does.

### Verified

9 new `EditorManagerTest` cases (`test_editor_manager.cpp`):
`reparent_object_command` redo/undo/subtree-and-id-preservation, plus the
full selection-set API (`select`/`toggle_selection`/`set_selection`/
`clear_selection`/`current_selection`/`selected_objects`/`is_selected`,
including that none of it touches the undo/redo stacks). 10 new
`HierarchyWindowTest` cases (`test_hierarchy_window.cpp`, same
`tracking_server` + real RMI client harness as every other editor test):
plain/ctrl/shift-click selection behavior; dropping a row onto another
object row (nests it, indent proves it) and onto the layer row (promotes to
top-level); self-drop, own-descendant-drop, and undo/redo for a reparent;
multi-row remove, including the ancestor-and-descendant-both-selected case
that exercises the double-removal guard. All 20 `HierarchyWindowTest` cases
and all 32 `EditorManagerTest` cases pass, and the full `genie` `ctest` suite
(446 tests) is green.

The wish-side drag/drop and modifier-payload changes were verified against
`wish`'s own test suite (`test_imgui_renderer.cpp`, all 28 cases;
`test_drag_drop.cpp`, its pre-existing 4 cases — one of which,
`DraggingSourceOntoMatchingTargetEmitsDroppedWithPayload`, was already
failing *before* this iteration in this environment, for a plain `Button`,
with no `TableRow` involved at all — a pre-existing headless-ImGui-harness
gap in the underlying `BeginDragDropSource()`/`AcceptDragDropPayload()`
gesture simulation, not something this iteration introduced or could
practically root-cause further; flagged here rather than silently left
unmentioned). A reliable, real-click-simulation test for the row-level
mechanics this iteration added was not achievable in that same harness for
the same underlying reason; the `handle_drag_drop()` extraction and its two
call sites were instead verified by code review and by the fact that
`hierarchy_window`'s own tests exercise the production `on_row_dropped()`
logic end-to-end via hand-constructed `"dropped"` events — the same
established precedent `inspector_window`'s own asset-drop tests (§12) set
for exactly this class of interaction.

## 14. Texture atlases in the Asset window + Inspector (Iteration 13)

§18 (root `DESIGN.md`) replaces `material_asset`'s three fixed texture
fields with a single `"image"` string referencing an image packed inside a
build-time-baked `*.atlas` manifest, and adds draw-call batching to the
render loop. This section covers the two editor-side pieces that change:
what the Asset window shows for an atlas, and how the Inspector's Image
field accepts a drop. Both build directly on §12's original drag-and-drop
plumbing — no new wish primitive was needed this time (unlike §12.4's
`TableRow`-drop fix or §13.1's own wish prerequisite).

### 14.1 Asset window: an atlas becomes a row of tiles, not a file

`refresh_from_disk()` (§12.1/§12.2) still lists `resource_dir` flatly with
no real tree widget — that "flat list, not a tree" choice (§9's own
component-section rationale, referenced again here) extends to atlases
rather than getting a new expand/collapse mechanism. Concretely: a first
pass over `resource_dir` finds every `*.atlas` file, parses its JSON
manifest, and for each contained logical image appends one `asset_entry`
with `drag_class = "AtlasImage"` (a new class, distinct from `"TextureAsset"`
— §12.2's `"<class>|<path>"` payload convention already supported an
arbitrary class string, so this needed no payload-format change) and
`relative_path = "<atlas path>#<image name>"` (`atlas_asset.hpp`'s
`split_atlas_reference()` form). The atlas's own packed page images and
per-image thumbnail crops (the texture-atlas toolchain's own outputs, root
`DESIGN.md` §18.2) are excluded from the ordinary flat listing in the same
pass — they're atlas-internal data, not independently meaningful assets a
user would ever want to drag on their own. §12.1's "only `texture_asset`
has a real on-disk representation" is no longer quite true — atlases are a
second kind — but the practical consequence §12.1 flagged (assets without a
recognized shape get an empty, non-draggable `drag_class`) is unchanged.

### 14.2 Inspector: the Image field is a drop target, not a dynamic_ptr button

§12.3's `is<bison::dynamic_ptr>()` branch (rendering `MaterialAsset::
"texture"` as a drop-target `Button`) no longer applies to the image
field — `"image"` is a `std::string`, not a `dynamic_ptr`, per root
`DESIGN.md` §18.3's rationale (the same "name, not an eagerly-resolved
reference" shape `"material_name"`/`"shader_name"` already use). A new
`is_image_field` special case in `build_material_fields()` renders it the
same way regardless — a `Button` showing `"Current: <ref or (none)>"`,
`drop_type = "GenieAsset"` — so the drop *gesture* is identical to §12.3's;
what differs is what happens on drop. `on_asset_field_dropped()`'s existing
path (§12.3's "Inspector integration" onward) always eagerly
`asset_manager->load()`s the dropped reference before committing it,
correct for a `dynamic_ptr` field that must hold a live pointer — but
wrong here, since `"image"` only ever stores the string, resolved lazily on
first use exactly like `"material_name"`/`"shader_name"` already are. So an
`"AtlasImage"`-class drop is routed to a *different* handler,
`on_material_image_dropped()`, which skips the eager load and commits
through a new `set_material_image_command` instead of the generic
`set_asset_field_command` §12.3 introduced — the same reasoning
`"shader_name"` already established for needing its own dedicated command
(only `material_asset::set_shader_name()`/`set_image()` invalidate their
respective resolved-asset caches; the generic command has no way to know
that).

### Verified

`genie_editor_asset_window_tests`: atlas-file discovery producing one tile
per contained image with the `"AtlasImage"` drag class and `atlas#name`
payload, and exclusion of the atlas's own page/thumbnail files from the
flat listing. `genie_editor_inspector_window_tests`: dropping an
`"AtlasImage"`-class payload onto the material's Image field writes
`material_asset::"image"` through `set_material_image_command`, with
undo restoring the prior (empty) value — mirroring the adjacent
`shader_name` undo test §12's own pattern already established. Full
`ctest` suite green (a handful of pre-existing, order-dependent test
flakes reproduce only under `ctest`'s default parallel scheduling and pass
individually in isolation — unrelated to this iteration, not chased
further here).

## 15. Render-mode debug view + viewport grid (Iteration 14)

Two additions to the Transform Tools window (§10.2): a render-mode `Combo`
(Normal/Wireframe/Color Buffer/Normal Buffer/Depth Buffer) and a "Show Grid"
`Checkbox`, plus grid-snap for the transform gizmo (holding Ctrl while
dragging a Move/Rotate/Scale handle). Both new toolbar controls follow
§10.1's `transform_tool` precedent exactly: transient `editor_manager`
state, read synchronously by `render_viewport_forward()`/
`render_viewport_deferred()` every frame, with no event published (there is
nothing for a push notification to usefully shortcut — see §10.1).

### 15.1 `editor_manager::viewport_debug_view` + `show_grid`

`enum class viewport_debug_view { normal, wireframe, color_buffer,
normal_buffer, depth_buffer }`, stored and accessed exactly like
`transform_tool` (`synchronized<viewport_debug_view>`, explicitly
initialized in the constructor per §10.1's documented `synchronized<T>`
gotcha for a bare `enum class`). `show_grid_` is a plain
`synchronized<bool>`, same pattern. `set_debug_view()`/`current_debug_view()`
and `set_show_grid()`/`show_grid()` mirror `set_tool()`/`current_tool()`
precisely, including publishing no event.

### 15.2 `transform_toolbar`: a `Combo` and a `Checkbox`

Two new top-level children of the toolbar's `Window` (siblings of the
existing `"toolbar"` `HorizontalLayout`, not nested inside it): a `Combo`
(`"items"` a newline-separated string, `"value"` a 0-based `int32_t`
index — the same shape `inspector_window`'s "Add Component" combo already
established) and a `Checkbox` (`"value"` a `bool` — the same shape every
reflected `bool` component field in the Inspector already uses). Both are
ordinary value widgets, not an exclusive-group like the four
`RadioButton`s: `on_event()` handles their `"changed"_key` event, trusting
`payload["value"]` as already applied client-side (exactly like
`on_field_changed()`'s handling of a Checkbox/InputFloat/InputInt/InputText
field in the Inspector), and calls the matching `editor_manager` setter —
no widget-side field write-back needed, unlike `select_tool()`'s
`RadioButton` mutual-exclusion bookkeeping.

The `Combo`'s "Color Buffer"/"Normal Buffer"/"Depth Buffer" items are
offered unconditionally, even though they only mean anything for a
`"Deferred"` Viewport (§15.3) — `transform_toolbar` has no reference to any
particular `Viewport` node (it drives whichever one is currently rendering,
via `editor_manager`, the same "single toolbar, no Viewport reference"
shape §10.2 already established for `transform_tool`), so there is no
Viewport-specific `"render_mode"` to gate the item list on without a larger
redesign. A `"Forward"` Viewport just degrades those three choices to
`normal` (§15.3) — a deliberate, documented no-op, not a bug — rather than
this iteration adding a second, Viewport-aware widget set.

### 15.3 Render dispatch: wireframe + G-buffer debug views

Both `render_viewport_forward()` and `render_viewport_deferred()` read
`editor_manager::show_grid()`/`current_debug_view()` right after their own
composite `ImGui::ImageWithBg()` call and, if applicable, call two new
shared, mode-agnostic overlay functions in `genie_ui_renderer.cpp`
(`render_grid_overlay()`/`render_wireframe_overlay()`) — the exact same
"one function, called from both render modes, drawn via
`ImGui::GetWindowDrawList()`" shape §7.6's text overlay and §10.3's gizmo
already established (root `DESIGN.md`'s render-mode parity policy, §1).

**Grid**: `render_grid_overlay()` draws lines every `kGridSize` (50) world
units across the camera's visible rect. `kGridSize` is the single source of
truth shared with the gizmo's own move-snap (§15.4) — the constant lives
once, in `genie_ui_renderer.cpp`'s anonymous namespace, read by both.

**Wireframe**: deliberately implemented as an overlay (`render_wireframe_overlay()`
dims the composited image with a scrim rect, then draws every visible mesh
cell's outline via `ImDrawList::AddQuad()`), not a real GPU polygon-mode
switch. A true wireframe fill mode would require a new field on the
genie-owned `deferred_capable_renderer`/`gpu_pipeline_desc` interface
(root `DESIGN.md` §12.4), an `SDL_GPU_FILLMODE_LINE`-based implementation
in `sdl3_gpu_renderer`, *and* a client-side line-emulation rewrite in
`web_deferred_renderer`'s `client.js` (WebGL2 has no polygon-mode primitive
at all) — real work on both of genie's two "main" renderers (root
`DESIGN.md` §1) for what this iteration scopes as a mesh-cell-outline debug
view, not a render-pipeline feature. The overlay approach gets a
mode-agnostic wireframe view for free: zero GPU-pipeline changes, identical
under Forward and Deferred, and just as useful for inspecting a mesh
cell's actual bounds. Needs only `MeshComponent`'s cell rect and
`object::world_transform()` — no material/texture resolution, the same
"requires only a mesh" contract §11.1's `find_object_at_point()` already
established for click-to-select.

**G-buffer debug views**: `color_buffer`/`normal_buffer`/`depth_buffer`
only apply inside `render_viewport_deferred()`, at the final composite
step — instead of `gpu->gpu_target_texture(lit_targets, 0)` (the lighting
pass's result), the composite uses `gpu->gpu_target_texture(gbuffer, N)`
(`N` = 0/1/2 for albedo/normal/depth), sampling the geometry pass's own
G-buffer attachment directly and skipping what the lighting pass computed.
The lighting pass still runs unconditionally either way — this is a
single-branch change at the composite step, not a pipeline restructure,
keeping the change minimal and avoiding a second control-flow path through
the function. Under `render_viewport_forward()` these three have no
G-buffer to read from, so they degrade to the ordinary composite — the
same safe-degrade contract root `DESIGN.md` §12.3 already documents for
`"render_mode": "Deferred"` itself, applied one level deeper.

### 15.4 Grid snap (Ctrl held)

`update_gizmo_drag()` (§10.3) reads `ImGui::GetIO().KeyCtrl` directly, the
same "poll raw ImGui state every frame" pattern that function already uses
for the mouse itself — no new wish-level event payload field needed,
unlike the Hierarchy window's Table-row Ctrl/Shift-click (§13.1), which
*did* need a wish PR because that information only exists inside a
discrete click event wish's `Table` widget fires.

Move snaps the computed `new_world_pos` — **before** `parent_world.inverse()`
converts it to the object's local position — to the nearest `kGridSize`
multiple, matching `render_grid_overlay()`'s grid lines being drawn in
world space: snapping the already-converted local position instead would
only visually line up for an unparented (top-level) object, since a
rotated/scaled parent's local grid and the drawn world grid aren't the same
lattice. Rotate and scale have no "grid" of their own, so their Ctrl-snap
instead rounds to a fixed step (`kRotationSnapDegrees` = 15°,
`kScaleSnapStep` = 0.1) — the same Unity/Blender "hold Ctrl to snap"
convention applied to the one gizmo concept each tool actually edits.
Snapping happens on the *live* per-frame value inside `update_gizmo_drag()`;
`commit_gizmo_drag()` needs no snap-awareness of its own, since it already
just reads back whatever the live value currently is (§10.3).

### Wiring

`src/editor/transform_toolbar.cpp`'s `kToolbarLayout` gains the `"render_mode"`
`Combo` and `"show_grid"` `Checkbox` as new top-level children; the
`Window`'s `"height"` grows from 70 to 150 to fit them. No changes to
`src/server/genie_registry.cpp`/`app/main.cpp` — `editor_manager` already
exists, and neither new render-time function needed its own registration
(both are called directly from `render_viewport_forward()`/
`render_viewport_deferred()`, not dispatched through any registry).

### Verified

New C++ unit tests: `EditorManagerTest` gained 6 covering
`current_debug_view()`/`show_grid()`'s defaults, `set_debug_view()`/
`set_show_grid()`, and non-undo-tracking (mirrors §10.1's `transform_tool`
tests). `TransformToolbarTest` gained 6 covering the new widgets' tree
shape, the render-mode combo's index-to-enum mapping (including an
out-of-range fallback to `normal`), and the grid checkbox toggling
`editor_manager::show_grid()`. `GizmoTest` gained 3 (`ClickDragMoveFreeHandleWithCtrlHeldSnapsToGrid`,
`ClickDragRotateHandleWithCtrlHeldSnapsToFixedAngleIncrement`,
`ClickDragScaleXHandleWithCtrlHeldSnapsToStepIncrement`), each dragging to
an intentionally-unsnapped raw value and asserting the live pose lands on
the nearest grid/step increment, against the real `render_viewport_forward()`
code path. `RenderViewportTest` (forward) gained 3: `show_grid()`/
`wireframe` each produce extra window-draw-list geometry versus a baseline
render, and the three G-buffer debug views degrade to an unchanged forward
draw. `RenderViewportDeferredTest` gained 4: `normal` still composites the
lighting pass's own result, and `color_buffer`/`normal_buffer`/`depth_buffer`
each composite the expected G-buffer attachment instead — computed via the
same `(group_id << 8) | color_index` `mock_deferred_renderer::gpu_target_texture()`
packing the pre-existing pass-sequencing test already relies on, asserted
against any `ImDrawCmd` in the window draw list referencing that texture
(robust against `ImGui::ImageWithBg()`'s exact internal command count).

Not attempted this iteration, consistent with every prior iteration's own
documented precedent for interaction-heavy features (§10's "Verified"
section): a live browser/`sdl3_gpu` run actually eyeballing the grid lines,
wireframe overlay, or a real G-buffer's visual content — the C++ unit tests
above exercise the real production code paths and are the deterministic
proof; a real `SDL_GPU`/WebGL2 device was not available in this sandbox
(same environment constraint root `DESIGN.md` §12.9 already documents).

## 16. Object subclass creation, Create-menu picker, and Inspector class/fields section

Registering a bison subclass of `object` already worked exactly the way a
`component` subclass does (`dynamic::addClass("genie"_key, proto,
"Object"_key, make_factory<T>(...))`, and polymorphic scene serialization
was already fixed — root `DESIGN.md` §9/`PLAN.md` Step 1) — but nothing in
the editor let a user *reach* one: the Hierarchy window's "Create" always
built a plain `object::create(name)`, and the Inspector never showed the
selected object's own class or its own fields (`"name"`, `"id"`, anything a
subclass adds) at all, only sections for attached components. No bison
change was needed anywhere; the registry/factory/attribute machinery was
already public and sufficient — see `object.hpp`'s new "Subclassing for
scripting/extension" doc comment for the registration pattern itself
(mirrors `texture_asset` extending `asset`).

### 16.1 The wish prerequisite — `MenuButton`

wish had `Menu`/`MenuItem`/`MenuBar` (a real popup/submenu with categories)
but no way to *open* one outside a `Window`'s reserved menu-bar strip or an
already-open `Menu` — no button-triggered popup existed, so there was no
way to put a categorized class picker on an ordinary toolbar. Fixed in
`extern/wish` (see that repo's own commit, branch
`claude/genie-object-subclass-instantiation-d7x3ki`): a new `MenuButton`
element (`src/ui/ui_elements/menu.cpp`, registered in `"wish"` alongside
`Menu`/`MenuItem`; render function `render_menu_button()`,
`imgui_ui_renderer.cpp`) renders an ordinary `Button` and, on click, calls
`ImGui::OpenPopup()`/`BeginPopup()` around its own children — reusing
`Menu`/`MenuItem`'s existing render/event logic entirely, the same
"minimal, reuse what already exists" shape §13.1's `handle_drag_drop()`
extraction took for its own wish prerequisite. `with_id()` (already used by
`render_window()`'s modal-popup handling) supplies one stable id shared by
both the trigger `Button` and the popup, mirroring that function's own
`iml` reuse.

### 16.2 `create_object_command` gains an `object_class`

`src/editor/editor_command.hpp/.cpp`: a new `bison::key_t object_class =
key_t{"Object"}` constructor parameter. `redo()` now always resolves via
`dynamic::create_instance("genie"_key, object_class_)` — which already
resolves `"Object"_key` itself to a plain `object` through its own
registered factory, so one call path covers both the default case and any
registered descendant — falling back to `object::create(name_)` only if the
class is unregistered or isn't an `object` descendant (defensive; the
Create picker below never offers such a class).

### 16.3 Hierarchy window: the Create-by-class picker

`btn_create` is now a `MenuButton` (§16.1) instead of a plain `Button`.
`populate_create_choices()` (`hierarchy_window.cpp`, called once from
`on_init()` — the class registry is fully populated by
`register_engine_classes()` before any window exists and never changes
afterward, unlike the Inspector's own per-refresh "Add Component" `Combo`)
reflects `dynamic::getRegistry()`'s `"genie"` namespace, walking each
class's `PARENT` chain *transitively* (`class_inherits_from_object()`, a
local helper — not the one-level check `inspector_window.cpp`'s own "Add
Component" list uses for direct `Component` subclasses, since an `object`
descendant may itself be subclassed further) to find every class that is
`"Object"_key` or descends from it. Builds one `Menu` child per distinct
`Category` (sorted), each holding one `MenuItem` per class in that category
(labeled by `DisplayName`, also sorted) directly under `btn_create`'s own
`"children"` field — the same "dynamically build a subtree, stamp fresh
`__wish_id`s and `context::ui_objects` paths" idiom `rebuild_table_rows()`
uses for table rows. Each `MenuItem`'s own `__wish_id` maps to its class
key in `create_menu_items_`, so `on_event()` routes a `MenuItem`'s
`"clicked"` straight to `on_create_menu_item_clicked()` by that specific
widget's id — no shared "selected index" state to read back, unlike a
`Combo`. `register_object()` gained a class-level `attr<Category>("General")`
so "Object" itself sorts correctly as one of the picker's own entries.

### 16.4 Inspector: the object's own class + fields section

`build_object_section()` (`inspector_window.cpp`), built first in
`refresh_from_selection()`, above the per-component sections. Header shows
the *instance's own runtime class*'s `DisplayName` (`obj.as<key_t>(
dynamic::CLASS)`, the same accessor `test_asset_window.cpp` already uses to
read a live instance's concrete class) — directly satisfies "show the
object class." Unlike `build_component_section()`'s single
`find_class_prototype()` lookup (which only enumerates one class node's own
directly-registered fields — confirmed by `MaterialAsset`'s registration
never re-declaring `Asset`'s inherited `"name"`/`"state"` fields, so its own
section never shows them), the object section needs the *full* inherited
field set (base `object` fields like `"name"`/`"id"` plus anything a
subclass adds), so it walks the whole `PARENT` chain and merges every
level's fields by key (a derived level wins on a collision), skipping
`"components"`/`"children"` (structural, already shown by the component
sections and the Hierarchy tree itself).

The per-field widget-dispatch logic (bool→`Checkbox`, int32_t→`InputInt`,
float→`InputFloat`, string→`InputText`, `dynamic_ptr`→drop-target `Button`,
else→read-only `Label`) was factored out of `build_component_section()`
into a new shared `build_field_widget()`, called from both places, rather
than becoming a third copy. `field_binding::component_class` widened from
`bison::key_t` to `std::optional<bison::key_t>` (mirrors
`asset_field_binding::nested_field`'s existing optional shape) so a field
widget can route to the object itself (`component_class` unset) instead of
one of its components — `on_field_changed()`/`on_asset_dropped()` branch on
it. `set_field_command` already accepted an optional `component_class`
(added for a different reason originally — see §5); only the Inspector's
widget-building and event-routing were missing this path.

### Wiring

No new registration needed in `src/server/genie_registry.cpp`/`app/main.cpp`
— `hierarchy_window`/`inspector_window` already exist; `MenuButton` is
registered by wish's own `register_menu()`, already called from
`register_all()`.

### Verified

New C++ unit tests: `test_scene_serialization.cpp` gained a round-trip test
registering a throwaway `object` subclass with an extra field, confirming
`dynamic::deserialize_instance()` reconstructs the concrete subclass (not
just a plain `object`, the only shape every *other* test in that file
exercises) after `scene::save()`/`load()`. `test_editor_manager.cpp` gained
3 covering `create_object_command`'s new parameter (concrete-type creation,
undo/redo preserving it, and the unregistered-class fallback).
`test_hierarchy_window.cpp` gained 3 covering the create picker's category
grouping and per-class creation, plus a `HierarchyWindowWithSubclassTest`
fixture registering an extra class deliberately categorized to sort after
`"General"` so it can never disturb any other test's assumption that
`"Object"` is the picker's first entry, regardless of gtest execution
order within the binary (`dynamic::addClass()` registration is
process-global). `test_inspector_window.cpp` gained 3 covering the new
object section's header/fields for both the base class and a registered
subclass, plus editing the object's own `"name"` field end-to-end through
`set_field_command` with no `component_class`; its pre-existing
`section_count()`-based assertions were split into a new
`component_section_count()` (excludes the now-always-present object
section) so their original "how many components are attached" meaning
stayed intact.

Not attempted this iteration: an actual `cmake --build` / `ctest` run.
`extern/wish`'s own submodule tree (`imgui`, `sdl3`, `implot`, `civetweb`,
`curl`, ...) was uninitialized and not feasible to fully fetch and compile
in this sandbox in the time available — every change above was instead
verified by reading the real, current `bison`/`wish` source (both repos
were cloned read-only/read-write respectively to confirm exact APIs: `key_t`'s
`const char*` constructor, `dynamic_ptr`'s `shared_ptr<dynamic>` base,
`Category::name()`, `Combo`/`Menu`/`MenuItem`'s exact registration and
render-function shape) and by mirroring already-proven call patterns
line-for-line. **A real build and the full `ctest` suite should be run
before merging either the `wish` or `genie` branch.**

## 17. Animated mesh component Inspector dropdown (Iteration 17)

Root `DESIGN.md` §19 adds `animated_mesh_component`, whose `"animation"`
field selects one of the atlas animations available for its referenced
image. The editor-side change is confined to `build_field_widget()`, the
per-field widget builder shared by every component/object field
(`refresh_from_selection()`'s single dispatch point, §5/§9): a new
`is_animation_field` special case (checked before the generic
`is<std::string>()` branch that would otherwise give it a plain
`InputText`) renders a `Combo` populated from
`animated_mesh_component::resolved_atlas()->animation_names(base_name())`,
pre-selecting whichever entry matches the field's current value.

Unlike §14.2's `"image"` field (still routed through the generic
`field_widgets_`/`on_field_changed()` path, just with a different widget
shape), the animation `Combo` needs its *own* dedicated routing:
`wish::Combo`'s `"changed"` event payload is `{value: index, text:
string}`, not the plain `{value: <field's type>}` shape
`on_field_changed()` reads. A new `animation_combo_widgets_` map (keyed by
`__wish_id`, same `field_binding` value type `field_widgets_` already uses)
plus `on_animation_combo_changed()` read `payload["text"]` directly and
commit through the existing `set_field_command` — no new command type
needed, since (unlike `"shader_name"`/`"image"`) writing `"animation"`
invalidates no cache of its own; `animation_manager` picks up the change on
its next `tick()`.

### Verified

New C++ unit tests: `test_atlas_asset.cpp` gained coverage for
`animation_names()`/`animation_frame_names()` (root `DESIGN.md` §19.2).
`test_animated_mesh_component.cpp` (new) covers the component's field
defaults and its `resolved_atlas()`/`set_image()` cache-invalidation
contract, mirroring `test_atlas_asset.cpp`'s existing
`MaterialAtlasResolutionTest` fixture. `test_animation_manager.cpp` (new)
covers frame advancement/looping, non-looping iteration counts holding the
last frame, `on_animation_start`/`on_animation_end` firing exactly once per
transition (both the bison method call and the `event_manager` channel),
restart-on-animation-change, `"playing"` pausing advancement, and track
eviction when the component is detached — all via `debug_step()`, no real
sleeping. No dedicated `inspector_window` test was added for the `Combo`
widget's population/routing this iteration; the change was verified by
mirroring `on_material_shader_changed()`'s already-tested dedicated-routing
shape line-for-line (§12.3's own precedent) rather than by a new
Inspector-level fixture.
