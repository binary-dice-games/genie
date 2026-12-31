# 24_prefabs — reusable object prefabs with linked instances

**Status:** implemented (see [PLAN.md](PLAN.md)); variants are deferred
(D11).
Sections below describe the design as built; section 11 lists where the
build differs from the first draft. User guide: [docs/prefabs.md](../../docs/prefabs.md).

## 1. Purpose and scope

A **prefab** is a saved object subtree: an object with its components,
field values and child objects, stored as an asset (`.prefab` file) and
instantiated any number of times. An **instance** stays linked to its
prefab. Changing the prefab updates every instance, except for the values
the instance has **overridden**. This is Unity's prefab model, adapted to
genie's scene graph and client/server architecture.

In scope:

1. `prefab_asset` (`.prefab`; JSON source, binary baked file --
   spec/40_binary_baked_assets) loaded through `asset_manager`.
2. Instantiating a prefab from the editor (Assets drag, Create menu),
   from game scripts, and over RMI.
3. Creating a prefab from an object in the scene; unpacking an instance
   (breaking the link).
4. Per-instance overrides: field values, added components, removed
   components, added child objects. Revert and apply, per field, per
   component or for the whole instance.
5. Propagation: an applied or externally edited prefab updates its loaded
   instances; a scene loaded later is brought up to date on load. After a
   package build `context::reload_built_assets()` syncs them, in edit mode or
   once the game is stopped.
6. Nested prefabs (a prefab containing instances of other prefabs).
7. Prefab edit mode: opening a `.prefab` in an isolated editor scene.
8. MCP tools for agents.

Out of scope: prefab variants (deferred, decision D11); apply to an inner nested prefab from an outer instance
(only the outermost prefab is the apply target, section 6.4); deleting or
reparenting prefab-owned objects inside an instance (refused, as in Unity
since 2018.3, decision D5); a Unity-style "overrides comparison" diff
window; prefab thumbnails rendered from content (the type icon is used).

Owns (new): `src/scene/prefab_instance_component.*`,
`src/scene/field_codec.*`, `src/scene/prefab_codec.*`,
`src/assets/prefab_asset.*`, `src/server/prefab_manager.*`,
`src/editor/prefab_commands.*`, `docs/prefabs.md`.
Changes: `src/scene/object.*` (`"prefab_node"` field),
`src/assets/asset_manager.*` (`load_sync`), `src/server/scene_manager.cpp`
(sync on load), `src/server/genie_context.*` and `genie_registry.cpp`,
`src/editor/` (commands, Hierarchy, Inspector, Assets, Create menu,
EditorShell edit mode), `src/editor/object_templates.*`,
`src/scripting/` (`genie.scene.instantiate`), `src/mcp/` (tools).

Builds on: `spec/01_core_architecture/DESIGN.md` (client/server, every
public capability a bison field or method), `spec/04_scene_graph/DESIGN.md`
(objects, components, stable ids, collection pitfall, component index),
`spec/03_assets/DESIGN.md`, `spec/09_editor/DESIGN.md` (commands, undo,
addressing), `spec/21_editor_ux/DESIGN.md` section 15 (create templates),
`spec/22_mcp_server/DESIGN.md` (tools, `field_json`),
`spec/23_scripting/DESIGN.md` section 9.2 (`spawn`/`clone`).

## 2. Design goals

1. **Instances are ordinary objects.** An instance is a normal object
   subtree in the scene. Rendering, physics, scripts and every manager see
   no difference and pay no per-frame cost. A scene with instances loads
   and runs even if a prefab file is missing.
2. **Overrides are explicit.** The instance records which values it
   overrides. A prefab change never silently clobbers an override, and an
   unmarked value always follows the prefab.
3. **One model everywhere.** A scene file, a prefab file and a nested
   instance inside a prefab all store an instance the same way: the
   expanded subtree plus its override marks. One sync algorithm handles
   all of them.
