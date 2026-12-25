# 63_shader_thumbnails -- previews of shaders and post effects

Builds on [../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md)
("Thumbnails"), [../34_post_processing/DESIGN.md](../34_post_processing/DESIGN.md)
(effects, chain, prelude), [../03_assets/DESIGN.md](../03_assets/DESIGN.md) and
[../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) ("Sprite shaders").
Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

The Assets panel shows a picture for textures, fonts, videos, scenes and
prefabs, but the same icon for every `.shader` and `.postfx`. This project

- renders a thumbnail for each post effect, preset and sprite shader, with
  default inputs that let it show what it does, earlier frames included;
- shows the selected effect or shader **live** in the Inspector, playing and
  following its parameters while they are edited, where a selected sprite or
  tileset already has its own preview;
- makes sprite shaders run on `sdl3_gl` (desktop GL 3.3 and GLES 3.0), which
  today draws those sprites with the built-in shader. Without this there would
  be nothing true to show on that backend; it also closes item 4 of spec 34
  section 11.

| Path | Change |
|---|---|
| `src/render/sprite_shader_prelude.*` | New: declarations around a sprite shader's body, in both dialects. |
| `src/render/post_shader_prelude.*` | The general helpers move to text shared with the above. |
| `src/toolchains/shader_toolchain.*`, `postfx_toolchain.*`, `shader_compile.*` (new) | GLSL output for sprite shaders; shared compile and validate code; the manifest is the first output. |
| `src/baked/baked_shader.*`, `src/assets/shader_asset.*` | GLSL file name and prelude version; `fragment_glsl()`. |
| `src/imgui/genie_ui_renderer.*`, `post_processing.*` | GLSL for sprite shaders, safe pipeline creation, fixed offscreen inputs, failure report. |
| `src/editor/asset_preview_scene.*`, `asset_preview_settings.*` | New: the preview scene; the `.meta` `"preview"` block. |
| `src/imgui/asset_preview.*` | New: the `AssetPreview` UI element and its state. |
| `src/editor/inspector_window.*` | The Preview section. |
| `src/imgui/thumbnail_generator.*`, `src/editor/asset_window.cpp`, `asset_settings_commands.cpp` | Shader and effect jobs, staleness, refresh after an edit. |
| `resources/embedded/preview/` | New: textures of the preview scene. |
| `projects/demo/assets/postfx/*.meta`, `shaders/demo_tint.*` | Thumbnails on, preview values, prelude-style source. |

