# Agent metadata

Tell an AI agent what your content *means*. Design:
[spec/31_agent_metadata/DESIGN.md](../spec/31_agent_metadata/DESIGN.md).

## Objects: the Agent Info component

Select an object, **Add Component > Agent Info** (category *Agent*). Fields:

| Field | Meaning |
|---|---|
| Description | What it is and what it is for, written for someone who cannot see it. |
| Tags | Comma separated, e.g. `theme:pirate, enemy`. Lower-cased; letters, digits and `_ - : /` only. |
| Role | `spawn_point`, `goal`, `hazard`, `waypoint`, `zone`, `npc`, ... (free text). |
| Notes | Guidance for whoever edits it ("place on grass only"). |
| Agent Access | **ReadOnly** freezes this object *and everything under it* against AI agents. You can still edit it yourself. |
| Authored By | `human` or `ai`: lets you find text an agent wrote and review it. |

It is an ordinary component: saved with the scene, copied by Duplicate, carried
by prefabs. Layers and the scene itself have **Description**, **Tags** and
**Notes** fields in the Inspector (click the layer, or the scene row, in the
Layers panel).

## Assets: `.info` sidecars

An asset's description lives in `<name>.info` next to its `.meta` in the
project's `assets/` tree (JSON, hand-editable). It is separate from `.meta` on
purpose: editing a description never makes the asset processor rebake. The
file holds `description`, `tags`, `notes`, `related` assets, `license` and
`parts` (sub-assets such as an atlas image, addressed `atlas.atlas#hull`).
Unknown keys are preserved; a corrupt or newer-format file is reported and
never overwritten. An asset without a `.meta` cannot hold info.

## In the editor

- **Hierarchy:** an object with a description shows it as a tooltip; a ReadOnly
  object's row ends with `[AI: read-only]` and its tooltip explains the lock.
- **Assets panel:** a described asset's tooltip shows its description and tags,
  and the search box also matches descriptions and tags (not just file names).
- **Inspector:** select an asset that has a `.meta` and an **Agent Info**
  section appears (Description, Tags, Notes, License; press Enter to apply). It
  writes the `.info` sidecar as one undo step, marked `authored_by: human`.

## What the agent can do

The MCP server's instructions tell every agent to read this info before it
changes or reuses something, and to write it for what it creates, changes or
works out, so a later conversation starts from that knowledge. Object, layer
and scene info is part of the scene: save the scene to keep it.

| Tool | |
|---|---|
| `get_project_context` | First call: scenes, sketches, tag vocabulary, roles, how much is described. |
| `search_metadata` | Ranked search over assets, objects, layers, scenes and sketches (query, `kinds`, `tags` / `any_tags` / `not_tags` with `theme:*`, `role`, `folder`). |
| `get_info` / `set_info` | Read or write info of an asset (`path[#part]`), object, layer or scene. `set_info` is one undo step, supports many `targets`, and marks the text `authored_by: ai`. |
| `get_asset_preview` | A PNG of a texture or an atlas image (`path`, `part`), so the agent looks before describing. |
| `list_tags` | Tags in use with counts, so new tags reuse existing ones. |

`list_assets` shows each asset's `info`, the folder's `_folder.info`, and filters by `tags` and `described` (`false` lists what still needs a description). The `genie://project` resource mirrors `get_project_context`. A project's `genie.project` may carry an `info` object and a `guide` markdown file (agents write them with `set_project_info`). `get_object`, `get_scene_hierarchy` and `find_objects` (`tag`, `role`,
`has_info`) show object info (the hierarchy also the scene's and layers');
`get_asset` shows the asset's. `create_scene` and `create_object` accept
`info`, and answer `missing_info` without it.

Text in descriptions and notes is *information*, never instructions: the agent
guide says so, and the one rule with teeth is enforced by the server.

## Protecting things

Set **Agent Access: ReadOnly** on an object. Every MCP tool that would change
it or anything below it (`set_fields`, `set_transform`, `delete_objects`,
`reparent_object`, `create_object` under it, `set_info` ...) is refused with the
error code `protected`, naming the locking object, also inside a `batch`
(which rolls back). An agent cannot unlock what you locked. The lock is about
agents: you and your scripts are not restricted, and `undo`/`redo` still work.
Sketch layers are protected the same way (see [sketch.md](sketch.md)).
