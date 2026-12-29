# Post-processing

A camera can run a stack of full-screen effects over the frame it renders:
bloom, depth of field, a CRT monitor, a palette, a transition. Design:
[spec/34_post_processing/DESIGN.md](../spec/34_post_processing/DESIGN.md).

## Effects are project assets

Effects belong to a project, like its shaders and atlases: sources in
`assets/postfx/`, listed in the Assets panel under **postfx**. The demo
project ships a library of them; copy the files you want into your project.

**Click an effect in the Assets panel** to edit its parameters and textures
in the Inspector. This changes the effect itself, so every camera using it
changes too; edits are undoable and written to the effect's source. For two
looks of one effect, make a preset (see below).

## Previews

Each effect and preset has a thumbnail in the Assets panel, and a **Preview**
section in the Inspector that plays it on a small built-in scene with depth,
movement, masks, lights and fog of war.

![The transition effect in the Inspector, thumbnails beside it](images/effect_preview.png)

- Drag a parameter: the picture follows before you let go.
- **Pause** shows exactly the thumbnail's picture, so two settings can be
  compared; **Restart** clears what the effect remembers of earlier frames.
- Hold the mouse button on the picture to see the scene without the effect.

An effect whose defaults show nothing (a flash at rest, a colour grade that
changes nothing) can say what to preview in its `.meta`. Sprite shaders can too:

```json
"preview": { "params": { "progress": [0.45], "mode": [2] }, "frames": 8 }
```

| Key | |
|---|---|
| `"params"` | Parameter values for the preview only. |
| `"textures"` | Declared texture name -> asset path. |
| `"frames"` | Frames rendered before the picture, 1-32. Default 1; 2 with a `motion` input; 8 with `history` or `feedback`. |
| `"camera_velocity"` | `[x, y]` world units the camera moves per frame. |
| `"image"` | Sprite shaders only: the atlas image it is shown on. |

A preset also gets its base's block; its own values win. **Preview values** in
the Inspector turns the block off to see the effect as cameras run it. For a
picture of your own, put `<name>.thumbnail.png` beside the `.meta`;
`"thumbnail": false` keeps the plain icon.

## Adding effects to a camera

Select the object with the **Camera** component. Its Inspector section lists
the camera's **effect slots**, in order:

- **Add**: drag an effect from the Assets panel onto **Add Effect**.
- Each slot's line has icon buttons to open the effect, enable/disable it
  (eye), move it up or down and remove it. Dropping another
  effect on a slot replaces it.
- **Solo Up To** (component menu, debug): run only the slots up to that one,
  in every view, until clicked again.
- **View > Preview Post-Processing** (or the camera toolbar button) runs the
  active camera's stack in the Scene view too.

Per-camera weight and parameter overrides still exist for scripts and RMI
(below); the Inspector does not show them.

Effects run in two stages, whatever their slot order: **Scene** effects
(bloom, blur, fog, distortion) work on linear colour, then the camera's
**resolve** applies exposure, the tone curve, colour filter and gamma, then
**Final** effects (grading, CRT, palettes, transitions) work on display
colour. Camera fields: **HDR** (render the scene and Scene stage with values
above 1, for bloom), **Tonemapper** (None, Reinhard, ACES, AgX),
**Internal Resolution** with **Upscale Filter** (render at e.g. 320x180 and
scale up crisp), **Distance Range** (the layer distances the `depth` input
spans).