4. **Identity survives sync.** Updating an instance from its prefab keeps
   the object ids and the live objects of every node that still exists, so
   editor commands, script references and manager state stay valid.
5. **Readable files.** `.prefab` files are JSON that people, agents and
   version control can read and diff, and they lose no field value.
6. **Editor-grade undo.** Every editor action on prefabs (instantiate,
   create, apply, revert, unpack) is one undo step.

## 3. Key abstractions

| Item | Role and invariants |
|---|---|
| `object::"prefab_node"` | Hidden, `ScriptReadOnly` `key_t` field on every object, default `0`. Non-zero on objects that come from a prefab: the node's id within its **immediate** prefab. Unique within one prefab level. Never reassigned by sync. An object with `0` inside an instance is an added object. |
| `PrefabInstanceComponent` (`prefab_instance_component`) | On the root object of every instance (and of every nested instance). Fields: `"prefab"` (string, sandbox path of the `.prefab`), `"synced_revision"` (string, section 6.5), `"synced_nodes"` (the `"prefab_node"` ids this instance owned at its last sync, section 6.1), `"overrides"`, `"added_components"`, `"removed_components"` (lists of override records, section 6.2). Holds data only; no manager ticks it. Its own fields are never overridable or synced from an outer prefab (section 6.3). |
| Override record | `{path: [key_t...], component: key_t, field: key_t}`. `path` addresses a node relative to the instance root (section 6.1); `component` is a component class key, or `0` for the object's own fields; `field` is omitted for added/removed component records. |
| `prefab_asset` (`"PrefabAsset"`, parent `"Asset"`) | Fields: `"path"`, read-only `"revision"` (content hash of the baked file). Holds the parsed subtree as a non-field C++ member (`std::shared_ptr<const object>`, guarded by its own mutex), never as a bison field. Bison method `root()` returns a fresh deep copy for inspection. |
| `prefab_codec` | Object subtree <-> prefab JSON (section 5.1). Uses `field_codec` for values. Pure functions, no session state. |
| `field_codec` | Exact bison field <-> JSON value codec (section 5.1). Separate from MCP's `field_json`, which validates agent input and writes lossy summaries, so it cannot round-trip a value. |
| `prefab_manager` (`"__GeniePrefabManager"`) | Per-session singleton service on `genie::context`. Owns the expand cache, instantiation, create, sync, apply, revert, unpack. Every operation is a bison method (section 5.2). Not undoable by itself; editor commands wrap it. |
| `prefab_commands` | Editor commands: `instantiate_prefab_command`, `create_prefab_command`, `apply_prefab_command`, `revert_prefab_command`, `unpack_prefab_command`, plus the override-tracking hook used by existing commands (section 7.1). |

## 4. Data flow

**Instantiate** (`prefab_manager.instantiate(path, ...)`):

1. `asset_manager.load_sync(path, "PrefabAsset")` (section 8, D7).
2. `expand(prefab)`: deep-copy the parsed tree, then sync every nested
   instance inside it against its own prefab (recursive, cached by
   revision, cycle-guarded).
3. Give every node a fresh object `"id"`; keep `"prefab_node"`. Add a
   `PrefabInstanceComponent` to the root with empty override lists and the
   expanded revision.
4. Attach under the given layer/parent (`layer::add_object`/
   `object::add_child`), set the root name and position, `reindex_objects()`.

**Edit an instance in the editor:** existing commands mutate the objects
as today. After each mutation the override-tracking hook (section 7.1)
adds the matching record to the **outermost** instance's lists. Undo
removes it again only if that command added it.

**Apply** (`prefab_manager.apply(instance, scope)`): write the overridden
values (and added/removed components and added objects) of the outermost
instance into its prefab's tree, serialize to the `.prefab` file, bump the
prefab revision, drop the applied records from the instance, then sync
every loaded instance of that prefab (and of every prefab that nests it).

**Sync** (section 6.5) runs after apply, after a `.prefab` reload (asset
rebuild or external edit) and on `scene_manager.load` for instances whose
`synced_revision` is out of date.

