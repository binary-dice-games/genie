# 45_animated_tilemap -- tilemap pages and mirroring

Status: implemented.

Builds on [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (tilesets,
animated tiles, chunks).

## 1. Purpose and scope

A Tiled character sheet holds several characters, each with several
animations, drawn as blocks of ordinary animated tiles. A game needs to
switch a character between its animations and to face it either way.

In scope, all on the existing `TilemapComponent`: named **pages**, play-once
playback, **mirroring** and sorting a map as one unit.

Not in scope: importer changes (section 5), new tile animation data (tiles
already animate), flips of single tiles, animation state machines.

## 2. Model

One animated thing is one object with one `TilemapComponent`. Each of its
animations is a page: a named set of cells. The frame is whatever block of
tiles the page holds, of any size. The tiles animate as they do today; the
active page decides which animation is seen.

```python
self.object.tilemap.page = 'walk-side'
self.object.tilemap.flip_x = True
```

Tiled names neither characters nor animations, so names live on the pages,
where the user can edit them.

## 3. Key abstractions

### 3.1 Pages

| Field | Type, default | Meaning |
|---|---|---|
| `"chunks"` | as today | The default page, named `""`. |
| `"pages"` | `dynamic_ptr`, null | Array of `{name, chunks}`: the other pages, in order. |
| `"page"` | `string`, `""` | The active page. Only it is drawn, picked, collides, casts shadows and is baked into navigation. |

Maps saved today need no migration: their cells are the default page. All
pages share the component's tileset, cell size, colour and settings.

- `get_tile`, `set_tiles` and the painting methods act on the active page, and
  take an optional page name.
- `add_page(name)`, `duplicate_page(name, new_name)`, `rename_page`,
  `remove_page`, `page_names()`. Names are unique and non-empty.
- A `"page"` naming no page draws nothing and warns once.
- `"page"` is replicated and animatable, so property animations (spec 37) can
  key it.

### 3.2 Playback

| Field | Type, default | Meaning |
|---|---|---|
| `"loop"` | `bool`, `true` | `true`: tiles follow the session clock, as today. `false`: play once, then hold each tile's last frame. |
| `"playing"` | `bool`, `true` | `false` pauses on the current frames. |
| `"time_offset"` | `float`, `0` | Seconds a looping map runs ahead of its clock. Ignored when `"loop"` is `false`, so a page played once starts at its first frame. |

A walk cycle needs neither. A death or attack does: with the session clock
alone it would start at a random frame and repeat. So when `"loop"` is `false`
or `"playing"` has been `false`, the map runs on its own clock, restarted by a
change of `"page"`. A non-looping page fires `on_animation_end` and
`"animation_end"` (as animated sprites do) when its longest tile animation
finishes. `restart()` replays the active page.

The clock is runtime state in `animation_manager`, never saved, replicated or
undone. It hands the time to the component (`playback_time()`), which the
tile drawing uses in place of the session clock. A map that loops and was
never paused or restarted has no time of its own, and a page switch leaves it
on the session clock.

Maps are background, so sharing a clock is what keeps water split over several
maps together; `"time_offset"` gives maps variety (the trees of a forest)
without giving up that clock. `tilemap_component::tile_time()` is the one
place the clock and the offset are combined.

A `TileSpriteComponent` is an animated thing of its own, so it is always on
its own clock, from its first tick, and every page switch starts at the first
frame. It has the playback interface of an animated sprite, a page being an
animation:

| Method | Effect |
|---|---|
| `play(page, loop)` | Shows `page` (default: the current one) from its first frame, playing. An unknown page is refused with a warning. |
| `pause()`, `resume()` | Write `"playing"`. |
| `stop()` | Pauses on the first frame; no end event. |
| `is_playing()` | False while paused, stopped or finished. |

Two fields of its own complete it: `"speed"` (`float`, `1`), a multiplier
because each tile has its own frame rate, and `"iterations"` (`int32`, `1`),
the play-throughs before a page with `"loop"` off ends. The page repeats as a
whole: shorter tile animations hold their last frame until the longest ends.

The methods only write fields and call `restart()`, so the live state stays
in `animation_manager`. It fires `on_animation_start`/`"animation_start"` when
a page with animated tiles starts playing (not on `resume()` after a pause),
and the end event as for maps. The fields replicate, `restart()` does not: a
client does not see a replay of the page it already shows.

### 3.3 Mirroring

| Field | Type, default | Meaning |
|---|---|---|
| `"flip_x"`, `"flip_y"` | `bool`, `false` | Mirror the whole map left/right or up/down. |
| `"flip_pivot"` | `vec2`, `[0, 0]` | The point mirrored around, in cells from the map origin. |

The mirror is part of the map's local-to-world transform, so tile positions,
images, `world_to_cell()`, picking, collision, navigation and shadows all
agree. Stored cells do not change.

A character mirrors in place when `"flip_pivot"` is the middle of its frame.
`center_flip_pivot()`, also a button in the Inspector, sets it to the centre of
the painted cells of **all** pages, so switching page does not move the
character. The value is stored rather than derived on every frame: a derived
point would move the whole map whenever a painted or erased tile changed the
bounds.

Two things need care:

- **Normal maps.** A mirrored tile must negate its normal's x or y, or it is
  lit from the wrong side. The geometry vertex gains a normal sign, used by
  the geometry shaders of both backends.
- **Winding.** A mirror reverses a polygon's winding. Box2D shapes are built
  through `b2ComputeHull()`, which orders the points itself, and the render
  pipelines cull nothing, so neither needs a reorder.

### 3.4 Sorting as one unit

On `YSort` and `Axis` layers every tile sorts on its own, so another object
could be drawn between a character's head and feet. `"sort_per_tile"`
(`bool`, default `true`) set to `false` makes the map one sort entry at the
object's sort point, as a sprite is.

Since spec/57_one_tilemap_model (DESIGN 3.4) `"sort_per_tile"` is a
`TileSpriteComponent` field (default `false`): a `TilemapComponent`'s
floors are the ground of their layer, and characters are tile sprites.

## 4. Editor

The Tiles panel gets a page bar: a page dropdown with add, duplicate, rename
and delete. Choosing a page there sets the component's `"page"` (undoable), so
the Scene view shows what is being painted and every existing tool works on
it. Each paint command records its page, so undo restores the right one.
Deleting a page is undone by adding it back with its tiles. The Inspector
shows `"page"` as the same dropdown.

## 5. Importing

No change: import the Tiled tileset or map as today (docs/importing.md). It
already keeps tile animations, and each sheet becomes a stamp laid out like
its image. Which tiles make up which character is not recorded in Tiled, so
the user builds characters: add a page, drag over one frame's block in the
Tiles panel, place it, and repeat for each animation. Then turn
`"sort_per_tile"` and `"collision"` off for a character (a tile sprite
since spec/57), and save it as a
prefab to reuse it.

For the CraftPix `Characters.tmx`, each character's stamp is 2 x 30 tiles:
15 animations of 2 x 2.

## 6. Design decisions

- **D1. Pages on `TilemapComponent`, not a new component or tile naming.**
  Any frame size works, the existing painting tools build the animations and
  no names have to be guessed from a Tiled file. Rejected: a separate
  `AnimatedTilemapComponent` choosing tiles by image name.
- **D2. No character import.** Tiled does not say which tiles belong to which
  character or animation, so the importer would have to guess. Rejected: a
  character-sheet mode writing a prefab per character.
- **D3. One object per animated thing.** Independent control comes from
  objects; cells keep holding only tile ids.
- **D4. Mirroring is a transform, not duplicated tiles.** One flag serves
  every tile and page. Rejected: writing mirrored copies of the tiles.
- **D5. The default page stays in `"chunks"`.** Saved maps and prefabs load
  unchanged. Rejected: moving every page into `"pages"`.
- **D6. A page switch is a field write.** Chunk revisions are unique across
  pages, so collision bodies follow as for any other tile change, and the
  page and mirror are part of the render geometry stamp, so a replicated or
  undone write reaches the quad tree too.

## 7. Integration boundaries

Changes `src/scene` (tilemap_component, tilemap_draw, tilemap_collision,
sort_order), `src/animation`, `src/imgui/genie_ui_renderer` and `src/render`
shaders, `src/physics`, `src/navigation`, `src/editor` (tile_palette_window,
tile tool commands, Inspector) and `docs/tilemaps.md`; updates specs 27 (sort entries)
and 30 (which excluded mirrored tiles). No bison or wish changes expected.

## 8. Testing

- Pages: add, duplicate, rename, remove; old saved maps load as the default
  page; painting and undo stay on their page after a switch.
- Tile sprites: own clocks, play, pause, resume and stop, start and end
  events, from scripts too; `"time_offset"` on a map on the shared clock.
- Playback: restart on page switch, hold on the last frame, one end event,
  pause.
- Mirroring: cell and world round trip, collision shapes and ramps,
  `center_flip_pivot()` over several pages, painting at the edge not moving the
  map, and a lit screenshot on both backends.
- Sorting: a two-row character against an object between its rows.
