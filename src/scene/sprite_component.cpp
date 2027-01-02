// MIT License © 2026 Binary Dice Games
/// @file sprite_component.cpp
/// @brief Registers the SpriteComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/sprite_component.hpp"
#include "src/animation/animatable.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/shader_bindings.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/nested_data.hpp"
#include "src/scene/object.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

int sprite_component::cell_count() const {
  if (uses_pieces())
    return static_cast<int>(pieces().size());
  return static_cast<int>(grid_cols()) * static_cast<int>(grid_rows());
}

// ── Draw modes and fill ─────────────────────────────────────────────────────

namespace {

mesh_draw_mode draw_mode_of(key_t k) {
  return k.id == "Sliced"_key.id ? mesh_draw_mode::sliced
      : k.id == "Tiled"_key.id   ? mesh_draw_mode::tiled
                                 : mesh_draw_mode::simple;
}

slice_span span_of(key_t k) {
  return k.id == "Tile"_key.id ? slice_span::tile : k.id == "Hidden"_key.id ? slice_span::hidden : slice_span::stretch;
}

fill_method fill_of(key_t k) {
  return k.id == "Horizontal"_key.id ? fill_method::horizontal
      : k.id == "Vertical"_key.id    ? fill_method::vertical
      : k.id == "Radial90"_key.id    ? fill_method::radial90
      : k.id == "Radial180"_key.id   ? fill_method::radial180
      : k.id == "Radial360"_key.id   ? fill_method::radial360
                                     : fill_method::none;
}

fill_origin origin_of(key_t k) {
  return k.id == "Right"_key.id      ? fill_origin::right
      : k.id == "Top"_key.id         ? fill_origin::top
      : k.id == "Bottom"_key.id      ? fill_origin::bottom
      : k.id == "TopLeft"_key.id     ? fill_origin::top_left
      : k.id == "TopRight"_key.id    ? fill_origin::top_right
      : k.id == "BottomLeft"_key.id  ? fill_origin::bottom_left
      : k.id == "BottomRight"_key.id ? fill_origin::bottom_right
                                     : fill_origin::left;
}

} // namespace

bool sprite_component::uses_pieces() const {
  const key_t mode = cached_field_or<key_t>(*this, draw_mode_field_, key_t{"draw_mode"}, key_t{"Simple"});
  if (mode.id != "Simple"_key.id)
    return true;
  const key_t fill = cached_field_or<key_t>(*this, fill_method_field_, key_t{"fill_method"}, key_t{"None"});
  return fill.id != "None"_key.id;
}

mesh_slice_params sprite_component::slice_params() const {
  mesh_slice_params m;
  m.mode = draw_mode_of(cached_field_or<key_t>(*this, draw_mode_field_, key_t{"draw_mode"}, key_t{"Simple"}));
  m.width = width();
  m.height = height();
  m.pivot = pivot();
  m.grid_cols = grid_cols();
  m.grid_rows = grid_rows();
  if (extras_)
    m.border = extras_->image_border;
  if (const field* f = findField("border"_key); f && f->is<std::vector<float>>()) {
    const auto& v = f->as<std::vector<float>>();
    if (v.size() == 4 && (v[0] > 0.0f || v[1] > 0.0f || v[2] > 0.0f || v[3] > 0.0f))
      for (size_t i = 0; i < 4; ++i)
        m.border[i] = std::max(0.0f, v[i]);
  }
  m.border_scale = get_as<float>("border_scale"_key, 1.0f);
  m.center = span_of(get_as<key_t>("center"_key, "Stretch"_key));
  m.edges = span_of(get_as<key_t>("edges"_key, "Stretch"_key));
  m.image_size = image_pixel_size_;
  m.fill = fill_of(cached_field_or<key_t>(*this, fill_method_field_, key_t{"fill_method"}, key_t{"None"}));
  m.origin = origin_of(get_as<key_t>("fill_origin"_key, "Left"_key));
  m.amount = get_as<float>("fill_amount"_key, 1.0f);
  m.clockwise = get_as<bool>("fill_clockwise"_key, true);
  return m;
}