```
 .prefab (JSON) --prefab toolchain--> .prefab (binary)
   --decode, prefab_codec--> prefab_asset (parsed tree, revision)
                                        |
                       expand() (nested sync, cache)
                                        |
   instantiate() --------------------> expanded copy --> fresh ids --> scene
   sync(instance) -- in place: non-overridden values <- expanded copy
   apply(instance) -- overrides --> prefab tree --> .prefab --> sync all
```

## 5. Public API contract

### 5.1 `.prefab` file format

The source format below. The baked file is the same document in binary
(spec/40_binary_baked_assets/DESIGN.md "Baked prefabs are a binary prefab
document"); `prefab_manager::write_prefab()` writes both.

```json
{
  "genie_prefab": 1,
  "root": {
    "class": "Object", "node": 4711,
    "fields": { "name": "Enemy", "tags": "enemy" },
    "components": [
      { "class": "PoseComponent", "fields": { "position": [0, 0], "scale": [1, 1] } },
      { "class": "SpriteComponent", "fields": { "image": "textures/demo.atlas#enemy" } } ],
    "children": [
      { "class": "Object", "node": 4712, "fields": { "name": "Weapon" },
        "components": [
          { "class": "PrefabInstanceComponent",
            "fields": { "prefab": "prefabs/sword.prefab",
                        "overrides": [ { "path": [], "component": "PoseComponent", "field": "rotation" } ] } },
          { "class": "PoseComponent", "fields": { "rotation": 0.5 } } ],
        "children": [ { "class": "Object", "node": 9001, "fields": { "name": "Blade" } } ] } ] }
}
```

- `"node"` is the node's `"prefab_node"`. Object `"id"`s are never
  written; instantiation assigns them.
- `"fields"` holds the instance's fields that differ from their class default
  (spec/40_binary_baked_assets/DESIGN.md "Scene sources"), keyed by registered name (`"#hex"` for an unregistered key).
  Values are plain JSON for bool, int, float, string, key and number
  arrays, and `{"$ints": "0 -2 7*3 0*253"}` for long int arrays such as a
  tilemap's chunks, `7*3` being 7 7 7 (D13); anything else (nested objects, byte arrays) is written as
  `{"$bison": "<base64 of the bison-serialized field>"}`, so the format is
  lossless for every field type.
- `"key"` on a child or component entry is its collection key when it
  differs from the default (child: its name; component: its class).
- Unknown classes or fields on read are skipped with a logged warning (the
  `object_templates` rule), so an old prefab still loads after a class
  loses a field.
- A nested instance is stored expanded (its subtree under its root node),
  with its override marks in its `PrefabInstanceComponent` (goal 3).
- Writing is deterministic: components and fields in registered order,
  children by `"sibling_order"`, two-space indented, so diffs stay small.

### 5.2 `prefab_manager` bison methods

All take the session write lock (or run inside a holder of it), report
failures as `std::runtime_error` (an RMI/C ABI error result), and address
objects as `ref_param` objects or RMI ids (`spec/05_server/DESIGN.md`,
"Object references over RMI").

| Method | Parameters | Result / failure |
|---|---|---|
| `instantiate` | `path`, `scene`, `layer?`, `parent?`, `name?`, `position?` (`[x, y]`) | the new root object. Fails if the prefab cannot be loaded, the layer/parent is missing, or the prefab is cyclic. |
| `create_from_object` | `object`, `path`, `overwrite?` | writes `path`, converts `object` into an instance of it (nodes get `"prefab_node"`, root gets the component), returns the new `prefab_asset`. The prefab's root position is written as `[0, 0]`: where the subtree sits in the scene is not part of the template, and the object keeps its own position (an implicit root override, section 6.2). If `object` is already an instance root it is unpacked first, so the new prefab is an independent original (variants are deferred, D11). Fails if `object` is a non-root node of an instance, if `path` exists and `overwrite` is not set, or if the result would be cyclic. |
| `apply` | `instance`, `path?`, `component?`, `field?` | applies all overrides of the outermost instance containing `instance`, or only those under `path` / of `component` / of `field`. Returns the number of records applied. Refused in play mode. |
| `revert` | same as `apply` | drops the matching records and restores the prefab values. Returns the number of records reverted. |
| `unpack` | `instance`, `completely?` | removes the root's `PrefabInstanceComponent` and clears `"prefab_node"` on its own nodes (and, with `completely`, on nested instances too). Objects and values stay. |
| `sync_scene` | `scene` | syncs every out-of-date instance in `scene`; returns the count. |
| `overrides` | `instance` | list of override records with readable paths, plus added objects. |
| `find_instances` | `path`, `scene?` | object ids of every loaded instance of `path`. |

Ownership queries a client or script needs are plain reads: an object's
`"prefab_node"` field and `find_component("PrefabInstanceComponent")`.

### 5.3 Other surfaces

- **C ABI:** nothing new; `prefab_manager` is reached like every manager
  (`genie_find_manager` + method call). Python/C# bindings get it the same
  way, so `Session.find_manager("prefab_manager")` works with no binding
  code.
- **Scripts:** `genie.scene.instantiate(path, at=None, parent=None,
  name=None, layer=None)` returns the new root; `clone()` of an instance
  root stays an instance (the copied component and node ids keep the
  link). `spawn`/`clone` are unchanged.
- **Create templates:** an `object_templates.json` entry may give
  `"prefab": "<path>"` instead of `"components"`; the Create menu also
  lists every `.prefab` under the resource dir in a "Prefabs" category.
- **MCP tools:** `instantiate_prefab`, `create_prefab`,
  `apply_prefab_overrides`, `revert_prefab_overrides`, `unpack_prefab`;
  `get_object` reports `prefab` (path, instance root, overridden keys).
  Each mutating tool is one undo group like every other tool.

## 6. Instances, overrides and sync

### 6.1 Ownership and node paths

An instance root `R` **owns** a node `n` in its subtree when `n`'s
`"prefab_node"` is in `R`'s `"synced_nodes"`. Walking down from a layer
root, a node's owner is the innermost enclosing instance root that owns
it. A node no instance owns is an **added** object (or a plain scene
object); its subtree starts fresh. An instance root nobody owns is an
**outermost** instance `O`.

Recording ownership instead of inferring it from `"prefab_node"` alone is
what makes nesting exact: an object the enclosing prefab added under a
nested instance carries an id of the enclosing prefab, and a node the inner
prefab removed carries an id the inner prefab no longer has; without the
recorded set the two look the same.

A node's **path** is relative to its outermost instance `O`: `[]` for `O`
itself, `[id]` for a node `O` owns, and `path(R) + [id]` for a node owned by
a nested instance root `R`. A nested root's own `"prefab_node"` is its id in
the enclosing prefab. Ids are random 32-bit hashes, so paths are unique.

### 6.2 What can be overridden

| Change on an instance | Recorded as |
|---|---|
| Set a field of a prefab node's object or component | `overrides` record (whole field: a vector field such as `position` is one value, per the vector-field rule) |
| Add a component to a prefab node | `added_components` record; the component and all its values belong to the instance |
| Remove a prefab component | `removed_components` record |
| Add a child object under any instance node | nothing: an object with `"prefab_node" == 0` is an addition by definition |
| Delete or reparent a prefab node | refused (D5); unpack or edit the prefab |

The root's `"name"` and its `PoseComponent` `"position"`/`"rotation"` are
**implicitly overridden**: never synced, never listed, never applied
(Unity's rule; otherwise every instance would snap to the prefab's origin).
`"id"` and `"prefab_node"` are never synced.

### 6.3 Nested instances inside a prefab

A nested instance's `PrefabInstanceComponent` is part of the enclosing
prefab's content: its override lists describe how the enclosing prefab
customizes the inner one. From a scene, an edit to a node inside a nested
instance is recorded on the outermost instance (path through the nested
root), never in the nested component, and the nested component's fields
are not overridable. `expand()` therefore resolves layers inside out:
inner prefab, then the enclosing prefab's marks on it, then the scene's
marks on the outermost instance.

### 6.4 Apply

Apply writes into the **outermost** prefab `P` only. A record whose path
crosses a nested instance becomes an override record in that nested
instance's component inside `P` (so `P` customizes the inner prefab,
which itself is not touched). Applying an added component or added object
adds it to `P`'s tree; added objects get fresh `"prefab_node"` ids in
`P`, which are then written back to the scene objects so they become
prefab nodes. Applying a removed component removes it from `P`. Then `P`
is saved and every loaded instance of `P` (and of prefabs nesting `P`)
is synced.