Not in scope: animated thumbnails, previews of an effect on the user's own scene
(the camera's effect list and "solo" do that), editing by dragging in the
preview, thumbnails baked by `genie_asset_processor` (it has no renderer), custom shaders on tiles,
particles, text or video, custom vertex or lighting shaders.

## 2. Goals

1. **The real pipeline draws the preview.** No second implementation of any
   frame input, so a thumbnail cannot disagree with the game.
2. **Both backends.** Every effect and every prelude-style sprite shader gets a
   thumbnail on `sdl3_gpu` and `sdl3_gl`.
3. **Repeatable.** The same asset on the same backend and machine gives the
   same bytes: no wall clock, mouse, frame counter or earlier job shows.
4. **Never misleading.** An effect or shader that did not run gets no
   thumbnail; its tile keeps the icon.
5. **No cost for games.** Nothing about previews is baked into assets, packaged
   or compiled into a player-only build.
6. **An idle editor stays idle.** The live preview costs frames only while it is
   playing and on screen.
7. **Useful by default.** An effect needs preview settings only when its own
   defaults show nothing.

## 3. Sprite shaders on `sdl3_gl`

### 3.1 Authoring

A sprite shader becomes a body, like a post effect's pass: no `#version`, no
declarations. The toolchain wraps it in a generated prelude, once as
`#version 450` for SPIR-V and once as `#version 330 core` for GL, which the
existing `to_gles300()` turns into GLSL ES 3.00.

```glsl
void main() {
  vec4 c = genie_sprite_albedo(v_uv);
  c.rgb = mix(c.rgb, vec3(1.0, 0.0, 1.0), clamp(rim_power, 0.0, 1.0));
  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);
}
```

| The prelude provides | |
|---|---|
| Varyings | `v_uv`, `v_emissive`, `v_color`, `v_facing`, `v_normal_sign`, `v_normal_turn`: those of `geometry.vert.glsl`. `v_uv` addresses the atlas page, not the image. |
| Samplers | `albedo_tex`, `normal_tex` (bindings 0-1), then the `.meta`'s `"shader_textures"` by name (2+). |
| Parameters | `"shader_params"` by name, whatever their `usage`, in a std140 block `SpriteUniforms`. The block is left out when there are none (an empty one is invalid). |
| `genie_sprite_albedo(uv)` | Tint times albedo, like the built-in shader. |
| `genie_sprite_normal(uv)` | Encoded normal xy with the built-in shader's mirroring and turning. |
| `genie_finish(albedo, normal_xy, emissive)` | Discards empty texels and writes all three G-buffer targets, `facing` included. |
| `genie_luma`, `genie_hash`, `genie_noise` | Shared with the post prelude. |

Names are validated as in the post prelude: GLSL identifiers, not reserved
prefixes, not a name the prelude declares.

Writing `facing` fixes a gap: today a shader sprite leaves that target as it
was, so upright lighting and shadows judge it by what is behind it.

**Old sources.** A source whose first token after comments is `#version` is a
complete shader, as today. It is compiled to SPIR-V only, bakes with a warning
that names the new form, and keeps its two-target output mask. On `sdl3_gl` it
is still drawn with the built-in shader, and has no thumbnail made there.

### 3.2 Baking and loading

`<name>.frag.glsl` is written beside `<name>.frag.spv`. `baked::shader_data`
gains `fragment_glsl` (empty for an old source) and `prelude_version`; the
format version and the toolchain's `output_version()` go up, so everything is
rebaked. `shader_asset::load_contents()` rejects another prelude version: the
varyings are an interface with the engine's vertex shader. Its new
`fragment_glsl()` follows the locking of `fragment_spv()`.

Both texts are validated with `glslangValidator` when it is found, with the
author's line numbers in errors, by code shared with the `postfx` toolchain.

### 3.3 Rendering

`surface_geometry_pipeline_desc()` also sets the GLSL source, the sampler names
in binding order and the block name; both exist in `gpu_shader_desc` for post
effects, and `sdl3_gl_renderer` needs no change. Without GLSL the GL fields keep
their built-in values.

A sprite shader is user content, so its pipeline goes through the guard the post
chain has (`try_create_pipeline()` in `src/imgui/pipeline_guard.hpp`): null or a thrown compile
log is reported once, and the sprite is drawn with the built-in pipeline, its
two textures and no uniforms. Today the first loses the sprite and the second
leaves the frame half drawn.

## 4. The preview scene

`asset_preview_scene` builds one private scene in code. It is never saved or
ticked, and is registered only during each render, like other scratch scenes.
Its camera shows 360 x 360 world units (`"orthographic_size"` is half the
height: 180), so that effects with parameters in world units (`shockwave` with
its radius of 200, `heat_haze`, `fog`) fit the picture.

| Content | For |
|---|---|
| Backdrop layer at camera distance 3, middle layer at 1.8, front layer at 1 | `source`, `albedo`; `depth` spread over the default distance range, focus on the front |
| Hero: a sprite with a normal map, `post_mask` red, that moves | `normal`; `motion`, `history`, `feedback`; the sprite a `.shader` is put on |
| Two more sprites, `post_mask` green and blue | `mask` (`outline`, `heat_haze`) |
| An emissive lamp and a warm point light, off centre, intensity above 1; dim ambient | `light`, `pp_lights`, emissive; something for bloom to catch |
| A viewer, an occluder, and a vision map with memory written in by hand | `sight`: visible, remembered and unexplored areas |

The vision map's memory is attached directly (`attach_memory()`), because no
`vision_manager` ticks this scene.

**Textures** are PNG pages embedded in the binary like the editor icons and
written with their atlas manifest to `genie/preview_v<N>/` in the sandbox,
which the Assets panel and packages already leave out. `N` is
`kAssetPreviewVersion`: raise it whenever the scene, its art or the rendering
rules here change, and old files are neither reused nor overwritten.

**What is under test:**

- `.postfx`: the only slot of the scene's camera. A Scene-stage effect gets an
  HDR camera (with the chain's usual fallback).
- `.shader`: the hero's `shader_name`; no effect, and the camera closer to it.
  Declared textures have no default and bind white unless the preview names one.

## 5. A thumbnail job

`thumbnail_generator` handles these files in its queue, one render per frame at
most:

1. **Prepare.** Read the settings (section 6), put the asset in the scene.
2. **Warm up.** Render and discard until the asset, a preset's base, their
   textures and the scene's images are loaded, and render once more after that:
   a dynamic texture (the sight map) may have no handle in its first frames. A
   failed asset ends the job.
3. **Reset.** `release_post_state()` drops the chain state, so no history,
   feedback or velocity of the warm-up or of an earlier job remains.
4. **Run `frames` renders.** Frame `i` has time `1 + i / 60` and shader frame
   number `i`. Moving things sit at `end - (frames - 1 - i) * velocity`: every
   thumbnail ends in the same picture, whatever its frame count.
5. **Read back the last frame only**, 256 x 256, halve it to 128 x 128, and
   write it on a worker thread. Pixel-sized patterns (scanlines, characters)
   need the larger render.
6. **Release** the chain state. The scene is kept while such jobs are queued.

| Default frame count | |
|---|---|
| 1 | nothing below applies |
| 2 | a `motion` input or a preview camera velocity: velocity needs a previous frame |
| 8 | `history` or `feedback` |

A run counts only if the asset really took part: exactly one effect slot ran and
none was passed through, or the shader's own pipeline drew. Otherwise nothing is
written and the reason is logged once; the job is tried again when the file has
been written again.

### 5.1 Offscreen rendering additions

`offscreen_view` gains optional members; without them offscreen renders behave
as today.

| Member | Meaning |
|---|---|
| `fixed_inputs` | Time, shader frame number and pointer (default: outside), replacing the clock and mouse for post effects and for sprite shader `Time` parameters. The time delta is the one since the chain state's last render. |
| `output_id` | A target id: the final image is also copied, by a full-screen draw, into that persistent target, whose texture is in the report. |
| `state_key` | Which chain state to use; without it, one from the scene's name and the size. |
| `slot` | Pass slot of the shared targets, so that a view of the same size drawn in the same frame is not overwritten. |
| `readback` (default true) | False skips the blocking readback. |
| `report` | Receives effects run, effects passed through, sprite shader draws, shader fallbacks, the last error and the output texture. |

`post_frame_inputs` separates the shader's frame number from `frame_index`. The
latter stays the renderer's own counter, because idle chain states are expired
by it: a small fixed number there would let another viewport's chain free the
preview's targets between two frames.

Offscreen renders dispatch no scene events and ignore the editor's "solo" slot.

`release_post_state(gpu, key)` frees one chain state, and `reset_post_state()`
only makes it forget, which keeps its targets. Both are preferred to a new
key per job: the sight window cache is keyed the same way and never shrinks.

## 6. Preview settings

A `.meta` of toolchain `postfx` or `shader` may have a `"preview"` object:

```json
"preview": { "params": { "progress": [0.5], "mode": [2] }, "frames": 8 }
```

| Key | Type | Meaning |
|---|---|---|
| `"params"` | name -> numbers | Parameter values for the preview only. |
| `"textures"` | name -> asset path | Declared textures for the preview only. |
| `"frames"` | int, 1-32 | Frame count instead of the default. |
| `"camera_velocity"` | `[x, y]` | World units the camera moves per frame; default none. |
| `"image"` | atlas image | `.shader` only: the hero's image. |

Values apply in this order, later ones winning: declared defaults, a preset's
values, the base effect's `"preview"`, the preset's own `"preview"`. An unknown
name or wrong size is ignored with a warning, never an error.

The editor reads the block from the source `.meta`. It is not baked: previews
belong to the editor, and a project without sources uses the defaults.

Most demo effects need none. Those with one are neutral by default (`hit_flash`,
`transition`, `color_grading`), need camera movement (`camera_motion_blur`), have
detail too fine for 256 pixels (`crt`'s 240 scanlines), or are too subtle for a
tile (`bloom`, `sharpen`, `shockwave`, ...).

## 7. Files and staleness

- The sidecar is `<baked file>.thumbnail.png`, as for every asset. `"thumbnail":
  false` and a hand-made `<meta stem>.thumbnail.png` keep their meaning.
- **`process()` returns the manifest as its first output.** `asset_processor`
  names the sidecar after that one; both toolchains list a compiled shader
  first, so hand-made thumbnails miss the tile. `postfx` also starts to support
  thumbnails.
- A rebake deletes a generated sidecar (existing behaviour), so any change to
  the sources or `.meta` makes a new one.
- A generated sidecar is up to date if it is no older than the baked file (and,
  for a preset, its base's) and its PNG text chunk holds the current
  `kAssetPreviewVersion`, stored like the area of a scene preview.
- **Inspector edits** of an effect rewrite its manifest without a rebake. They
  queue a new thumbnail of the effect and of its presets once no further edit
  came for 30 frames; the old one shows meanwhile.
- The panel hides `<name>.frag.spv` and `.frag.glsl` beside a `.shader`, as it
  does an effect's passes.

Known limit: a changed preview *texture* does not refresh the thumbnail.
**Rebuild** does.

## 8. Live preview in the Inspector

Selecting a `.postfx` or `.shader` adds a **Preview** section above its
parameters. It holds one `AssetPreview` element, made by the Inspector like
`SpritePivotEditor` and `TilesetEditor`:

| Field | Type | |
|---|---|---|
| `"asset"` | string | Path of the effect, preset or shader. |
| `"height"` | float, 240 | Largest height in pixels; the picture is square. |

It draws the scene of section 4 with the asset in it, at the size it has on
screen (rounded to 32 pixels, so that resizing the panel does not reallocate
targets every frame).

**Playing.** Time advances with the real clock, at most 1/15 s per frame, and
the hero moves around a closed path, so motion, history and feedback are seen
at work. The preview camera's velocity becomes a movement back and forth of the
same speed. The pointer over the picture is passed to the effect.

**Paused.** The picture is that of the thumbnail job, at this size: the same
warm-up, reset, frame count and end pose, all in one frame. It is made again
only when the asset, a parameter or the size changes; otherwise the kept texture
is drawn. A paused preview therefore answers "what does this parameter do" with
two comparable pictures.

| Control | |
|---|---|
| Play / Pause | Kept for the editor session, for every asset. Starts playing. |
| Restart | Time zero, history and feedback cleared. |
| Hold the mouse button on the picture | Shows the scene without the effect or shader. |
| Preview values (only with a `"preview"` block that has parameters) | On: section 6 values apply, as in the thumbnail. Off: the asset's own values. |

**Parameters follow the drag.** The Inspector's number and color rows send one
`changed` per gesture, on release, so that a drag is one undo step and one file
write. That stays. But a row's widget holds the dragged value in its `"value"`
on every frame, so the Inspector gives the preview its parameter rows (parameter
name and widget), and the preview reads them each frame it draws. Rows not of
this kind commit at once and arrive with the reloaded effect. This also covers
shaders, whose edits only reach the `.meta` until **Bake Changes**: their rows
are filled from the `.meta`.

A parameter whose row differs from its value when the asset was selected leaves
the preview values and shows the row's, or the slider would seem dead
(`hit_flash`'s amount). Changed shader *code* shows after a bake reloaded the
asset.

**Failure.** The `report` of section 5.1 is shown in place of the picture:
loading, compile error (with the first line of the log), or "drawn with the
built-in shader on this backend" for an old source on `sdl3_gl`.

**State** belongs to `context::asset_preview`, not to the node: the Inspector
rebuilds its widgets after reloads and selection changes, which would restart the
animation. There is one live preview. Another asset replaces it; its targets
and chain state are released then, and when it was not drawn for 60 frames. It
has its own scene instance, so that a thumbnail made in the same frame, by the
same code, cannot disturb it.

**Frames.** The editor draws only when something changes. While playing, the
element asks for the next frame, but only if the picture is visible
(`ImGui::IsItemVisible()`): a collapsed section, a hidden tab or a scrolled-away
preview costs nothing.

## 9. Design decisions

- **A real scene, not textures given to `run_post_chain()`.** That call takes
  plain textures and would be less code, but they would have to repeat the
  encodings of velocity, coverage, facing and sight and follow every change to
  them. It also cannot show a sprite shader, which runs in the geometry pass.
- **Thumbnails are made in the editor, not baked.** The asset processor must not
  link a renderer (spec 13) and runs where there is no GPU.
- **A generated prelude, not translated sources.** Rewriting complete 450
  sources to 330 means parsing GLSL: SPIR-V matches varyings by location, GL
  3.30 by name, and authors chose the names. SPIRV-Cross was already rejected
  for one fixed interface (spec 34 section 6.3).
- **Old sources keep working on `sdl3_gpu`.** Projects have them; only the GL
  support requires the new form.
- **A fixed end pose.** Moving forward from the start would frame an 8-frame
  effect differently from a 1-frame one, and tiles could not be compared.
- **The base's preview wins over a preset's values.** Preview values exist
  because the real ones cannot be read at this size, which holds for presets
  too. A preset that differs in just that value sets its own.
- **The live preview uses the thumbnail's scene.** Showing the user's active scene
  would need no scene of our own, but it may have no camera, movement, masks or
  sight, and the game view already does it.
- **Values are read from the rows, not sent while dragging.** Making the rows
  `live` would rewrite the `.meta` and the baked manifest and reload the asset on
  every dragged frame.
- **Paused repeats the thumbnail's frames** rather than freezing the last one.
  Rendering again with a frozen clock would still advance feedback, and a frozen
  picture could not follow an edit.
- **A new element, not `Viewport`.** That one brings scene editing, picking,
  overlays and a published viewport state, all of which would have to be turned
  off.
- **One sidecar for both backends.** Results differ by rounding only; two files
  would double the work for no visible gain.

## 10. Constraints

- Preview code is excluded by `GENIE_PLAYER_ONLY`; the GL sprite shader path is
  not (the browser player gains it).
- Shared targets are reused by any pass of the same size and slot: nothing keeps
  a texture of one beyond the render that filled it. Hence `output_id`.
- Render thread, session lock held, inside a frame, as `pump()` requires. Never
  throw into the render loop.
- Prelude text stays in the common subset of GLSL 4.50, 3.30 and ES 3.00.
- The varyings are declared in `geometry.vert.glsl`, `kGeometryVertSrc` and the
  prelude. Changing them raises `sprite_shader::kPreludeVersion`.
- No bison or wish change.

## 11. Test plan

- **Prelude and toolchain:** text for both dialects with and without parameters
  and textures; reserved names; author line numbers in errors; old sources.
- **Sprite shader pixels, both backends:** parameter, extra texture and `Time`
  reach the shader; a pass-through body equals the built-in shader, including a
  mirrored tile and an upright sprite; a broken shader falls back.
- **Settings:** each layer of precedence; bad entries.
- **Generator (mock renderer):** frame counts, end pose, one readback, no file
  for an effect passed through, staleness rules, coalesced edits.
- **Thumbnails, both backends, all demo effects:** two runs are byte identical;
  each effect but `passthrough` differs from the plain scene; order of jobs does
  not matter.

- **Live preview:** see PLAN step 8.

Pixel tests skip when the backend or `glslc` is missing, as existing ones do.
