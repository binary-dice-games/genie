// MIT License © 2026 Binary Dice Games
/// @file sketch_element.cpp
/// @brief Registers SketchElement and implements its field codecs
///        (spec/32_sketch_layer/DESIGN.md section 3.2).
#include "src/scene/sketch_element.hpp"

#include "src/scripting/script_attributes.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr key_t kKindKeys[] = {"Freehand"_key, "Line"_key, "Arrow"_key, "Rectangle"_key, "Ellipse"_key,
    "Polygon"_key, "CellShape"_key, "Text"_key, "Symbol"_key};

vec2 read_vec2(const sketch_element& e, key_t key) {
  auto* f = e.findField<std::vector<float>>(key);
  if (!f || f->size() < 2)
    return {};
  return {(*f)[0], (*f)[1]};
}

void write_vec2(sketch_element& e, key_t key, vec2 v) {
  e[key] = std::vector<float>{v.x, v.y};
}

color4 read_color(const sketch_element& e, key_t key, color4 fallback) {
  auto* f = e.findField<std::vector<float>>(key);
  if (!f || f->size() < 4)
    return fallback;
  return {(*f)[0], (*f)[1], (*f)[2], (*f)[3]};
}

bool truncate(std::string& s, std::size_t max) {
  if (s.size() <= max)
    return false;
  s.resize(max);
  return true;
}

} // namespace

sketch_kind sketch_element::kind() const {
  key_t k = get_as<key_t>("kind"_key, "Rectangle"_key);
  for (std::size_t i = 0; i < std::size(kKindKeys); ++i)
    if (kKindKeys[i].id == k.id)
      return static_cast<sketch_kind>(i);
  return sketch_kind::Rectangle;
}

void sketch_element::set_kind(sketch_kind k) {
  (*this)["kind"_key] = kKindKeys[static_cast<std::size_t>(k)];
}

vec2 sketch_element::origin() const {
  return read_vec2(*this, "origin"_key);
}
void sketch_element::set_origin(vec2 v) {
  write_vec2(*this, "origin"_key, v);
}
vec2 sketch_element::size() const {
  return read_vec2(*this, "size"_key);
}
void sketch_element::set_size(vec2 v) {
  write_vec2(*this, "size"_key, v);
}

std::vector<vec2> sketch_element::points() const {
  std::vector<vec2> out;
  auto* f = findField<std::vector<float>>("points"_key);
  if (!f)
    return out;
  out.reserve(f->size() / 2);
  for (std::size_t i = 0; i + 1 < f->size(); i += 2)
    out.push_back({(*f)[i], (*f)[i + 1]});
  return out;
}

void sketch_element::set_points(const std::vector<vec2>& pts) {
  std::vector<float> flat;
  std::size_t n = std::min(pts.size(), sketch_limits::kMaxPoints);
  flat.reserve(n * 2);
  for (std::size_t i = 0; i < n; ++i) {
    flat.push_back(pts[i].x);
    flat.push_back(pts[i].y);
  }
  (*this)["points"_key] = std::move(flat);
}

cell_set sketch_element::cells() const {
  auto* f = findField<std::vector<int32_t>>("cells"_key);
  return f ? decode_cells(*f) : cell_set{};
}

void sketch_element::set_cells(const cell_set& cells) {
  (*this)["cells"_key] = encode_cells(cells);
}

color4 sketch_element::stroke_color() const {
  return read_color(*this, "stroke_color"_key, {0.118f, 0.118f, 0.118f, 1.0f});
}
color4 sketch_element::fill_color() const {
  return read_color(*this, "fill_color"_key, {0.0f, 0.0f, 0.0f, 0.0f});
}
void sketch_element::set_stroke_color(const color4& c) {
  (*this)["stroke_color"_key] = std::vector<float>{c.r, c.g, c.b, c.a};
}
void sketch_element::set_fill_color(const color4& c) {
  (*this)["fill_color"_key] = std::vector<float>{c.r, c.g, c.b, c.a};
}

