# Post-processing

A camera can run a stack of full-screen effects over the frame it renders:
bloom, depth of field, a CRT monitor, a palette, a transition. Design:
[spec/34_post_processing/DESIGN.md](../spec/34_post_processing/DESIGN.md).

## Adding effects to a camera

Select the object with the **Camera** component. Its Inspector section lists
the camera's **effect slots**, in order:

- **Add**: pick an effect from the **Library** combo (the built-in effects
  and your project's), or drag a `.postfx.json` from the Assets panel onto
  **Add Effect**.
- Each slot shows **Enabled**, **Weight** (0 = no effect, 1 = full) and the
  effect's parameters. Editing a parameter overrides it for this camera
  only (marked `*`); the component menu's **Clear Overrides** restores the
  effect's values. **Move Up/Down** and **Remove** are in the same menu.
- **Solo Up To** (debug): run only the slots up to that one, in every view,
  until clicked again.
- **View > Preview Post-Processing** (or the camera toolbar button) runs the
  active camera's stack in the Scene view too.

Effects run in two stages, whatever their slot order: **Scene** effects
(bloom, blur, fog, distortion) work on linear colour, then the camera's
**resolve** applies exposure, the tone curve, colour filter and gamma, then
**Final** effects (grading, CRT, palettes, transitions) work on display
colour. Camera fields: **HDR** (render the scene and Scene stage with values
above 1, for bloom), **Tonemapper** (None, Reinhard, ACES, AgX),
**Internal Resolution** with **Upscale Filter** (render at e.g. 320x180 and
scale up crisp), **Distance Range** (the layer distances the `depth` input
spans).

Everything in the frame is post-processed, text included. A
**screen-space** layer can set **After Post-Processing** to be drawn over
the finished image instead -- a HUD that stays readable over a blurred or
CRT-curved world. Such a layer is always on top; the Inspector warns when
that differs from its order.

## Built-in library

Addressed as `genie:postfx/<name>.postfx.json`. A project file at
`postfx/<name>.postfx.json` (under its resources) overrides one.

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
| Utility | `passthrough` |

`outline` and `heat_haze` read the **post mask**: set **Post Mask** (a
colour; each channel is one mask) on a Mesh or Particle Emitter component to
mark objects -- e.g. red outlines the player.

## From scripts

The camera's slot methods are script methods:

```python
from genie import Behaviour

class Hurt(Behaviour):
    def on_start(self):
        self.cam = self.object.camera
        self.cam.add_effect('genie:postfx/hit_flash.postfx.json')

    def on_tick(self, dt):
        self.cam.set_effect_param(0, 'amount', 0.8)
```

`add_effect`, `insert_effect`, `remove_effect`, `move_effect`,
`find_effect`, `set_effect_enabled`, `set_effect_weight`,
`set_effect_param`, `clear_effect_param`, `set_effect_texture`,
`clear_effect_texture`, `reset_history` (after a camera cut). The same
methods are reachable over RMI, the C ABI and MCP; MCP also has
`list_post_effects` and `describe_post_effect`.

## Writing an effect

An effect is a `.meta` with toolchain `postfx` plus one GLSL body per pass
(the source whose `role` is the pass name). The asset processor bakes it to
`<name>.postfx.json` with SPIR-V and GLSL 3.30 per pass.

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
`light`, `motion`, `depth`, `mask`, `history0`..`history3` (needs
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
`{"base": "genie:postfx/crt.postfx.json", "display_name": "...", "param_values": {"curvature": [0.1]}}`.

To review effects on the demo, run the opt-in gallery test:
`GENIE_POST_SCREENSHOT_DIR=out ./build/src/imgui/tests/genie_post_processing_render_tests --gtest_filter='*Gallery*'`.