### 6.5 Sync (in place)

`sync(O)` brings instance `O` up to date with `E = expand(P)`:

1. Match nodes by path. For each matched pair, set every field of the
   object and its components from `E` unless an `overrides` record or an
   implicit override covers it. Components present in `E` but not on the
   instance are added unless in `removed_components`; components on the
   instance that are neither in `E` nor in `added_components` are removed.
2. Nodes in `E` without a match are created (fresh ids) under their
   matched parent. Instance nodes whose path no longer exists in `E` are
   removed with `layer::remove_subtree` first. Added objects under a
   removed node are reparented to its nearest surviving ancestor, with a
   logged warning.
3. Child order follows `E`'s `"sibling_order"`; added objects keep their
   order after the prefab nodes.
4. Records whose target no longer exists are dropped, with a warning.
5. Set `"synced_revision"` to `E`'s revision and `"synced_nodes"` to the
   ids `E`'s root owns, mark the subtree dirty in its layer's quad-tree, and
   `reindex_objects()` once per scene.

A matched node whose parent changed in the prefab is moved to its new
parent (paths do not encode the parent). A nested root's own
`PrefabInstanceComponent` is copied from `E` whole, never overridden
(section 6.3). A prefab-level node without a `"prefab_node"` (a hand-edited
file) gets a deterministic id from its parent's id and collection key when
the prefab is expanded, so it still matches across loads.