const std::vector<mesh_piece>& sprite_component::pieces() const {
  mesh_slice_params m = slice_params();
  extras& x = ensure_extras();
  if (!x.pieces_params || !(*x.pieces_params == m)) {
    x.pieces = build_mesh_pieces(m);
    x.pieces_params = m;
  }
  return x.pieces;
}

void sprite_component::set_image_metrics(vec2 pixel_size, std::array<float, 4> border) {
  const bool resized = sizes_from_image() && !(image_pixel_size_ == pixel_size);
  image_pixel_size_ = pixel_size;
  if (resized)
    mark_owner_dirty();
  if (extras_ || border != std::array<float, 4>{})
    ensure_extras().image_border = border;
}

int sprite_component::set_box(float width, float height, vec2 pivot) {
  int changed = 0;
  // A box given from outside is the size, whatever image is shown.
  if (sizes_from_image()) {
    *ensured_field(*this, size_mode_field_, "size_mode"_key) = "Manual"_key;
    ++changed;
  }
  field* w = ensured_field(*this, width_field_, "width"_key);
  field* h = ensured_field(*this, height_field_, "height"_key);
  if (w->get_as<float>() != width) {
    *w = width;
    ++changed;
  }
  if (h->get_as<float>() != height) {
    *h = height;
    ++changed;
  }
  const vec2 before = field_pivot();
  if (before.x != pivot.x || before.y != pivot.y) {
    *ensured_field(*this, pivot_field_, "pivot"_key) = std::vector<float>{pivot.x, pivot.y};
    ++changed;
  }
  if (changed) {
    refresh_pieces();
    mark_owner_dirty();
  }
  return changed;
}

void sprite_component::refresh_pieces() {
  if (!uses_pieces()) {
    if (extras_ && extras_->pieces_params) {
      extras_->pieces.clear();
      extras_->pieces_params.reset();
      mark_owner_dirty();
    }
    return;
  }
  const extras& x = ensure_extras();
  const std::vector<mesh_piece> before = x.pieces;
  const bool had = x.pieces_params.has_value();
  const std::vector<mesh_piece>& now = pieces();
  bool changed = !had || before.size() != now.size();
  for (size_t i = 0; !changed && i < now.size(); ++i) {
    const rect a = before[i].bounds();
    const rect b = now[i].bounds();
    changed = !(a.min == b.min) || !(a.max == b.max);
  }
  if (changed)
    mark_owner_dirty();
}

mesh_piece sprite_component::cell_piece(int cell_index) const {
  if (uses_pieces()) {
    const auto& all = pieces();
    if (cell_index < 0 || static_cast<size_t>(cell_index) >= all.size())
      return mesh_piece{};
    return all[static_cast<size_t>(cell_index)];
  }
  const rect r = local_cell_rect(cell_index);
  const int32_t cols = std::max<int32_t>(1, grid_cols());
  const int32_t rows = std::max<int32_t>(1, grid_rows());
  const float u0 = static_cast<float>(cell_index % cols) / static_cast<float>(cols);
  const float v0 = static_cast<float>(cell_index / cols) / static_cast<float>(rows);
  const float u1 = u0 + 1.0f / static_cast<float>(cols);
  const float v1 = v0 + 1.0f / static_cast<float>(rows);
  mesh_piece q;
  q.p = {r.min, vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}};
  q.uv = {vec2{u0, v0}, vec2{u1, v0}, vec2{u1, v1}, vec2{u0, v1}};
  return q;
}

