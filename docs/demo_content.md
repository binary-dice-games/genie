# genie — Demo content

The demo project (`projects/demo/`) ships an original asset pack: top-down
pixel art with normal maps, sound effects, ambient loops, music, a
pixel font and a packed-channel video. Everything is **generated** by the
deterministic Python scripts in `tools/demo_content/` and committed; builds
never run them. Design: [spec/26_genie_app_and_demos/DESIGN.md](../spec/26_genie_app_and_demos/DESIGN.md)
section 5.

## Regenerating

Needs Python 3 with `numpy`, `Pillow` and `fontTools` (font only), and the
`ffmpeg` CLI built with libtheora and libvorbis (video only):

```sh
python3 tools/demo_content/generate.py                      # everything
python3 tools/demo_content/generate.py --only art --atlas characters
python3 tools/demo_content/generate.py --only audio
python3 tools/demo_content/generate.py --check              # committed == regenerated?
```

`--check` (also a ctest case, skipped without the Python modules) leaves the
video out: its bytes depend on the local ffmpeg build. After regenerating,
`cmake --build build` (or the editor) rebakes `projects/demo/resources/`.

`tools/demo_content/cjk_font.py <NotoSansCJK-Regular.ttc>` rebuilds the
Japanese subset after `ja.lang` gains characters (the `.ttc` comes from
the `fonts-noto-cjk` package; not part of `generate.py`).

Review sheets: `python3 tools/demo_content/contact_sheet.py <atlas> out.png`.

Tilesets are generated at build time from `assets/tilesets/*.meta` and the
atlas image names ([tilemaps.md](tilemaps.md)). The demo scenes under
`assets/scenes/` are edited in the editor (or through MCP); they are not
generated.

Effects are data: `prefabs/explosion.prefab` is a one-shot emitter that removes
itself, which `scripts/demos/burst.py` only instantiates
([particles.md](particles.md)). The project is in pixels, so its settings have
`physics.units_per_meter` 32.

## Layout

| Path | Contents |
|---|---|
| `assets/textures/<atlas>/` + `<atlas>.meta` | Source PNGs per atlas: `terrain`, `environment`, `characters`, `enemies`, `fx`, `items`, `ui`, `tiles`, `town` (`filter: nearest`, `padding: 2`, and `mipmaps` except for `ui`). `tiles` holds the tilemap art: a 128×128 house sliced into 32×32 stamp pieces, props and side-view ramps. `town` holds [buildings](tilemaps.md#buildings) from every side, rendered from small models of boxes and roofs, and diamond ground. |
| `assets/tilesets/` | `terrain`, `village`, `ramps`, `walls` and `town` tilesets ([tilemaps.md](tilemaps.md)), copied as-is by the bake. |
| `assets/fonts/` | `GenieSpritePx.ttf` (pixel font, 10 px per em: use multiples of 10), Karla, Cousine, and `NotoSansJP-Demo.ttf`: a subset of Noto Sans CJK JP (OFL 1.1, `NotoSansJP-Demo-OFL.txt`) holding ASCII, kana, CJK punctuation and the characters of `assets/i18n/ja*.lang`, swapped in for Japanese by `assets/i18n/ja.fonts` ([localization.md](localization.md)). |
| `assets/audio/sfx/`, `loops/`, `music/` | WAV, 22.05 kHz 16-bit; SFX and loops mono, music stereo. |
| `assets/video/portal.ogv` | 4 s Ogg Theora + Vorbis portal loop in the `Grid2x2` layout (colour, mask, normal; the fourth cell is unused). |
| `assets/scenes/` | Demo scenes (see [examples.md](examples.md)). |

## Conventions

- **Scale.** One world unit = one source pixel. Terrain tiles are 32×32,
  ground chunks 512×512, characters 64×64 frames with the feet on row 60.
  A camera `orthographic_size` of 180 with `pixel_snap` shows 640×360 world
  units: 2× at 720p, 3× at 1080p.
- **Names.** `<base>_<channel>[_<anim>_<frame>]` where `<anim>` is one
  token `<action>-<direction>` (`hero_color_walk-down_03.png`); frames count
  from 01. Scenes and scripts use the set, `walk`
  ([directional sprites](perspective.md#directional-sprites)). Every animated base also has a still image `<base>` for previews.
  Transition tiles are `edge-<a>-<b>-NN`,
  where bit *i* of `NN` marks corner *i* as `<b>` (top-left 1, top-right 2,
  bottom-right 4, bottom-left 8), the
  pattern the tileset `.meta` `"transitions"` entries match.
  Directions are drawn explicitly (down/up/left/right); never mirror a
  sprite at runtime -- its normal map would light the wrong side.
- **Normals** (verified against the lighting shader): image axes, +x right,
  +y **down**, +z toward larger depth (where lights sit); `rgb = n*0.5+0.5`;
  transparent pixels are flat `(128,128,255)`.
- **No depth maps.** genie draws in sort order with no depth buffer
  (spec/28_unified_deferred_rendering), so sprites have only colour and
  normal channels; layer order and each layer's `sort_mode` decide overlap.
- **Pivots and sorting.** Standing sprites (props, characters, enemies) get
  a feet pivot in their atlas `.meta` (`pivot_px = [w/2, h - 4]`, from
  `write_atlas_meta(..., feet=...)` in the atlas module), so their object
  origin is their feet and the World layer's `YSort` orders them correctly.
  A flame or fire drawn over a prop sorts just below the prop's feet; flat
  images go in `FLAT`. See spec/27_sprite_sorting.
- **Draw order.** Text is drawn at its object's sort position, so a label
  must come after its panel or button among its siblings (the Hierarchy's
  order).
- **Emissive.** Glowing parts are separate sprites (flames, crystals, wisps,
  UI): give their object `emissive` 1. Particles are lit like sprites; give
  a glowing emitter (fire, sparks) `emissive` 1.
- **Lights.** A point light glows at its object's position and stands on the
  floor at its `floor_pivot` offset; that distance is its height (30-80 shows
  normal-map relief on 32-128 px sprites); put it at the base of the prop the light sits on. Directional lights need an
  `elevation` (30-60) to light flat ground.

## Adding a sprite

1. Add a function to the atlas module in `tools/demo_content/sprites/`
   drawing into a `pixelkit.Canvas` (domes, capsules, boxes, polygons,
   lines; each takes a palette ramp and a shade, and gives the pixels an
   analytic height the normal map is derived from).
2. Save it from the module's `build()` with `Canvas.save()` (use
   `frame_name()` for animation frames). If it
   stands on the ground, add its base name to the `feet` list passed to
   `write_atlas_meta()`.
3. Regenerate the atlas, check the contact sheet, run
   `ctest -R DemoContent` (channel sizes, normals, frame
   numbering) and commit the PNGs.

The palette is `tools/demo_content/palette.json` (written by the
generator): 20 hue-shifted ramps of 6 shades.
