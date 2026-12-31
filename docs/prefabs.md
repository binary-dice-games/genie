# genie — Prefabs

A **prefab** is a saved object subtree (an object, its components and field
values, and its child objects) that scenes instantiate any number of times.
Each **instance** stays linked to its prefab: changing the prefab updates
every instance, except for the values that instance **overrides**. Design:
[spec/24_prefabs/DESIGN.md](../spec/24_prefabs/DESIGN.md).

## In the editor

| Action | How |
|---|---|
| Make a prefab | Hierarchy row → right click → **Create Prefab** (saves `prefabs/<name>.prefab`), or drag the row onto a folder in the **Assets** panel. The object becomes the first instance; the prefab's root is saved at position (0, 0). |
| Place an instance | Drag the `.prefab` from Assets onto the **Scene** view: it lands under the cursor as a child of the selected object (top level when nothing is selected), and the selection stays, so you can drop several in a row. Or **Create** menu → **Prefabs** → the prefab, or drag it onto the **Hierarchy** (on a row, or below the rows) or the scene row of the **Layers** panel (it goes to the active layer). |
| See the link | Instance roots show the prefab icon; their rows and the Inspector's **Prefab** section name the prefab and count the overrides. |
| Override | Edit any field, add or remove a component, or add a child object. The instance records it: overridden fields show in the accent colour in the Inspector (right-click the row for **Revert** / **Apply to Prefab** of that field), and an added component's header says "(added to instance)". |
| Apply / Revert | Inspector **Prefab** section or Hierarchy → **Prefab** menu: **Apply All Overrides** writes them into the prefab (every instance updates), **Revert All Overrides** drops them (objects you added are removed too). |
| Unpack | Hierarchy → **Prefab** → **Unpack** (or the Inspector button): the objects stay, the link goes. **Unpack Completely** also unpacks nested instances. |
| Edit the prefab itself | **Open** (Inspector, Hierarchy menu, or the **Open Prefab** button on a picked `.prefab` asset) opens it in its own scene. **File → Save Prefab** (Ctrl+S) writes it and updates every instance; **File → Close Prefab** returns. A prefab with no light of its own is shown in white ambient light, and as the scene you came from is seen: its *Physics Plane* and *Cell Size*. |

Every action is one undo step; undoing apply or create restores the file's
exact previous bytes.

Rules:

- Objects that come from the prefab cannot be deleted, dragged or
  reparented inside an instance (Unity's rule). Unpack the instance or edit
  the prefab instead. The instance root itself can be moved and deleted.
- The root's name, position and rotation always belong to the instance.
- Nothing is recorded as an override while playing; prefab edits (apply,
  revert, create, unpack, edit mode) are refused while playing.
- Prefabs can contain instances of other prefabs (nesting). An override of a
  nested object is recorded on the outermost instance; applying it writes it
  into the outermost prefab as a customization of the inner one, leaving the
  inner prefab's file untouched. A prefab cannot contain itself, directly or
  through others.

## From code

| Surface | Call |
|---|---|
| Game scripts | `genie.scene.instantiate('prefabs/enemy.prefab', at=vec2(0, 0), parent=None, name=None, scene=None, layer=None)`; `obj.prefab.prefab` is the link of an instance root. `genie.scene.clone()` of an instance root stays linked. |
| `genie::client` (RMI) | `find_manager("prefab_manager")`, then `instantiate` (`prefab`, `scene`, `layer?`, `parent?`, `name?`, `position?`), `create_from_object`, `apply`, `revert`, `unpack`, `sync_all`, `overrides`, `find_instances`. |
| MCP agents | `instantiate_prefab`, `create_prefab`, `apply_prefab_overrides`, `revert_prefab_overrides`, `unpack_prefab`; `get_object` reports a `prefab` entry. See [mcp.md](mcp.md). |
| Create templates | An entry in the project's `editor/object_templates.json` (beside `genie.project`) can be `{ "name": "Enemy", "prefab": "prefabs/enemy.prefab" }`. |

A scene saved with instances loads and runs even if a prefab file is
missing. A scene loaded after its prefabs changed is brought up to date on
load; editing a `.prefab` outside the editor, or importing its map again, and
rebuilding assets updates the instances of the open scenes. While the game
plays they wait for Stop.

## The `.prefab` file

The source under `assets/` is JSON, written deterministically so diffs stay
small. Its `.meta` names the `prefab` toolchain, which bakes it into a binary
`.prefab` under `resources/`; saving a prefab in the editor (create, apply,
prefab mode) writes both. The JSON:

```json
{
  "genie_prefab": 1,
  "root": {
    "class": "Object",
    "fields": { "name": "Enemy", "tags": "enemy" },
    "components": [
      { "class": "PoseComponent", "fields": { "position": [0.0, 0.0] } },
      { "class": "SpriteComponent", "fields": { "image": "textures/enemies.atlas#enemy" } }
    ],
    "children": [
      { "key": "Weapon", "class": "Object", "node": "#9c1d2a4f",
        "fields": { "name": "Weapon" }, "components": [], "children": [] }
    ]
  }
}
```

- `"node"` is the object's stable id within the prefab; it is how instances
  match objects after the prefab changes. An object written by hand without
  one gets an id derived from its parent and key.
- `"fields"` lists the values that differ from the class default
  ([setting](examples.md#default-values-in-scene-and-prefab-files)). Bools, numbers, strings, names and number arrays are plain JSON;
  any other value is stored exactly as `{"$bison": "<base64>"}`.
- A nested instance appears expanded, with a `PrefabInstanceComponent`
  naming its prefab and the enclosing prefab's overrides of it.
