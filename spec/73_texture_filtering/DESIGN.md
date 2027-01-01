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

`Linear` and `PixelArt` read mipmaps when minified. Tilted ground has a
stretched footprint, so up to four places along it are averaged
(`places_to_read()` in `src/imgui/shaders/texture_slots.glsl`;
`genie_filtered()` is its copy for sprite shaders in
`src/render/sprite_shader_prelude.cpp`). The shader does this rather than the
sampler's anisotropy: drivers choose mipmaps and sample places differently,
and neither may leave the image's padding.

## Who decides

The component that draws (`SpriteComponent`, `TilemapComponent`,
`ParticleEmitterComponent`), layer, project (`render.texture_filter`), atlas
(`.meta` `"filter"`): the first that is not `Inherit`/`Auto`. It is not a
field of the object: what an object looks like belongs to its components, and
two of them may differ.
`scene_walk::filter_of()` resolves all but the atlas and calls
`frame_builder::set_filter()`; an atlas's own filter and mipmap count are
registered per texture (`set_texture_filter()`, `sampling_of()`).

**The filter is in the vertices.** A quad's filter and mipmap limit take the
six bits of `packed_vertex` that hold the text style of a glyph, which a
sprite does not have. A change of filter therefore does not split a batch, and
the vertex does not grow. `places_to_read()` works out where to read once per
pixel; `Nearest` reads the texel's centre, which a linear sampler returns
unblended.

**Nobody pays for what they do not use.** A texture is bound with the cheapest
sampler that serves its quads in the draw (`geometry_list::samplers`):
nearest, linear, or linear with mipmaps. Where that alone gives the result
(only `Nearest`, or `Linear` without mipmaps) the plain geometry shader draws;
`geometry_run::filters` selects the variant with the code above
(`TEXTURE_FILTERS`). On a GPU the difference is small, but a software renderer
runs all 16 branches of the texture table: one shader with one mipmapped
sampler cost 5-6 ms per 720p frame even where every quad was nearest.

Sprite shaders are drawn in their own runs, one filter each.

The auxiliary pass and the shadow stamps use the registered filter on the
full-size image; `PixelArt` is `Nearest` there.

## Mipmaps

The renderers generate up to `kMaxMipLevels` (6) for every texture loaded from
a file, after its last band is uploaded. Generated, not baked: nothing to
store or download, and box filtering is what both APIs offer.

An atlas limits how many are read. The toolchain
(`src/toolchains/texture_atlas_toolchain.cpp`) bakes `mip_levels`; for n
levels every image has at least 2^n pixels of extruded border and its cell is
aligned to 2^n, so that no texel of mipmap n mixes two images. The shader
clamps to that level and keeps its four places within that border.
`"mipmaps"` in the `.meta` raises the padding; left out, the padding says how
many there are, so existing atlases keep their layout unless padding allows
mipmaps, and only alignment changes.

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