rect sprite_component::local_cell_rect(int cell_index) const {
  if (uses_pieces()) {
    const auto& all = pieces();
    if (cell_index < 0 || static_cast<size_t>(cell_index) >= all.size())
      return rect{};
    return all[static_cast<size_t>(cell_index)].bounds();
  }
  int32_t cols = grid_cols();
  int32_t rows = grid_rows();
  float w = width();
  float h = height();

  int col = cell_index % cols;
  int row = cell_index / cols;
  float cell_w = w / static_cast<float>(cols);
  float cell_h = h / static_cast<float>(rows);

  vec2 p = pivot();
  vec2 origin{-w * p.x + static_cast<float>(col) * cell_w, -h * p.y + static_cast<float>(row) * cell_h};
  return rect{origin, {origin.x + cell_w, origin.y + cell_h}};
}

float sprite_component::shadow_card_height() const {
  if (flat_on_ground())
    return 0.0f;
  const float explicit_height =
      cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  if (explicit_height > 0.0f)
    return explicit_height;
  return std::max(0.0f, height() * pivot().y);
}

vec2 sprite_component::field_pivot() const {
  return read_vec2_or(cached_field(*this, pivot_field_, "pivot"_key), {0.5f, 0.5f});
}

vec2 sprite_component::pivot() const {
  if (image_pivot_ && uses_image_pivot())
    return *image_pivot_;
  return field_pivot();
}

void sprite_component::set_image_pivot(vec2 image_pivot) {
  const vec2 before = pivot();
  image_pivot_ = image_pivot;
  const vec2 after = pivot();
  if (before.x != after.x || before.y != after.y)
    mark_owner_dirty();
}

void sprite_component::set_view_bounds(const std::optional<rect>& bounds) {
  const auto same = [](const rect& a, const rect& b) {
    return a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y;
  };
  const rect* current = extras_ && extras_->view_bounds ? &*extras_->view_bounds : nullptr;
  if (bounds.has_value() == (current != nullptr) && (!bounds || same(*bounds, *current)))
    return;
  ensure_extras().view_bounds = bounds;
  mark_owner_dirty();
}

void sprite_component::bind_owner(object& obj) {
  auto ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  if (ud && ud->owner == &obj)
    return;
  auto owner = std::make_shared<component_owner>();
  owner->owner = &obj;
  setUserdata(std::move(owner));
}

void sprite_component::set_color(const color4& value) {
  (*this)["color"_key] = std::vector<float>{value.r, value.g, value.b, value.a};
  queue_sprite_sync();
}

color4 sprite_component::color() const {
  field* f = cached_field(*this, color_field_, "color"_key);
  return f ? static_cast<color4>(color4_field_view(*f)) : color4{1.0f, 1.0f, 1.0f, 1.0f};
}

// ── Surface ─────────────────────────────────────────────────────────────────

