// MIT License © 2026 Binary Dice Games
/// @file sketch_draw.cpp
/// @brief Element -> draw primitives (spec/32_sketch_layer/DESIGN.md 5.1).
#include "src/scene/sketch_draw.hpp"

#include "src/sketch/sketch_symbols.hpp"
#include "src/sketch/svg_shapes.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

sketch_style sketch_element_style(const sketch_element& e) {
  sketch_style st;
  st.stroke_color = e.stroke_color();
  st.fill_color = e.fill_color();
  st.fill_style = static_cast<int>(e.fill_style());
  st.stroke_width = std::max(0.1f, e.get_as<float>("stroke_width"_key, 2.0f));
  st.stroke_style = static_cast<int>(e.stroke_style());
  st.roughness = e.roughness();
  st.opacity = std::clamp(e.get_as<float>("opacity"_key, 1.0f), 0.0f, 1.0f);
  st.seed = e.get_as<int32_t>("seed"_key, 1);
  st.rounded_corners = e.get_as<key_t>("corners"_key, "Sharp"_key).id == "Rounded"_key.id;
  st.text = e.get_as<std::string>("text"_key, std::string{});
  st.font_size = std::max(1.0f, e.get_as<float>("font_size"_key, 20.0f));
  return st;
}

void build_element_primitives(const sketch_element& e, std::vector<sketch_prim>& out) {
  sketch_shape shape = e.to_shape();
  sketch_style st = sketch_element_style(e);
  if (shape.kind == sketch_kind::Symbol) {
    const svg_document* doc = sketch_symbol_document(e.get_as<std::string>("symbol"_key, std::string{}));
    if (doc) {
      svg_placement pl;
      pl.origin = shape.origin;
      pl.size = shape.size;
      pl.angle = shape.angle;
      pl.roughness = st.roughness;
      pl.seed = st.seed;
      pl.opacity = st.opacity;
      auto* tint = e.findField<std::vector<float>>("tint"_key);
      if (tint && tint->size() >= 4)
        pl.tint = {(*tint)[0], (*tint)[1], (*tint)[2], (*tint)[3]};
      // The element's own stroke color recolors a monochrome symbol unless a
      // dedicated tint is set.
      if (pl.tint.a <= 0.0f)
        pl.tint = st.stroke_color;
      pl.stroke_scale = std::max(0.1f, st.stroke_width / 2.0f) * (shape.size.x / std::max(1.0f, doc->width));
      build_svg_primitives(*doc, pl, out);
    } else {
      st.symbol_missing = true;
      build_sketch_primitives(shape, st, out);
    }
  } else {
    build_sketch_primitives(shape, st, out);
  }
  if (e.get_as<bool>("show_label"_key, false)) {
    std::string name = e.name();
    if (!name.empty()) {
      rect b = shape_bounds(shape);
      sketch_prim p;
      p.type = sketch_prim::kind::Text;
      p.points = {{b.min.x, b.min.y - 22.0f}};
      p.color = st.stroke_color;
      p.color.a *= st.opacity;
      p.text = std::move(name);
      p.font_size = 16.0f;
      out.push_back(std::move(p));
    }
  }
}

} // namespace bdg::genie