Components are added and removed through `object::set_component`/
`remove_component` and nodes through `add_child`/`add_object`/
`remove_subtree`, so the component index and quad-tree invalidate
correctly (`spec/04_scene_graph/DESIGN.md`). Matched objects and
components are mutated in place, never replaced (goal 4).

**Revision:** a prefab's revision is the hash of its baked file; an
expanded revision combines it with the expanded revisions of every nested
prefab. `scene_manager.load` calls `sync_scene` after `link_parents`, so
only instances whose `"synced_revision"` differs are touched. If a
prefab is missing or fails to parse, its instances are left as saved and
a warning is logged (goal 1).

## 7. Editor integration

### 7.1 Override tracking in existing commands

`set_field_command`, `call_method_command`, `add_component_command` and
`remove_component_command` call `src/scene/prefab_links.hpp`'s
`record_field_override()` / `record_component_change()` after `redo()`: if
the target object is a prefab node (or a component of one) of an instance,
the matching record is added to the outermost instance's lists. Each
command remembers whether it added the record; `undo()` removes only that
one. `call_method_command` treats a `set_<field>` method of a target that
has a field `<field>` (e.g. `PoseComponent::set_position`) as a write of
that field, so a gizmo drag records the right override with no extra
parameter. `remove_object_command` and `reparent_object_command` refuse a
prefab node of an instance (non-root) with a logged explanation; the
Hierarchy offers no Delete and no drag on those rows, and the MCP tools
answer `wrong_state`. `duplicate_object_command` (and script `clone()`) of
such a node clears the copy's `"prefab_node"`s (`detach_prefab_ids()`), so
the copy is an added object.

