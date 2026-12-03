# 37_animation_system — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; record each
step's result with a status tag. Steps 1-5 give a complete runtime, 6-9 the
editor, 10 the bone tool (which depends only on step 3 and the existing gizmo).

## 1. Animatable-field reflection, mesh color and object visibility

**Status: done, except** the screenshot test on the real backends (mesh color
and visibility are covered by a mock-renderer test). Hidden Hierarchy rows are
marked by the eye icon only, not grayed.

**Goal:** one definition of what can be animated, plus the two new fields.

**Deliverables:** `Animatable` / `NotAnimatable` attributes; `animatable_fields()`
and `write_animated_field()` (setter route, else write plus dirty-mark) in
`src/animation/animatable.*`; tags on the classes in DESIGN section 3;
`MeshComponent::"color"` multiplied with the material tint in the geometry pass; `Object::"visible"`
(DESIGN 3.1), honoured by sorting, culling, lights, shadows, particles, text and
picking, with the Inspector checkbox and Hierarchy eye toggle.

**Tests:** field lists for representative components and an `object` subclass;
excluded classes and attributes; setter route dirties culling and invalidates
asset caches; mesh color in a mock-renderer test and one screenshot test on
both backends. Visibility: a hidden parent hides its subtree and a child keeps
its own value; hidden objects are not drawn, lit by or picked, but still
simulate; toggles are undoable and survive save/load.

## 2. Model, sampling, `AnimationAsset` and toolchain

**Status: done**, with deviations (DESIGN "As built"). The baked output test
checks that only the `.anim` reaches `resources/`, which is what packages
ship.

**Goal:** author `.animation` JSON, bake it to a binary `.anim`, and load,
edit and sample it.

**Deliverables:** the four bison classes and their registration; JSON source
read/write; binary `.anim` read/write (magic and version);
`animation_asset` loading the binary only; editing methods (`add_animation`,
`remove_animation`, `rename_animation`, `set_key`, `remove_key`,
`remove_track`, `remove_group`); a revision counter; a sampling function; the
`animation` toolchain with validation and registration in
`builtin_toolchains`; the per-toolchain output version in the asset
processor's signature (update `spec/13_asset_toolchains/DESIGN.md`);
dependency collection and packaging entries.

**Tests:** exact JSON to binary to model round trip per value type;
deterministic source and baked output; each validation error; wrong magic,
version or truncated `.anim` fails the load; a toolchain version bump rebakes;
each interpolation mode; hold before/after; step-only types; loop wrap;
dependencies and package build include the `.anim` and not the source.

## 3. `AnimationComponent`, binding and playback

**Status: done**, with deviations (DESIGN "As built"). Not tested: prefab
instances and play-mode Stop.

**Goal:** an animation plays on a hierarchy.

**Deliverables:** `animation_component`; `property_animation_manager` (context,
server special-case, tick order, clock reset, scene release); path binding with
rebind triggers and once-only warnings; `play`/`pause`/`resume`/`stop`/`seek`
and queries; start/end events; autoplay; `debug_step()`.

**Tests:** descendants and own object; once vs loop; negative speed; same asset
on a second hierarchy; partial hierarchy plays the rest and warns once;
duplicate sibling names; nested components; play before load; events; scene
save/load and prefab instances; play mode Stop restores.

## 4. Crossfade

**Status: done.**

**Goal:** smooth transitions (DESIGN 6.1).

**Deliverables:** two-source blending with rest values; `blend_time`.

**Tests:** midpoint values; property in only one source; shortest-arc angles;
step-only switch at 0.5; interrupted fade is continuous; `stop(restore)`.

## 5. Scripting, bindings and docs for the runtime

**Status: partly done.** Script access, the Python smoke test, `docs/animation.md`
and README are done. Missing: the demo character scene with `idle`, `run` and
`jump`.

**Goal:** games and hosts can drive it.

**Deliverables:** `Scriptable` members and `ScriptAlias("animation")`; script
stubs/docs; C ABI use through the generic bison calls; `docs/animation.md`;
README summary and documentation table row; a demo character scene with `idle`,
`run` and `jump` in `projects/demo` (and `tools/demo_content`).

**Tests:** script test calling `obj.animation.play`; Python binding smoke test;
demo scene loads and screenshots on both backends.

## 6. Editor basics and preview session

**Status: done**, except restoring on component disable (no such flag) and an
asset thumbnail.

**Goal:** assets can be created, assigned and previewed.

**Deliverables:** Assets tile and Create entry; Inspector drop slot and
animation combo; `edit_animation_command` with merge; the preview session of
DESIGN 7.1 with all its restore points.

**Tests:** undo/redo rewrites the source and rebakes the `.anim`; originals restored by every listed
trigger; saving during preview writes originals; preview adds no history and no
prefab overrides.

## 7. Timeline element and Animation panel

**Status: done**, order changed (after step 8's core), with deviations (DESIGN
"As built"; panel redesigned as icon toolbar plus self-drawn timeline).
Missing: the automation screenshot of the panel.

**Goal:** the timeline of DESIGN section 7.

**Deliverables:** the `Timeline` element and its renderer; `animation_window`
in the default dock layout (bump the layout version) and View menu; animation,
track, group and key operations; scrubbing and preview playback; retarget.

**Tests:** panel contents follow selection and pinning; each operation produces
the expected asset change and one undo step; timeline gesture tests like the
tile tool's; automation screenshot of the panel.

## 8. Record mode

**Status: done**, except the red tint. Not tested: multi-selection and curve
edits.

**Goal:** edits become keys (DESIGN 7.2).

**Deliverables:** field-edit reporting on `editor_command`; interception in
`editor_manager::execute()`; auto frame-0 key; override tracking suppressed;
locked-layer and MCP refusal; banner.

**Tests:** Inspector edit, gizmo move/rotate/scale, multi-selection and curve
edit each key correctly; edits outside the subtree are normal; undo reverts the
key and the on-screen value; stop restores originals; structural edits rebind.

## 9. Editor docs

**Status: done.**

**Goal:** the editor workflow is documented.

**Deliverables:** editor section in `docs/animation.md`; update
`spec/09_editor/DESIGN.md` and `spec/21_editor_ux/DESIGN.md`.

**Tests:** none (documentation).

## 10. Bone tool

**Status: done** (key `Y`). Not tested: IK, Alt and Ctrl drags in the
viewport (the solvers are unit tested), parallax layers and locks.

**Goal:** DESIGN section 8.

**Deliverables:** pure solver functions (aim, two-bone IK) in `src/math`;
`transform_tool::bone` with toolbar, menu, icon and `B` shortcut (confirm no
conflict with the Scene view's tools); overlay, picking and drags honouring
parallax layers and locks; one undo step per drag; docs.

**Tests:** solvers with rotated, non-uniformly scaled and mirrored ancestors,
unreachable and zero-length cases, angle continuity; drag tests for each row of
the table; recording a bone drag produces rotation keys.

## Completion criteria

- All tests above pass on `sdl3_gl` and `sdl3_gpu`; the `wasm` preset builds.
- A character can be animated from scratch in the editor (record, retime,
  delete, undo), and the same `.anim` drives a second character in game mode
  with crossfades.
- `README.md`, `docs/animation.md`, `spec/INDEX.md` and the related designs are
  current.