sketch_fill_style sketch_element::fill_style() const {
  key_t k = get_as<key_t>("fill_style"_key, "None"_key);
  if (k.id == "Solid"_key.id)
    return sketch_fill_style::Solid;
  if (k.id == "Hachure"_key.id)
    return sketch_fill_style::Hachure;
  if (k.id == "CrossHatch"_key.id)
    return sketch_fill_style::CrossHatch;
  return sketch_fill_style::None;
}

sketch_stroke_style sketch_element::stroke_style() const {
  key_t k = get_as<key_t>("stroke_style"_key, "Solid"_key);
  if (k.id == "Dashed"_key.id)
    return sketch_stroke_style::Dashed;
  if (k.id == "Dotted"_key.id)
    return sketch_stroke_style::Dotted;
  return sketch_stroke_style::Solid;
}

int sketch_element::roughness() const {
  key_t k = get_as<key_t>("roughness"_key, "Artist"_key);
  if (k.id == "Architect"_key.id)
    return 0;
  if (k.id == "Cartoonist"_key.id)
    return 2;
  return 1;
}

sketch_shape sketch_element::to_shape() const {
  sketch_shape s;
  s.kind = kind();
  s.origin = origin();
  s.angle = get_as<float>("angle"_key, 0.0f);
  s.size = size();
  s.points = points();
  s.closed = get_as<bool>("closed"_key, false);
  s.cell_size = std::max(0.001f, get_as<float>("cell_size"_key, 16.0f));
  if (s.kind == sketch_kind::CellShape) {
    s.cells = cells();
    s.angle = 0.0f;
  }
  return s;
}

bool sketch_element::clamp_limits() {
  bool changed = false;
  if (auto* f = findField<std::vector<float>>("points"_key); f && f->size() > sketch_limits::kMaxPoints * 2) {
    f->resize(sketch_limits::kMaxPoints * 2);
    changed = true;
  }
  if (cells().count() > sketch_limits::kMaxCells) {
    cell_set kept;
    std::size_t n = 0;
    for (const auto& run : cells().runs())
      for (int x = run.x0; x <= run.x1 && n < sketch_limits::kMaxCells; ++x, ++n)
        kept.set(x, run.y, true);
    set_cells(kept);
    changed = true;
  }
  auto clamp_string = [&](const char* name, std::size_t max) {
    key_t k{name};
    if (auto* f = findField<std::string>(k)) {
      std::string v = *f;
      if (truncate(v, max)) {
        (*this)[k] = std::move(v);
        changed = true;
      }
    }
  };
  clamp_string("text", sketch_limits::kMaxText);
  clamp_string("name", sketch_limits::kMaxName);
  clamp_string("description", sketch_limits::kMaxDescription);
  clamp_string("notes", sketch_limits::kMaxDescription);
  return changed;
}

std::vector<int32_t> encode_cells(const cell_set& cells) {
  std::vector<int32_t> out;
  for (const auto& c : cells.chunks()) {
    out.push_back(c.cx);
    out.push_back(c.cy);
    for (int k = 0; k < 8; ++k)
      out.push_back(static_cast<int32_t>(static_cast<uint32_t>(c.rows[2 * k]) |
                                         (static_cast<uint32_t>(c.rows[2 * k + 1]) << 16)));
  }
  return out;
}

cell_set decode_cells(const std::vector<int32_t>& values) {
  cell_set out;
  for (std::size_t i = 0; i + 10 <= values.size(); i += 10) {
    cell_chunk_data d;
    d.cx = values[i];
    d.cy = values[i + 1];
    for (int k = 0; k < 8; ++k) {
      auto w = static_cast<uint32_t>(values[i + 2 + k]);
      d.rows[2 * k] = static_cast<uint16_t>(w & 0xffffu);
      d.rows[2 * k + 1] = static_cast<uint16_t>(w >> 16);
    }
    out.set_chunk(d);
  }
  return out;
}

