# Texture filtering

How an image looks when its pixels do not line up with the screen's: in a
perspective or isometric view, rotated, or at a zoom that is not a whole
number.

| Filter | Look | Use it for |
|---|---|---|
| `Nearest` | Whole image pixels, nothing blended. Flickers and shows uneven pixels as soon as the image is tilted, turned or moves by part of a pixel. | Pixel-perfect UI, top-down games at whole-number zooms. |
| `Linear` | Smooth: pixels blend into their neighbours. | Painted or high-resolution art. |
| `PixelArt` | Hard-edged image pixels whose edges are blended over one screen pixel. The same picture as `Nearest` at whole-number zooms, steady everywhere else. | Pixel art in perspective or isometric views, or that zooms, rotates or scrolls smoothly. |

`Linear` and `PixelArt` read mipmaps (halved copies of the image) where it is
drawn smaller than it is, so distant ground does not shimmer. `Nearest` never
does.

## Choosing it

The first of these that says something decides:

1. The **component** that draws the image: **Texture Filter**
   (`texture_filter`) of a Sprite, Tilemap or Particle Emitter Component.
   Default `Inherit`. Animated sprites and videos use their Sprite
   Component's. Children do not inherit it.
2. The **layer**: its **Texture Filter** (`texture_filter`). Default `Inherit`.
3. The **project**: `render.texture_filter` in `genie.json` or the project's
   settings. Default `Auto`.
4. The **atlas**: `"filter"` in its `.meta`: `"linear"` (default),
   `"nearest"` or `"pixel_art"`.

For example, a smooth scene under a pixel-perfect HUD:

```json
"settings": { "render": { "texture_filter": "Linear" } }
```

and **Texture Filter** = `Nearest` on the HUD layer. The demo project uses
`PixelArt` with `Nearest` HUD layers. Scripts can change the fields while the
game runs. Text has its own rules and ignores all of this.

## Mipmaps and padding

A pixel of the n-th mipmap covers 2^n pixels of the atlas page, so images
need that much padding between them or they bleed into each other. An atlas's
`.meta` says how many mipmaps may be used:

- `"mipmaps": 3` (0 to 6) raises the padding to 8 pixels (2^3).
- Without it, there are as many as `"padding"` allows: 1 for 2 pixels, 2 for
  4, 3 for 8. The default padding of 1 allows none.

Each level covers a further halving: with 3, images stay steady down to an
eighth of their size. Give the ground of a perspective scene 3; sprites that
are never drawn much smaller than they are need none. More padding makes
larger pages, and mipmaps take a third more video memory. Both settings are
also in the Inspector of the atlas.

## Limits

- Filtering blends pixels inside an image, not the outline of its quad. The
  edge of an image that is opaque up to its border, and the line between two
  tiles of different colours, still moves by whole screen pixels. Leave a
  transparent pixel around a sprite to have its outline blended.
- A sprite shader gets this through `genie_sprite_albedo()` and
  `genie_sprite_normal()`. `texture(albedo_tex, uv)` has no `PixelArt`
  edges and no limit on the mipmaps.
- Shadows cast by sprites are sampled as the atlas says, without mipmaps.