Edits never record overrides while playing (`editor_manager::
in_play_session()`: play mode restores the snapshot anyway). In prefab
edit mode the edited prefab's own root is not an instance, so its nodes
record nothing; only nested instances inside it do, which is what the
prefab should store.

### 7.2 Commands

`src/editor/prefab_commands.*`. `instantiate_prefab_command` creates the
instance on its first redo and re-inserts the same objects on later redos,
like `create_object_command`. The other four share
`prefab_snapshot_command`: the first redo snapshots the instance's subtree
(a deep clone) and its prefab file's bytes, runs the manager call, and
snapshots both again. Undo and later redos write the matching bytes back
(or delete a file that did not exist), restore the subtree **in place**
with `restore_subtree()` (objects matched by id, so live objects keep
their identity, D8), and `sync_all()` so other instances follow the
restored file. A failed manager call (e.g. an existing file without
overwrite) leaves the scene as it was, sets `error()`, and makes the
command a no-op on later redo/undo.

File writes in these commands are the one place undo touches disk; the
command keeps the exact old bytes so undo is exact.

### 7.3 UI

- **Assets:** `.prefab` files get the `prefab` icon (Material Symbols
  `deployed_code`) and drag as `"PrefabAsset|<path>"`. Dragging a Hierarchy
  row onto a folder in the folder tree saves it as `<folder>/<name>.prefab`
  (`unique_prefab_path()`); picking a `.prefab` shows an **Open Prefab**
  button in the Inspector.
- **Hierarchy:** instance roots use the prefab icon and a tooltip naming
  the prefab; prefab nodes have a tooltip and no drag. The context menu of
  a row in an instance has a **Prefab** submenu (Open Prefab, Apply All
  Overrides, Revert All Overrides, and on the root Unpack / Unpack
  Completely) and no Delete on prefab nodes; any other row has **Create
  Prefab** (`prefabs/<name>.prefab`). Dropping a `.prefab` on the scene row
  of the Layers panel instantiates it at the top of the active layer.