void register_sketch_element() {
  auto proto = dynamic_ptr{"SketchElement"_rkey, {}};
  const char* cat_shape = "Shape";
  const char* cat_style = "Style";
  const char* cat_meaning = "Meaning";

  proto->addField("id"_rkey, field{int32_t{0}, attr<DisplayName>("Id"),
                                  attr<Description>("Stable id, unique and never reused within its sketch layer."),
                                  attr<Category>("Identity"), attr<ScriptReadOnly>()});
  proto->addField("order"_rkey, field{int32_t{0}, attr<DisplayName>("Order"),
                                     attr<Description>("Draw order inside the sketch; lower draws first."),
                                     attr<Category>("Identity")});
  proto->addField("group"_rkey, field{int32_t{0}, attr<DisplayName>("Group"),
                                     attr<Description>("Flat group tag; elements sharing a non-zero value move together."),
                                     attr<Category>("Identity")});
  proto->addField("kind"_rkey,
      field{"Rectangle"_rkey, attr<DisplayName>("Kind"), attr<Description>("What this element is."),
          attr<Enum>(Enum::table{{"Freehand", 0}, {"Line", 1}, {"Arrow", 2}, {"Rectangle", 3}, {"Ellipse", 4},
              {"Polygon", 5}, {"CellShape", 6}, {"Text", 7}, {"Symbol", 8}}),
          attr<Category>(cat_shape)});
  proto->addField("origin"_rkey, field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Origin"),
                                      attr<Description>("World position (rotation pivot; cell (0,0) corner for a CellShape)."),
                                      attr<Category>(cat_shape)});
  proto->addField("angle"_rkey, field{0.0f, attr<DisplayName>("Angle"),
                                     attr<Description>("Rotation in radians about the origin. Unused by CellShape."),
                                     attr<Category>(cat_shape)});
  proto->addField("size"_rkey, field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Size"),
                                    attr<Description>("Local box size for Rectangle, Ellipse, Text and Symbol."),
                                    attr<Category>(cat_shape)});
  proto->addField("points"_rkey, field{std::vector<float>{}, attr<DisplayName>("Points"),
                                      attr<Description>("Flat [x0, y0, x1, y1, ...] local to the origin (Freehand, Line, Arrow, Polygon)."),
                                      attr<Category>(cat_shape), attr<Hidden>()});
  proto->addField("closed"_rkey, field{false, attr<DisplayName>("Closed"),
                                      attr<Description>("A Freehand stroke closed into an area (Polygon is always closed)."),
                                      attr<Category>(cat_shape)});
  proto->addField("cell_size"_rkey, field{16.0f, attr<DisplayName>("Cell Size"),
                                         attr<Description>("World size of one cell of a CellShape."),
                                         attr<Range>(1.0, 1024.0), attr<Category>(cat_shape)});
  proto->addField("cells"_rkey, field{std::vector<int32_t>{}, attr<DisplayName>("Cells"),
                                     attr<Description>("Painted cells of a CellShape in 16x16 chunks: [cx, cy, 8 packed words] each."),
                                     attr<Category>(cat_shape), attr<Hidden>(), attr<ScriptReadOnly>()});
  proto->addField("corners"_rkey,
      field{"Sharp"_rkey, attr<DisplayName>("Corners"),
          attr<Description>("CellShape outline: \"Sharp\" or \"Rounded\" (drawing only; geometry stays cell-exact)."),
          attr<Enum>(Enum::table{{"Sharp", 0}, {"Rounded", 1}}), attr<Category>(cat_shape)});

  proto->addField("stroke_color"_rkey, field{std::vector<float>{0.118f, 0.118f, 0.118f, 1.0f},
                                            attr<DisplayName>("Stroke Color"),
                                            attr<Description>("Outline, line, ink, text and symbol tint color (RGBA)."),
                                            attr<Category>(cat_style)});
  proto->addField("fill_color"_rkey, field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.0f},
                                          attr<DisplayName>("Fill Color"),
                                          attr<Description>("Area fill color (RGBA)."), attr<Category>(cat_style)});
  proto->addField("fill_style"_rkey,
      field{"None"_rkey, attr<DisplayName>("Fill Style"), attr<Description>("How an area is filled."),
          attr<Enum>(Enum::table{{"None", 0}, {"Solid", 1}, {"Hachure", 2}, {"CrossHatch", 3}}),
          attr<Category>(cat_style)});
  proto->addField("stroke_width"_rkey, field{2.0f, attr<DisplayName>("Stroke Width"),
                                            attr<Description>("Line width in world units (drawn at least 1 px)."),
                                            attr<Range>(0.1, 64.0), attr<Category>(cat_style)});
  proto->addField("stroke_style"_rkey,
      field{"Solid"_rkey, attr<DisplayName>("Stroke Style"), attr<Description>("Solid, dashed or dotted line."),
          attr<Enum>(Enum::table{{"Solid", 0}, {"Dashed", 1}, {"Dotted", 2}}), attr<Category>(cat_style)});
  proto->addField("roughness"_rkey,
      field{"Artist"_rkey, attr<DisplayName>("Roughness"),
          attr<Description>("Hand-drawn look: Architect (clean), Artist, Cartoonist (wobbly)."),
          attr<Enum>(Enum::table{{"Architect", 0}, {"Artist", 1}, {"Cartoonist", 2}}), attr<Category>(cat_style)});
  proto->addField("opacity"_rkey, field{1.0f, attr<DisplayName>("Opacity"), attr<Range>(0.0, 1.0),
                                       attr<Description>("Element opacity."), attr<Category>(cat_style)});
  proto->addField("seed"_rkey, field{int32_t{1}, attr<DisplayName>("Seed"),
                                    attr<Description>("Fixes the hand-drawn jitter; set once at creation."),
                                    attr<Category>(cat_style)});

  proto->addField("text"_rkey, field{std::string{}, attr<DisplayName>("Text"),
                                    attr<Description>("Text of a Text element (max 500 characters)."),
                                    attr<Category>("Text")});
  proto->addField("font_size"_rkey, field{20.0f, attr<DisplayName>("Font Size"),
                                         attr<Description>("Text height in world units."), attr<Category>("Text")});
  proto->addField("symbol"_rkey, field{std::string{}, attr<DisplayName>("Symbol"),
                                      attr<Description>("Library id (lib:tree) or project path of the SVG a Symbol element shows."),
                                      attr<Category>("Symbol")});
  proto->addField("tint"_rkey, field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.0f}, attr<DisplayName>("Tint"),
                                    attr<Description>("Recolors a Symbol; alpha 0 keeps the SVG's own colors."),
                                    attr<Category>("Symbol")});

  proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name"),
                                    attr<Description>("Short label the user refers to this element by (max 80 characters)."),
                                    attr<Category>(cat_meaning)});
  proto->addField("description"_rkey, field{std::string{}, attr<DisplayName>("Description"),
                                           attr<Description>("What this is and what it is for, written for someone who cannot see it (max 2000)."),
                                           attr<Category>(cat_meaning)});
  proto->addField("tags"_rkey, field{std::string{}, attr<DisplayName>("Tags"),
                                    attr<Description>("Comma-separated classification tags."),
                                    attr<Category>(cat_meaning)});
  proto->addField("role"_rkey, field{std::string{}, attr<DisplayName>("Role"),
                                    attr<Description>("Semantic role in the level: spawn_point, goal, zone, wall, water, ..."),
                                    attr<Category>(cat_meaning)});
  proto->addField("notes"_rkey, field{std::string{}, attr<DisplayName>("Notes"),
                                     attr<Description>("Guidance for whoever builds from this sketch (max 2000)."),
                                     attr<Category>(cat_meaning)});
  proto->addField("show_label"_rkey, field{false, attr<DisplayName>("Show Label"),
                                          attr<Description>("Draw the name next to the element."),
                                          attr<Category>(cat_meaning)});

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sketch Element"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("One drawn element of a sketch layer (shape, style and meaning for the agent)."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<sketch_element>("genie"_key, "SketchElement"_key));
}

} // namespace bdg::genie
