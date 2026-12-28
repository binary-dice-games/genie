# genie editor icons

`bone.png` is genie's own drawing (Material Symbols has no bone), so it is not
listed in `icons.json`. The `ui_*.png` icons of the Create > UI menu are also
genie's own, drawn by `tools/icons/draw_ui_icons.py`, and so are the
`tile_face_*.png` cubes of the Tiles panel's face selector
(`tools/icons/draw_tile_face_icons.py`), as is `snap.png`, a magnet over a grid
(`tools/icons/draw_snap_icon.py`).

Icons for genie's editor UI (see `spec/21_editor_ux/DESIGN.md` section 9).
All are [Material Symbols](https://fonts.google.com/icons) (Apache License
2.0), style **Outlined**, weight 400, fill 0, optical size 48, rendered white
on a transparent background at 64x64 -- the same style as wish's own
built-in icons (`extern/wish/resources/README.md`), so wish tints both alike.

`icons.json` maps each file stem to its Material Symbols name. Regenerate
with `tools/icons/fetch_icons.py` (needs network and `pip install cairosvg`)
after editing it; the PNGs are committed, so a build needs neither.

The PNGs are embedded into the genie binary at build time
(`cmake/bundle2header.cmake`) and written into every session's sandbox at
`genie/icons/<stem>.png` (`genie::install_editor_icons()`).