- **Scene view:** dropping a `.prefab` on the Scene view (`drop_asset_at()`,
  an ImGui drop target on the viewport image in `genie_ui_renderer.cpp`)
  instantiates it with its root under the cursor: as a child of the primary
  selected object (position mapped into the parent's local space), else at
  the top of the editor's active layer (position mapped through that
  layer's parallax view). The selection is kept, not moved to the new
  instance, so several prefabs can be dropped under one parent in a row.
- **Inspector:** any object of an instance shows a **Prefab** section
  (prefab path, override counts, Open / Apply All / Revert All / Unpack)
  in place of the `PrefabInstanceComponent` section. The class is `Hidden`,
  so it is never offered by Add Component (`classes_by_category()` skips
  classes whose class field is `Hidden`). Overridden fields are marked
  through wish's `object_inspector::set_field_decorator()`: an accent name
  colour, a tooltip note, and a row right-click menu with **Revert** and
  **Apply to Prefab** for that one field (`handle_menu_clicked()`; an
  exact-path `override_filter`). A component the instance added says
  "(added to instance)" on its header, whose menu gains Revert Added
  Component / Apply Added Component to Prefab. The inspected object comes
  from the selection, never from a component's `component_owner`
  back-pointer.
- **Create menu:** a "Prefabs" category (section 5.3).
- **Prefab edit mode** (`src/editor/prefab_mode.*`): opening a prefab
  loads `expand(P)` into an isolated scene `"Prefab: <path>"` (one layer
  `"Prefab"`) that records its path and the scene to return to, and makes
  it the editor's active scene (the EditorShell follows it). **File → Save
  Prefab** (Ctrl+S; the Save item is relabeled) serializes the root back to
  the file (keeping `"prefab_node"`s, assigning new ones to new objects,
  refusing cycles) and syncs every loaded instance; **File → Close Prefab**
  unloads the scene and returns. Undo history is cleared on open and close,
  like a scene load; opening is refused while playing.

## 8. Design decisions

- **D1. Store instances expanded plus marks, not as link plus diff.**
  Rejected: storing only the prefab path and a list of changed values (the
  file stays small, but a scene cannot load without every prefab, every
  load pays for expansion, and runtime code would need prefab
  resolution). Expanded storage keeps goal 1 and makes play-mode
  snapshots, `clone()` and duplicate work unchanged.
- **D2. Explicit override marks instead of diffing.** A diff against the
  current prefab cannot tell "the instance overrode X" from "the prefab
  changed X since the instance was synced". Marks are cheap and exact.
- **D3. JSON prefab files with a lossless fallback.** Rejected: bison's
  binary stream (what scenes use). It is exact, but agents, reviewers and
  merges cannot read it, and prefabs are meant to be authored. The
  `$bison` escape keeps exactness for field types JSON cannot express.
- **D4. A component, not new object fields, holds the link.** Components
  are serialized, shown in the Inspector and copied by `clone_ptr()` with
  no new mechanism, and only instance roots pay for them. The one new
  object field, `"prefab_node"`, must live on every node because it has
  to move with the node.
- **D5. Prefab nodes cannot be deleted or reparented in an instance.**
  Allowing it needs a removed-nodes list and makes sync ambiguous when the
  prefab later moves or deletes the same node. Unity removed this ability
  for the same reason. Users unpack or edit the prefab.
- **D6. Apply targets the outermost prefab only.** Applying to an inner
  prefab from an outer instance is useful but needs a target picker and
  rewriting paths across levels; it can be added later without a format
  change.
- **D7. Synchronous prefab loading (`asset_manager::load_sync`).** Scene
  load, script `instantiate` and editor drops need the prefab now and
  already hold the session write lock, while async completion needs that
  lock to flip `state`. `load_sync` parses on the calling thread. If an
  async load of the same asset is in flight it parses again into the
  asset's own mutex-guarded member and marks it `loaded`; the async
  task's later completion finds the state already settled and does
  nothing. `prefab_asset` keeps its content in that member, not in fields,
  so the two writers never race on bison fields.
- **D8. Sync in place.** Replacing a synced subtree with a fresh copy is
  simpler but invalidates cached `dynamic_ptr`s in undo commands, script
  `Ref`s and manager state keyed by pointer. In-place mutation through
  the existing setters keeps them valid (goal 4).
- **D9. Separate `prefab_manager`, not part of `scene_manager`.** It owns
  its own cache and policy and follows the one-manager-per-subsystem rule
  (`spec/01_core_architecture/DESIGN.md`, "Managers"); `scene_manager`
  calls it after load.
- **D11. Variants are deferred.** A variant's root is both an instance of
  the base prefab and the root of the variant's instances, so it would need
  two `PrefabInstanceComponent`s, and components are keyed by class. A
  variant needs a second link slot (e.g. a `"base"` field on the component
  with its own marks); until then, creating a prefab from an instance root
  makes an independent original, and `expand()` drops a
  `PrefabInstanceComponent` found on a prefab's own root with a warning.
- **D12. No expand cache yet.** `expand()` rebuilds the subtree from the
  parsed prefab on every call; it is a deep copy plus nested syncs, cheap
  next to the file I/O around it. A cache keyed by expanded revision can be
  added if profiling shows a need.
- **D13. Tile data as runs, not left out of instances.** A scene holds a copy
  of an instance's map (D1), megabytes with one number per tile. Leaving out
  what equals the prefab would make a scene unloadable without it. Written as
  runs, a map takes a sixth of the space, each chunk is one line of a diff,
  and the scene stays complete. The array form is still read.
- **D10. Create templates stay.** A JSON template is an unlinked one-object
  recipe for the Create menu; a prefab is a linked asset. A template may
  point at a prefab (section 5.3), so the menu covers both.

## 9. Constraints and invariants

- Every `prefab_manager` operation runs with the session write lock held;
  it never takes the lock itself when called from a holder, never
  dispatches events synchronously (`send()` only, like `editor_manager`).
- Object ids stay unique per scene: every node created by instantiate,
  sync or apply gets a fresh id; matched nodes keep theirs.
- Collection fields are replaced wholesale through the existing helpers
  (`spec/04_scene_graph/DESIGN.md`, "Named-collection mutation pitfall").
- `expand()` detects cycles (a prefab nesting itself, directly or not)
  and fails with an error naming the cycle; create, apply and prefab-mode
  save refuse to write a cyclic prefab. Nesting depth is capped at 16.
- Prefab paths go through the session sandbox (`file_service` rules);
  writes go to the session's resource dir only.
- No prefab edits (apply, revert, create, unpack, prefab mode save) while
  playing; instantiate is allowed (scripts spawn at runtime).
- No per-frame cost: no manager iterates `PrefabInstanceComponent`.
- Works on Linux, MSYS2, MSVC and wasm (Emscripten FS); no new
  dependency: `genie_core` includes bison's vendored `nlohmann_json`
  (already used by `genie_mcp`).

## 10. Integration boundaries

- **Depends on:** `spec/04_scene_graph/DESIGN.md` (objects, ids,
  collections, quad-tree and component-index invalidation),
  `spec/03_assets/DESIGN.md` (asset base, `asset_manager`, gains
  `load_sync`), `spec/09_editor/DESIGN.md` (command pattern, groups,
  selection), `spec/21_editor_ux/DESIGN.md` section 15 (templates,
  Create menu), `spec/22_mcp_server/DESIGN.md` (tools),
  `spec/23_scripting/DESIGN.md` section 9.2.
- **wish change (proposed and approved):** `object_inspector::
  set_field_decorator()` / `handle_menu_clicked()` (wish branch
  `claude/inspector-field-decorator`, commit `26cac75`, on top of the
  `editor-drop-position` commit genie pinned before). It decorates a field
  row (name colour, tooltip note, a `ContextMenu` child of the `TableRow`)
  and resolves menu clicks; without a decorator nothing changes. Everything
  else uses existing wish widgets and drag payloads.
- **bison:** no change expected. The `$bison` fallback uses the existing
  stream serializer on a single field.
- **Depended on by:** future level-streaming and spawning features can
  build on `instantiate`; `spec/09_editor/DESIGN.md`'s "future prefab
  link" note is this project.

## 11. Deviations from the first draft

- **Value codec** (step 1): prefabs use their own exact codec
  (`src/scene/field_codec.*`) instead of moving MCP's `field_json`, which
  validates agent input and writes lossy summaries. Unknown fields of a
  known class are kept on load (lossless) rather than dropped; unknown
  classes are still skipped (components) or fall back to `Object` (objects).
- **Ownership** (section 6.1): `"synced_nodes"` was added once nesting
  showed that ownership cannot be inferred from `"prefab_node"` alone.
- **Variants** are deferred (D11); the expand cache too (D12).
- **Override tracking** derives touched fields from `set_<field>` method
  names instead of a per-command list (section 7.1).
- **Prefab commands** share one snapshot-and-restore mechanism instead of
  per-command bookkeeping (section 7.2).
- **UI scope:** a `.prefab` is instantiated by dropping it on the
  Layers panel's scene row, on the Scene view (section 7.3), on the Hierarchy
  or from the Create menu; other asset kinds drop the same way
  (spec/21_editor_ux/DESIGN.md section 16). The Scene view's drop
  target is drawn by genie's renderer, not by a wish `drop_type`, because the
  drop needs the cursor position. There is no "Select
  Prefab Asset" entry, no `+` badge on added objects and no breadcrumb bar;
  edit mode is driven from the File menu. Removed components have no
  marker of their own (the Prefab section counts them; Revert All restores
  them).
- **Component owners:** `clone_ptr()` copies userdata shallowly, so a
  cloned component still names the original object in `component_owner`.
  Prefab copies now relink it (`relink_component_owners()`, in
  `prefab_asset::root_copy()`, sync and `restore_subtree()`).