std::string sprite_component::image() const {
  field* f = cached_field(*this, image_field_, "image"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : std::string{};
}

void sprite_component::set_image(const std::string& reference) {
  const std::string before = current_image();
  *ensured_field(*this, image_field_, "image"_key) = reference;
  if (current_image() != before)
    mark_owner_dirty();
}

const std::string& sprite_component::own_image() const {
  static const std::string kNone;
  const field* f = cached_field(*this, image_field_, "image"_key);
  const std::string& base = f && f->is<std::string>() ? f->as<std::string>() : kNone;
  return extras_ && extras_->localized_image && base == extras_->localized_from ? *extras_->localized_image : base;
}

std::string sprite_component::current_image() const {
  return frame_ ? *frame_image() : own_image();
}

void sprite_component::set_localized_image(std::optional<std::string> reference) {
  if (!reference && (!extras_ || !extras_->localized_image))
    return;
  const std::string base = image();
  extras& x = ensure_extras();
  if (x.localized_image == reference && x.localized_from == base)
    return;
  const std::string before = current_image();
  x.localized_image = std::move(reference);
  x.localized_from = x.localized_image ? base : std::string{};
  if (current_image() != before)
    mark_owner_dirty();
}

std::optional<std::string> sprite_component::localized_image() const {
  if (extras_ && extras_->localized_image && image() == extras_->localized_from)
    return extras_->localized_image;
  return std::nullopt;
}

void sprite_component::show_frame(const atlas_ref& source, int32_t frame) {
  if (shows_animation() && frame_->frame == frame && frame_->source.same(source))
    return;
  queue_sprite_sync();
  if (!shows_animation() || !frame_->source.same(source))
    frame_ = std::make_unique<frame_override>(source, frame, std::string{});
  frame_->frame = frame;
  // Nothing to re-index: sync_image_pivots() does when the size or pivot
  // changes with the frame.
}

void sprite_component::set_frame_image(const std::string& reference) {
  if (frame_ && frame_->reference == reference)
    return;
  frame_ = std::make_unique<frame_override>(atlas_ref{}, 0, reference);
  mark_owner_dirty();
}

void sprite_component::clear_frame_image() {
  if (!frame_)
    return;
  frame_.reset();
  mark_owner_dirty();
}

std::optional<std::string> sprite_component::frame_image() const {
  if (!frame_)
    return std::nullopt;
  if (!frame_->reference.empty())
    return frame_->reference;
  const atlas_image_entry* image = frame_->source.image(frame_->frame);
  return frame_->source.path() + "#" + (image ? image->name : frame_->source.name());
}

const atlas_ref& sprite_component::source(asset_manager& manager) {
  if (!frame_) {
    image_ref_.update(manager, own_image());
    return image_ref_;
  }
  if (!frame_->reference.empty())
    frame_->source.update(manager, frame_->reference);
  return frame_->source;
}

float sprite_component::emissive() const {
  return std::clamp(cached_field_or<float>(*this, emissive_field_, "emissive"_key, 0.0f), 0.0f, 1.0f);
}

std::string sprite_component::shader_name() const {
  field* f = cached_field(*this, shader_name_field_, "shader_name"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : std::string{};
}

void sprite_component::set_shader_name(const std::string& name) {
  *ensured_field(*this, shader_name_field_, "shader_name"_key) = name;
  queue_sprite_sync();
}

atlas_asset* sprite_component::resolved_atlas(asset_manager& manager) {
  return source(manager).atlas();
}

std::string sprite_component::current_image_name() const {
  auto split = split_atlas_reference(current_image());
  return split ? split->second : std::string{};
}

std::string sprite_component::current_atlas_path() const {
  auto split = split_atlas_reference(current_image());
  return split ? split->first : std::string{};
}

shader_asset* sprite_component::resolved_shader(asset_manager& manager) {
  const std::string name = shader_name();
  if (name.empty() && !extras_)
    return nullptr; // it never had one
  extras& x = ensure_extras();
  if (name.empty()) {
    x.shader.reset();
    x.shader_name.clear();
  } else if (!x.shader || x.shader_name != name) {
    try {
      x.shader = std::dynamic_pointer_cast<shader_asset>(manager.load(name, "ShaderAsset"_key));
    } catch (const std::runtime_error&) {
      x.shader.reset(); // sandbox-escaping path
    }
    x.shader_name = x.shader ? name : std::string{};
  }
  shader_asset* shader = x.shader.get();
  // Rebuild only against a fully loaded shader, so saved parameter values
  // are never dropped while the shader is still loading; with no shader,
  // only clear what an earlier shader built.
  const key_t state = shader ? shader->state() : key_t{0U};
  const bool loaded = shader && state.id == "loaded"_key.id;
  if (loaded ? shader != x.last_bound_shader : (name.empty() && x.last_bound_shader)) {
    rebuild_shader_bindings(*this, loaded ? shader : nullptr);
    x.last_bound_shader = loaded ? shader : nullptr;
  }
  return shader;
}

void register_sprite_component() {
  auto proto = dynamic_ptr{"SpriteComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("sprite"));
  proto->addField(
      "grid_cols"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Grid Columns"),
          attr<Description>("Number of quad columns; >1 produces a grid instead of a single quad."),
          attr<Category>("Geometry"),
          attr<Order>(11)});
  proto->addField(
      "grid_rows"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Grid Rows"),
          attr<Description>("Number of quad rows; >1 produces a grid instead of a single quad."),
          attr<Category>("Geometry"),
          attr<Order>(12)});
  proto->addField(
      "size_mode"_rkey,
      field{
          "Sprite"_rkey,
          attr<DisplayName>("Size Mode"),
          attr<Description>("\"Sprite\": the mesh has the pixel size of the image it shows, and width/height "
                            "are ignored (they still apply while there is no image). \"Manual\": width and "
                            "height give the size."),
          attr<Enum>(Enum::table{{"Sprite", 0}, {"Manual", 1}}),
          attr<Category>("Geometry"), attr<Order>(6)});
  proto->addField(
      "width"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("World-space width of the full mesh (Size Mode \"Manual\", or no image)."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"),
          attr<Order>(7)});
  proto->addField(
      "height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("World-space height of the full mesh (Size Mode \"Manual\", or no image)."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry"),
          attr<Order>(8)});
  proto->addField(
      "pivot"_rkey,
      field{
          std::vector<float>{0.5f, 0.5f},
          attr<DisplayName>("Pivot"),
          attr<Description>("Normalized point of the mesh placed at the object origin: (0, 0) is the "
                            "top-left corner, (1, 1) the bottom-right, (0.5, 0.5) the centre. Used when "
                            "\"pivot_source\" is \"Mesh\", and as the fallback for \"Image\"."),
          attr<Category>("Geometry"),
          attr<Order>(10)});
  proto->addField(
      "pivot_source"_rkey,
      field{
          "Mesh"_rkey,
          attr<DisplayName>("Pivot Source"),
          attr<Description>("\"Mesh\": use \"pivot\". \"Image\": use the pivot of the atlas image the "
                            "object currently shows (set in the atlas .meta), falling back to \"pivot\"."),
          attr<Enum>(Enum::table{{"Mesh", 0}, {"Image", 1}}),
          attr<Category>("Geometry"),
          attr<Order>(9)});
  // Draw modes and fill (spec/44_game_ui/DESIGN.md sections 9.1, 9.2).
  proto->addField(
      "draw_mode"_rkey,
      field{"Simple"_rkey, attr<DisplayName>("Draw Mode"),
          attr<Description>("Simple: the image stretched over the mesh (or its grid). Sliced: nine-slice, "
                            "corners at native size. Tiled: the image repeated at native size."),
          attr<Enum>(Enum::table{{"Simple", 0}, {"Sliced", 1}, {"Tiled", 2}}), attr<Category>("Draw Mode"),
          attr<Order>(13)});
  proto->addField(
      "border"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.0f}, attr<DisplayName>("Border"),
          attr<Description>("Nine-slice border in image pixels: left, top, right, bottom. All zero: the "
                            "atlas image's own border (\"borders\" in the atlas .meta)."),
          attr<Category>("Draw Mode"), attr<Order>(14)});
  proto->addField(
      "border_scale"_rkey,
      field{float{1.0f}, attr<DisplayName>("Border Scale"),
          attr<Description>("Local units per image pixel of the corners, edges and tiles."), attr<Range>(0.0, 100.0),
          attr<Step>(0.05), attr<Category>("Draw Mode"), attr<Order>(15)});
  proto->addField(
      "center"_rkey,
      field{"Stretch"_rkey, attr<DisplayName>("Center"),
          attr<Description>("How a sliced centre is drawn: stretched, tiled or hidden (frames)."),
          attr<Enum>(Enum::table{{"Stretch", 0}, {"Tile", 1}, {"Hidden", 2}}), attr<Category>("Draw Mode"),
          attr<Order>(16)});
  proto->addField(
      "edges"_rkey,
      field{"Stretch"_rkey, attr<DisplayName>("Edges"),
          attr<Description>("How sliced edges are drawn: stretched or tiled."),
          attr<Enum>(Enum::table{{"Stretch", 0}, {"Tile", 1}}), attr<Category>("Draw Mode"), attr<Order>(17)});
  proto->addField(
      "fill_method"_rkey,
      field{"None"_rkey, attr<DisplayName>("Fill Method"),
          attr<Description>("Draw only part of the mesh (bars, cooldowns): horizontal, vertical or radial."),
          attr<Enum>(Enum::table{{"None", 0}, {"Horizontal", 1}, {"Vertical", 2}, {"Radial90", 3}, {"Radial180", 4},
              {"Radial360", 5}}),
          attr<Category>("Draw Mode"), attr<Order>(18)});
  proto->addField(
      "fill_origin"_rkey,
      field{"Left"_rkey, attr<DisplayName>("Fill Origin"),
          attr<Description>("Where the fill starts: a side (Left/Right for horizontal, Top/Bottom for vertical, "
                            "any side for radial 180/360) or a corner (radial 90)."),
          attr<Enum>(Enum::table{{"Left", 0}, {"Right", 1}, {"Top", 2}, {"Bottom", 3}, {"TopLeft", 4}, {"TopRight", 5},
              {"BottomLeft", 6}, {"BottomRight", 7}}),
          attr<Category>("Draw Mode"), attr<Order>(19)});
  proto->addField(
      "fill_amount"_rkey,
      field{float{1.0f}, attr<DisplayName>("Fill Amount"), attr<Description>("Filled fraction, 0..1."),
          attr<Range>(0.0, 1.0), attr<Step>(0.01), attr<Category>("Draw Mode"), attr<Order>(20)});
  proto->addField(
      "fill_clockwise"_rkey,
      field{true, attr<DisplayName>("Fill Clockwise"), attr<Description>("Direction of a radial fill."),
          attr<Category>("Draw Mode"), attr<Order>(21)});
  proto->addField(
      "color"_rkey,
      field{std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f}, attr<DisplayName>("Color"),
          attr<Description>("Tint (and opacity) multiplied over the sprite's image."),
          attr<Category>("Surface"), attr<Order>(1), attr<Replicated>(), attr<ColorField>()});
  proto->addField(
      "cast_shadows"_rkey,
      field{
          false,
          attr<DisplayName>("Cast Shadows"),
          attr<Description>("The object throws a shadow (its image's silhouette) from every light that has "
                            "\"Cast Shadows\" on. It stands on the floor at its pivot."),
          attr<Category>("Shadows"),
          attr<Order>(22)});
  proto->addField(
      "receive_shadows"_rkey,
      field{
          true,
          attr<DisplayName>("Receive Shadows"),
          attr<Description>("Shadows falling on this object darken it."),
          attr<Category>("Shadows"),
          attr<Order>(23)});
  proto->addField(
      "ground_orientation"_rkey,
      field{
          "Upright"_rkey,
          attr<DisplayName>("Ground Orientation"),
          attr<Description>("How the object sits in the world. \"Upright\": a card standing on the ground "
                            "(tree, character, wall): perspective scales it as a billboard and shadows climb it. "
                            "\"Flat\": part of the ground (rug, puddle): perspective foreshortens it and it never "
                            "casts shadows."),
          attr<Enum>(Enum::table{{"Upright", 0}, {"Flat", 1}}),
          attr<Category>("Ground"),
          attr<Order>(24)});
  (void)"Flat"_rkey;
  proto->addField(
      "ground_depth"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Ground Depth"),
          attr<Description>("For an upright object that runs away from the viewer, such as a door in a side wall: "
                            "its length on the ground, in world units, with the Floor Pivot in its middle. "
                            "Perspective then slants it like the wall. 0: a card that faces the viewer."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Ground"),
          attr<Order>(24)});
  proto->addField(
      "shadow_height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Shadow Height"),
          attr<Description>("Height of the object's card in world units, which sets its shadow's length. "
                            "0 uses the mesh height above the pivot."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Shadows"),
          attr<Order>(25)});
  // Surface (spec/42_sprite_surface/DESIGN.md section 3.1).
  add_texture_filter_field(*proto, "Surface", 3);
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\" reference to the atlas image this mesh shows "
                            "(its albedo, and its normal map when the atlas has one). An animated sprite "
                            "shows its current frame instead while it plays. Without an image, an animation or a "
                            "video the sprite is an area in its \"color\"."),
          attr<Category>("Surface"),
          attr<Order>(0),
          // Assigned through the Inspector's drop slot, not a free-text row.
          attr<Hidden>(),
          attr<AssetRef>("AtlasImage", "set_image"),
          attr<ScriptSetter>("set_image")});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit by the scene's lights, 1 = drawn at full albedo regardless of lighting "
                            "(HUD, flames, glowing crystals); values between blend the two."),
          attr<Range>(0.0, 1.0),
          attr<Category>("Surface"),
          attr<Order>(2)});
  proto->addField(
      "shader_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Shader"),
          attr<Description>("Lookup name of an optional shader_asset replacing the geometry pass's fragment "
                            "stage for this sprite. Empty means the built-in shader."),
          attr<Category>("Surface"),
          attr<Order>(3),
          attr<Hidden>(),
          attr<AssetRef>("ShaderAsset", "set_shader_name"),
          attr<ScriptSetter>("set_shader_name")});
  proto->addField(
      "shader_params"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Shader Parameters"),
          attr<Description>("One value per parameter the shader declares for authoring, rebuilt when the "
                            "shader changes (same-named values carry over)."),
          attr<Category>("Surface"), attr<Order>(4),
          attr<Hidden>(), // the Inspector draws one row per parameter
          attr<NestedData>(NestedData::shape::dict, /*vectors=*/true),
          attr<NotAnimatable>()});
  proto->addField(
      "shader_textures"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Shader Textures"),
          attr<Description>("One texture path per extra texture the shader declares; empty binds white."),
          attr<Category>("Surface"), attr<Order>(5),
          attr<Hidden>(),
          attr<NestedData>(NestedData::shape::dict),
          attr<NotAnimatable>()});
  proto->addMethod(
      "set_image"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<sprite_component&>(self).set_image(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_image"),
          attr<ScriptArgs>(std::vector<std::string>{"name"}),
          attr<Description>("Set \"image\" (\"<atlas path>#<image name>\"). Params: \"name\" (string).")});
  proto->addMethod(
      "set_shader_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<sprite_component&>(self).set_shader_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_shader_name"),
          attr<ScriptArgs>(std::vector<std::string>{"name"}),
          attr<Description>("Set \"shader_name\"; parameter and texture slots follow the new shader. "
                            "Params: \"name\" (string).")});
  proto->addMethod(
      "current_image"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["image"_key] = static_cast<sprite_component&>(self).current_image();
            return result;
          },
          attr<DisplayName>("current_image"),
          attr<Description>("The image shown now: the playing animation frame, else \"image\". "
                            "Returns {\"image\": string}.")});
  (void)"Image"_rkey; // register the name for the Inspector and saved scenes
  // Post-processing mask (spec/34_post_processing/DESIGN.md section 3.5).
  proto->addField(
      "post_mask"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f}, attr<DisplayName>("Post Mask"),
          attr<Description>("Channels this mesh writes into the post-processing mask input "
                            "(e.g. red = outline, green = heat haze). Black = none."),
          attr<Category>("Rendering"), attr<Order>(26), attr<ColorField>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sprite Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("sprite"), 10));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("World-space quad (or grid of quads) geometry."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<sprite_component>("genie"_key, "SpriteComponent"_key));
}

} // namespace bdg::genie
