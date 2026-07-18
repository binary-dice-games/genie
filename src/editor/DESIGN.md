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

Two architectural rules apply to every editor component, present and
future, and are enforced by this iteration's design rather than left as
convention:

1. **No direct field edits.** Every scene mutation goes through
   `bison::dynamic` operations (create/remove object, set a field, call a
   method) recorded as an undoable/redoable command in `editor_manager`.
2. **No direct component-to-component calls.** UI components talk only
   through `genie::event_manager` pub/sub channels, so e.g. a future
   Inspector can subscribe to selection changes without the Hierarchy
   window knowing it exists.

This directory has its own `DESIGN.md`/`PLAN.md` as a deliberate exception
to genie's normal single-root-`DESIGN.md` convention (see root
[CLAUDE.md](../../CLAUDE.md)), because the editor is a distinct subsystem
layered on top of the runtime engine rather than part of it.

**Explicit non-goals (still open after iteration 2):**
- Reparenting/drag-and-drop in the Hierarchy window (create/remove only).
- Multi-selection.
- Prefabs, scene save/load from the editor itself.
- An asset/object-reference picker for non-scalar component fields (§9
  renders these read-only for now).
- Per-component collapse/expand in the Inspector (§9 explains why this was
  tried and reverted).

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
