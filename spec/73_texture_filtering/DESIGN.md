# Texture filtering

How images are sampled in the geometry pass, who decides, and the mipmaps.
Usage: `docs/texture_filtering.md`. Builds on `spec/07_rendering/DESIGN.md`
and the batching of `spec/28_unified_deferred_rendering/DESIGN.md`.

## Problem

Pixel-art atlases were sampled `Nearest`. That is exact while one texel covers
a whole number of pixels. On ground that is squashed (isometric) or divided by
depth (perspective) it does not: which texel a pixel shows jumps when the
camera moves by a fraction of a pixel, and where texels are smaller than
pixels most are skipped, a different set each frame. The picture flickers.
`Linear` without mipmaps blurs the art and still skips texels.

## Filters

`texture_filter` (`src/math/texture_filter.hpp`): `Linear`, `Nearest`,
`PixelArt`. `PixelArt` moves the sampling point to the texel's centre unless
it is within half a screen pixel of a texel's edge, where it blends across it.
So it equals `Nearest` at whole-number zooms, and becomes `Linear` where a
pixel is wider than a texel.

`Linear`, `Nearest` and the mipmaps are sampler state (`gpu_sampler_state`:
`GL_LINEAR`, `GL_NEAREST`, `GL_LINEAR_MIPMAP_LINEAR`, a maximum LOD).
`PixelArt` has no such flag: the fragment shader moves the coordinate
(`pixel_art_uv()` in `src/imgui/shaders/geometry.frag.glsl`, and
`genie_filtered()` for sprite shaders in
`src/render/sprite_shader_prelude.cpp`), then reads through a linear sampler.

There is no anisotropic filtering: its reads spread along the ground beyond
what the padding of an atlas allows for, and differ between drivers. Strongly
tilted ground is a little softer for it.

## Who decides

The component that draws (`SpriteComponent`, `TilemapComponent`,
`ParticleEmitterComponent`), layer, project (`render.texture_filter`), atlas
(`.meta` `"filter"`): the first that is not `Inherit`/`Auto`. It is not a
field of the object: what an object looks like belongs to its components, and
two of them may differ.
`scene_walk::filter_of()` resolves all but the atlas and calls
`frame_builder::set_filter()`; an atlas's own filter and mipmap count are
registered per texture (`set_texture_filter()`, `sampling_of()`).

**A filter does not split a batch.** A draw has a table of 16 textures, each
with a sampler (`geometry_list::samplers`); a texture drawn with two filters
is in it twice. `PixelArt` is one bit of the vertex, among those that hold a
glyph's text style. A sprite shader has no table, so its quads share a draw
only with those of the same sampler.

The auxiliary pass and the shadow stamps use the registered filter on the
full-size image; `PixelArt` is `Nearest` there.

## Mipmaps

The renderers generate up to `kMaxMipLevels` (6) for every texture loaded from
a file, after its last band is uploaded. Generated, not baked: nothing to
store or download, and box filtering is what both APIs offer.

An atlas limits how many are read. The toolchain
(`src/toolchains/texture_atlas_toolchain.cpp`) bakes `mip_levels`; for n
levels every image has at least 2^n pixels of extruded border and its cell is
aligned to 2^n, so that no texel of mipmap n mixes two images. The
sampler's maximum LOD stops there.
`"mipmaps"` in the `.meta` says how many, and raises the padding. Left out,
there are none, whatever the padding: reading them costs time (about a quarter
of a frame on a software renderer), and an atlas that is never drawn small
gains nothing. Such an atlas keeps its layout.

Transparent texels take the colour of the visible ones beside them, alpha
unchanged: blending and averaging would otherwise pull edges towards the
black that image editors leave there.

## Known limits

Edges of quads are not antialiased (there is no multisampling): an image
opaque up to its border has a hard outline, and two tiles of different
colours a hard line between them.

## Tests

`src/render/tests/test_texture_filtering.cpp` measures flicker on both
backends: the camera creeps by a few hundredths of a pixel over hard noise,
in perspective, isometric and minified views, and `Nearest` must jump while
`PixelArt` fades. Resolution order:
`test_genie_ui_renderer_deferred.cpp`; packing:
`test_texture_atlas_toolchain.cpp`.