An effect that moves the picture (CRT curvature, waves) does not move the mouse:
let the engine draw the cursor into the picture with
[`genie.cursor.mode = 'Sprite'`](cursors.md#who-draws-it), and it points at what
a click hits.

Everything in the frame is post-processed, text included. A
**screen-space** layer can set **After Post-Processing** to be drawn over
the finished image instead -- a HUD that stays readable over a blurred or
CRT-curved world. Such a layer is always on top; the Inspector warns when
that differs from its order.

## The demo project's effects

Addressed as `postfx/<name>.postfx`.

| Category | Effects |
|---|---|
| Light | `bloom`, `god_rays`, `lens_flare` |
| Camera | `depth_of_field`, `tilt_shift`, `motion_blur`, `camera_motion_blur`, `vignette`, `chromatic_aberration`, `letterbox` |
| Atmosphere | `fog`, `underwater` |
| Distortion | `heat_haze`, `shockwave` |
| Color | `color_grading`, `posterize`, `sharpen` |
| Retro | `crt` (+ `crt_consumer`, `crt_arcade`, `crt_mono_green`, `crt_mono_amber`), `vhs`, `pixelate`, `palette` (+ `four_shade_green`, `one_bit`, `sixteen_color`), `glitch` |
| Film | `film_grain`, `old_film` |
| Stylize | `outline`, `halftone`, `toon_ink`, `night_vision`, `thermal`, `afterimage`, `ascii`, `kuwahara` |
| Gameplay | `hit_flash`, `transition` (fade, wipe, iris, dissolve, pixel dissolve) |
| Visibility | `fog_of_war`, and `desaturate` (under Color) for use with a region ([visibility.md](visibility.md)) |
| Utility | `passthrough` |

`outline` and `heat_haze` read the **post mask**: set **Post Mask** (a
colour; each channel is one mask) on a Mesh or Particle Emitter component to
mark objects -- e.g. red outlines the player.

## Regions

A slot's **Region** shows its effect only on part of the screen, from what the
camera's viewers see ([visibility.md](visibility.md)): `All` (default),
`Visible`, `Hidden`, `Remembered` or `Unexplored`. Each non-`All` slot costs
one extra blend pass.

## From scripts

The camera's slot methods are script methods:

```python
from genie import Behaviour

class Hurt(Behaviour):
    def on_start(self):
        self.cam = self.object.camera
        self.cam.add_effect('postfx/hit_flash.postfx')

    def on_tick(self, dt):
        self.cam.set_effect_param(0, 'amount', 0.8)
```

`add_effect`, `insert_effect`, `remove_effect`, `move_effect`,
`find_effect`, `set_effect_enabled`, `set_effect_weight`, `set_effect_region`,
`set_effect_param`, `clear_effect_param`, `set_effect_texture`,
`clear_effect_texture`, `reset_history` (after a camera cut). The same
methods are reachable over RMI and MCP; MCP also has
`list_post_effects` and `describe_post_effect`.

## Writing an effect

An effect is a `.meta` with toolchain `postfx` plus one GLSL body per pass
(the source whose `role` is the pass name). The asset processor bakes it to
a binary `<name>.postfx` manifest with SPIR-V and GLSL 3.30 per pass.

```json
{
  "toolchain": "postfx",
  "sources": [{"role": "main", "path": "tint.post.glsl"}],
  "display_name": "Tint", "category": "Color", "stage": "Final",
  "params": [{"name": "color", "component_count": 3, "default_value": [1, 0.8, 0.6], "kind": "Color"},
             {"name": "amount", "default_value": [0.5], "min": 0, "max": 1}],
  "passes": [{"name": "main"}]
}
```

```glsl
void main() {
  vec4 c = texture(source, v_uv);
  pp_finish(vec4(mix(c.rgb, c.rgb * color, amount), c.a));
}
```

Write no `#version` and no declarations: genie adds them. Call
`pp_finish(color)` once; on the last pass it applies the slot's weight.
Stay within the common GLSL 3.30 / ES 3.00 subset (float literals with a
dot, explicit `float()` conversions): the toolchain validates both.

**Inputs** (list them in a pass's `"inputs"`; the last pass always gets
`source`): `source` (the previous slot), `scene`, `albedo`, `normal`,
`light`, `motion`, `depth`, `mask`, `sight` (R visible, G explored,
B recency, A illuminated), `history0`..`history3` (needs
`"history": n`), `feedback` (needs `"feedback": true`), `pass:<name>` (an
earlier pass), and your declared `"textures"`. Optional inputs cost a pass
only when an enabled effect uses them.

**Uniforms**: `pp_output_size`, `pp_source_size`, `pp_scene_size`,
`pp_viewport_size` (`w, h, 1/w, 1/h`), `pp_time` (game, real, delta,
frame), `pp_camera` / `pp_prev_camera` (`x, y, zoom, ortho size`),
`pp_pointer` (`uv, buttons, inside`), `pp_weight`, `pp_history_valid`,
`pp_seed`, `pp_hdr`, `pp_distance_range`, `pp_light_count`, `pp_lights[]`
(two `vec4` per light: `uv, radius, type` and `rgb * intensity`), then your
params by name.

**Helpers**: `genie_albedo`, `genie_normal`, `genie_emissive`,
`genie_coverage`, `genie_light`, `genie_velocity` (pixels), `genie_distance`,
`genie_mask` (each with its input), and always `genie_uv_to_world`,
`genie_world_to_uv`, `genie_luma`, `genie_hash`, `genie_noise`.

**Passes**: `"scale"` is relative to the effect's input (0.5 = half size)
or `"viewport"` (the window's size, for detail above an internal
resolution); `"format"` is `Auto`, `LDR` or `HDR`.

**Presets** reuse an effect with other defaults: a `.meta` with one
`"preset"` source, a JSON file
`{"base": "postfx/crt.postfx", "display_name": "...", "param_values": {"curvature": [0.1]}}`.

To review effects on the demo, run the opt-in gallery test:
`GENIE_POST_SCREENSHOT_DIR=out ./build/src/imgui/tests/genie_imgui_tests --gtest_filter='*Gallery*'`.
