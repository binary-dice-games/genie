// MIT License © 2026 Binary Dice Games
/**
 * @file curve_editor_element.hpp
 * @brief Registers "CurveEditor" as a wish UI element -- a drag-editable
 *        keyframe-curve widget, parent "Element" in the "wish" bison
 *        namespace (milestone (g), `spec/19_particles/DESIGN.md`).
 */
#pragma once

namespace bdg::genie {

/**
 * @brief Register `CurveEditor` as `"CurveEditor"` in the `"wish"` bison
 *        namespace, with parent `"Element"_key` -- mirrors
 *        `register_viewport()`'s exact reasoning (`src/ui/viewport.hpp`)
 *        for why this must be a `"wish"`-namespace class, not a
 *        `"genie"`-namespace one.
 *
 * The Inspector (`src/editor/inspector_window.cpp`) stamps one `CurveEditor`
 * per bison field tagged with a `ParticleCurve` attribute (currently
 * `particle_emitter_component::"frame_curve"`/`"tint_curve"`), populating
 * its fields from that attribute and the field's current value. Rendered
 * and driven (mouse-drag keyframe editing) by `render_curve_editor()`
 * (`src/imgui/genie_ui_renderer.cpp`), wired into `app/main.cpp`'s
 * `render_fn_map` alongside `render_viewport()`.
 *
 * Fields (beyond those inherited from `Element`):
 *  - `"keyframes"` (`std::vector<float>`) -- working copy of the bound
 *    curve field's raw floats; also the field `render_curve_editor()`
 *    live-writes into during a drag for immediate visual feedback.
 *  - `"value_components"` (`int32_t`) -- value channels per keyframe,
 *    excluding time (1 for `"frame_curve"`, 4 for `"tint_curve"`).
 *  - `"stride"` (`int32_t`) -- floats per keyframe, `1 + value_components`.
 *  - `"interpolation"` (`key_t`, `"Linear"_key`/`"Step"_key`) -- purely a
 *    rendering hint (how connecting segments are drawn); matches how the
 *    bound curve is actually evaluated at runtime (`particle_manager.cpp`).
 *  - `"domain_max"`/`"value_min"`/`"value_max"` (`float`) -- the widget's
 *    visible plot bounds, copied from the field's `ParticleCurve` attribute.
 *  - `"target_component_class"` (`key_t`), `"target_field"` (`key_t`) --
 *    the commit target's structural address. No target object id is
 *    carried -- `render_curve_editor()`'s drag state captures the live
 *    selection at drag-begin instead, mirroring `gizmo_drag_state::target`.
 *  - `"over_life"` (`bool`) -- the time axis is a particle's life, and is
 *    labelled birth and death instead of seconds.
 *  - `"width"`/`"height"` (`float`, default `240`/`120`) -- plot area size;
 *    a negative width fills the column. The time axis, and for four channels
 *    the colours they give, are drawn below it.
 *  - `"label"` (`std::string`) -- the curve's name, for the tooltip: the
 *    Inspector has it in the row's caption.
 *
 * Must be called after `wish::registry::register_all()`, same requirement
 * as `register_viewport()`. Safe to call more than once (see
 * `register_asset()`).
 */
void register_curve_editor_element();

} // namespace bdg::genie
