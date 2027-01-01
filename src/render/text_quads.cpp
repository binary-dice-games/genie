// MIT License © 2026 Binary Dice Games
/**
 * @file text_quads.cpp
 * @brief Glyph atlases, text layout measures and text quads.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/font_asset.hpp"
#include "src/config/config.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/packaging/vfs.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/text_layout.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/prefab_commands.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#endif

#include <context/file_service.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// on the GPU.
struct gpu_font {
  std::shared_ptr<text::font_face> face;
  std::vector<gpu_dynamic_texture> pages;
  bool failed = false;
  /// Content generation each font asset of this path had when last asked
  /// for, so that a reload reads the file again (spec/66 AST-3).
  std::map<const font_asset*, uint64_t> seen;
};

/// The glyph atlases of one renderer, by font path and rendering mode.
struct gpu_font_cache {
  std::map<std::pair<std::string, bool>, gpu_font> fonts;
};

namespace {

/// The layouts a text_component last had, in its layout_cache(). A few, not
/// one: two views at different zooms ask for different pixel sizes, and the
/// UI measures with a wrap width of its own. Glyph atlases only ever grow, so
/// a layout stays good as long as its face lives.
struct text_layouts {
  struct entry {
    std::weak_ptr<text::font_face> face;
    std::string shown;
    text::layout_options options;
    std::vector<text::laid_glyph> glyphs;
    vec2 size{}; ///< Of a measured string; glyphs are then empty.
    bool measured = false;
  };
  std::vector<entry> entries; // newest last
};
constexpr size_t kKeptLayouts = 4;

/// The cached entry for @p shown laid out with @p options by @p face, or a new
/// one built by @p build.
template <class Build>
const text_layouts::entry& layout_of(text_component& text, const std::shared_ptr<text::font_face>& face,
    const std::string& shown, const text::layout_options& options, bool measured, Build&& build) {
  if (!text.layout_cache())
    text.layout_cache() = std::make_shared<text_layouts>();
  auto& entries = static_cast<text_layouts*>(text.layout_cache().get())->entries;
  for (const text_layouts::entry& e : entries) {
    if (e.measured == measured && e.options == options && e.face.lock() == face && e.shown == shown)
      return e;
  }
  if (entries.size() >= kKeptLayouts)
    entries.erase(entries.begin());
  text_layouts::entry& added = entries.emplace_back();
  added.face = face;
  added.shown = shown;
  added.options = options;
  added.measured = measured;
  build(added);
  return added;
}

/// The size @p str needs, measured once per string and options.
vec2 measured_size(text_component& text, const std::shared_ptr<text::font_face>& face, const std::string& str,
    const text::layout_options& options) {
  return layout_of(text, face, str, options, true, [&](text_layouts::entry& e) {
    const text::layout_result measured = text::measure_text(*face, str, options);
    e.size = {measured.width, measured.height};
  }).size;
}

} // namespace

/// @brief The glyph atlas of @p fa on @p gpu, loading the font file on first
///        use; null if the file cannot be read or parsed (logged once).
gpu_font* resolve_gpu_font(deferred_capable_renderer& gpu, font_asset& fa, const wish::context& s) {
  const std::string path = fa.get_as<std::string>("path"_key, "");
  if (path.empty())
    return nullptr;
  const bool bitmap = fa.bitmap_rendering();
  gpu_font& font = gpu.state<gpu_font_cache>().fonts[{path, bitmap}];
  const uint64_t generation = fa.content_generation();
  if (const auto it = font.seen.find(&fa); it != font.seen.end() && it->second != generation) {
    for (const gpu_dynamic_texture page : font.pages)
      gpu.destroy_dynamic_texture(page);
    font = {};
  }
  font.seen[&fa] = generation;
  if (font.face)
    return &font;
  if (font.failed)
    return nullptr;
  auto full_path = wish::file_service::resolve_or_fetch(
      path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, font_extensions());
  std::vector<uint8_t> bytes;
  if (!full_path.empty())
    if (auto data = vfs::read_all(full_path))
      bytes.assign(data->begin(), data->end());
  const text::glyph_mode mode = bitmap ? text::glyph_mode::bitmap : text::glyph_mode::sdf;
  font.face = full_path.empty() ? nullptr : text::font_face::load(std::move(bytes), mode);
  if (!font.face) {
    font.failed = true;
    log_error(kLogRendering, "text: cannot load font \"" + path + "\"");
    return nullptr;
  }
  // Fallback faces for codepoints the font lacks (CJK, symbols).
  std::vector<std::shared_ptr<text::font_face>> fallbacks;
  const std::string fallback_list = fa.get_as<std::string>("fallback_fonts"_key, "");
  size_t start = 0;
  while (start <= fallback_list.size() && !fallback_list.empty()) {
    size_t bar = fallback_list.find('|', start);
    if (bar == std::string::npos)
      bar = fallback_list.size();
    const std::string fallback_path = fallback_list.substr(start, bar - start);
    start = bar + 1;
    if (fallback_path.empty())
      continue;
    auto resolved = wish::file_service::resolve_or_fetch(
        fallback_path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, font_extensions());
    std::shared_ptr<text::font_face> face;
    if (!resolved.empty())
      if (auto data = vfs::read_all(resolved))
        face = text::font_face::load(std::vector<uint8_t>(data->begin(), data->end()), mode);
    if (face)
      fallbacks.push_back(std::move(face));
    else
      log_warning(kLogRendering, "text: cannot load fallback font \"" + fallback_path + "\"");
  }
  if (!fallbacks.empty())
    font.face->set_fallbacks(std::move(fallbacks));
  return &font;
}

/// @brief Uploads the dirty glyph pages of @p font (creating their GPU
///        textures) and returns page @p index's texture, or null if it is
///        not ready this frame.
ImTextureID glyph_page_texture(deferred_capable_renderer& gpu, gpu_font& font, int index) {
  auto& pages = font.face->pages();
  if (index < 0 || static_cast<size_t>(index) >= pages.size())
    return ImTextureID{};
  while (font.pages.size() < pages.size()) {
    font.pages.push_back(gpu.create_dynamic_texture(text::kPageSize, text::kPageSize));
    perf::memory_monitor::instance().label(font.pages.back(), perf::memory_category::fonts, "Text glyph page");
  }
  text::glyph_page& page = pages[static_cast<size_t>(index)];
  gpu_dynamic_texture handle = font.pages[static_cast<size_t>(index)];
  if (page.dirty) {
    gpu.update_dynamic_texture(handle, page.rgba.data());
    page.dirty = false;
  }
  ImTextureID tex = gpu.dynamic_texture_handle(handle);
  if (tex)
    gpu.set_texture_filter(tex, font.face->mode() == text::glyph_mode::bitmap ? texture_filter::Nearest
                                                                              : texture_filter::Linear);
  return tex;
}

/// @brief Copies @p text's vertical alignment, overflow, minimum size and
///        line spacing fields into @p options.
void apply_text_style(const text_component& text, text::layout_options& options) {
  const uint32_t valign = text.get_as<bison::key_t>("vertical_align"_key, "Top"_key).id;
  options.valign = valign == "Middle"_key.id ? text::text_valign::middle
      : valign == "Bottom"_key.id            ? text::text_valign::bottom
                                             : text::text_valign::top;
  const uint32_t overflow = text.get_as<bison::key_t>("overflow"_key, "Wrap"_key).id;
  options.overflow = overflow == "Clip"_key.id ? text::text_overflow::clip
      : overflow == "Ellipsis"_key.id          ? text::text_overflow::ellipsis
      : overflow == "Shrink"_key.id            ? text::text_overflow::shrink
      : overflow == "Overflow"_key.id          ? text::text_overflow::overflow
                                               : text::text_overflow::wrap;
  options.min_font_size = text.get_as<float>("min_font_size"_key, 0.0f);
  options.line_spacing = text.get_as<float>("line_spacing"_key, 1.0f);
}

color4 color4_of(const field* f, color4 fallback) {
  return f ? static_cast<color4>(color4_field_view(const_cast<field&>(*f))) : fallback;
}

// ── Ground perspective (spec/49_fake_perspective/DESIGN.md) ─────────────────

std::optional<float> own_occluder_center(object& obj, float width, const view_2d& view) {
  const auto* occ = obj.component_as<occluder_component>();
  if (!occ || !occ->enabled())
    return std::nullopt;
  std::vector<occlusion::edge> edges;
  if (!occ->append_edges(obj, 0, edges))
    return std::nullopt;
  float lo = view.turn(edges.front().a).x, hi = lo;
  for (const occlusion::edge& e : edges) {
    const float a = view.turn(e.a).x, b = view.turn(e.b).x;
    lo = std::min({lo, a, b});
    hi = std::max({hi, a, b});
  }
  if (hi - lo >= width * std::abs(obj.draw_transform().apply_vector({1.0f, 0.0f}).x))
    return std::nullopt;
  return 0.5f * (lo + hi);
}

float upright_offset_code(float dx) {
  return 2.0f + (128.0f + std::clamp(dx * 0.5f, -127.0f, 127.0f)) / 255.0f;
}

void turn_normals(geometry_vertex& v, view_heading heading) {
  const float mx = v.normal_x, my = v.normal_y;
  switch (quarter_heading(heading)) {
  case view_heading::east:
    v.normal_x = 2.0f * my;
    v.normal_y = -2.0f * mx;
    break;
  case view_heading::south:
    v.normal_x = -mx;
    v.normal_y = -my;
    break;
  case view_heading::west:
    v.normal_x = -2.0f * my;
    v.normal_y = 2.0f * mx;
    break;
  default:
    break;
  }
  // Two more: turn the result an eighth (spec/61_isometric_view).
  if (is_diagonal(heading)) {
    v.normal_x += std::copysign(2.0f, v.normal_x);
    v.normal_y += std::copysign(2.0f, v.normal_y);
  }
}

void append_perspective_quad(frame_builder& frame, const quad_material& material, const view_2d& view,
    bool upright, bool mark_upright, vec2 base, const vec2 (&p)[4], const vec2 (&uv)[4], const geometry_vertex& tmpl,
    std::optional<float> judged_x) {
  geometry_vertex verts[4];
  for (int i = 0; i < 4; ++i) {
    geometry_vertex v = tmpl;
    const vec2 c = upright ? view.to_clip_upright(base, p[i]) : view.to_clip(p[i]);
    v.x = c.x;
    v.y = c.y;
    v.u = uv[i].x;
    v.v = uv[i].y;
    if (!upright)
      v.w = view.depth(p[i].y);
    if (upright && mark_upright) {
      v.height = base.y - p[i].y;
      v.upright = judged_x ? upright_offset_code(p[i].x - *judged_x) : tmpl.upright > 0.0f ? tmpl.upright : 1.0f;
    } else {
      v.upright = 0.0f;
    }
    verts[i] = v;
  }
  frame.append_quad(material, verts);
}

void append_text_quads(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, object& obj, text_component& text, const view_2d& view, frame_builder& frame) {
  const std::string& shown = text.display_text(l10n);
  if (shown.empty())
    return;
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return;

  // Laid out in view space and drawn through the north view.
  const view_2d draw = view.facing_north();
  const transform2d world =
      view.view_transform(obj.draw_transform(), !text.flat_on_ground(), object_floor_offset(obj));
  const rect box = text.local_rect();
  const vec2 middle = (box.min + box.max) * 0.5f; // the layout is centred on the origin, the box on its pivot
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  const float sy = std::hypot(world.m01, world.m11);

  text::layout_options options;
  options.font_size = font_size;
  options.box_width = box.max.x - box.min.x;
  options.box_height = box.max.y - box.min.y;
  const uint32_t align = text.get_as<bison::key_t>("align"_key, "Left"_key).id;
  options.align = align == "Center"_key.id ? text::text_align::center
      : align == "Right"_key.id            ? text::text_align::right
                                           : text::text_align::left;
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * sy * view.zoom)));
  apply_text_style(text, options);
  // Laid out again only when the string, the box or the font changed.
  const std::vector<text::laid_glyph>& glyphs = layout_of(text, font->face, shown, options, false,
      [&](text_layouts::entry& e) { e.glyphs = text::layout_text(*font->face, shown, options); }).glyphs;
  if (glyphs.empty())
    return;

  const bool sdf = font->face->mode() == text::glyph_mode::sdf;
  const float emissive = text.get_as<bool>("lit"_key, false) ? 0.0f : 1.0f;
  const color4 color = text.color();
  const color4 outline = color4_of(text.findField("outline_color"_key), color4{0, 0, 0, 1});
  const color4 shadow = color4_of(text.findField("shadow_color"_key), color4{0, 0, 0, 0.5f});
  const float outline_width = std::clamp(text.get_as<float>("outline_width"_key, 0.0f), 0.0f, 0.4f);
  // Fraction of the em -> SDF alpha units (kSdfDistanceScale per raster pixel).
  const float outline_sdf =
      sdf ? std::min(outline_width * text::kSdfPixels * text::kSdfDistanceScale / 255.0f, 0.49f) : 0.0f;
  vec2 shadow_offset{0.0f, 0.0f};
  if (const field* f = text.findField("shadow_offset"_key))
    shadow_offset = static_cast<vec2>(vec2_field_view(const_cast<field&>(*f)));

  auto style = [&](const color4& outline_color) {
    text_style out;
    out.outline_color[0] = outline_color.r;
    out.outline_color[1] = outline_color.g;
    out.outline_color[2] = outline_color.b;
    out.outline_color[3] = outline_color.a;
    out.sdf = sdf ? 1.0f : 0.0f;
    out.outline_width = outline_sdf;
    return out;
  };
  auto emit = [&](vec2 offset, const color4& tint, const text_style& drawn) {
    for (const text::laid_glyph& g : glyphs) {
      ImTextureID page = glyph_page_texture(gpu, *font, g.page);
      if (!page)
        continue;
      if (view.needs_upright()) {
        // Glyphs lie in the ground or stand on it with the text (spec/49 3.3).
        const vec2 corners[4] = {world.apply({g.x0 + offset.x, g.y0 + offset.y}),
            world.apply({g.x1 + offset.x, g.y0 + offset.y}), world.apply({g.x1 + offset.x, g.y1 + offset.y}),
            world.apply({g.x0 + offset.x, g.y1 + offset.y})};
        const vec2 uvs[4] = {{g.u0, g.v0}, {g.u1, g.v0}, {g.u1, g.v1}, {g.u0, g.v1}};
        geometry_vertex tmpl{};
        tmpl.emissive = emissive;
        tmpl.r = tint.r;
        tmpl.g = tint.g;
        tmpl.b = tint.b;
        tmpl.a = tint.a;
        append_perspective_quad(frame, {page, {}, nullptr, &drawn}, draw, !text.flat_on_ground(),
            false, world.apply(object_floor_offset(obj)), corners, uvs, tmpl);
        continue;
      }
      const ImVec2 c1 = to_im(draw.to_clip(world.apply({g.x0 + offset.x, g.y0 + offset.y})));
      const ImVec2 c2 = to_im(draw.to_clip(world.apply({g.x1 + offset.x, g.y0 + offset.y})));
      const ImVec2 c3 = to_im(draw.to_clip(world.apply({g.x1 + offset.x, g.y1 + offset.y})));
      const ImVec2 c4 = to_im(draw.to_clip(world.apply({g.x0 + offset.x, g.y1 + offset.y})));
      geometry_vertex verts[4] = {
          {c1.x, c1.y, g.u0, g.v0, emissive, tint.r, tint.g, tint.b, tint.a},
          {c2.x, c2.y, g.u1, g.v0, emissive, tint.r, tint.g, tint.b, tint.a},
          {c3.x, c3.y, g.u1, g.v1, emissive, tint.r, tint.g, tint.b, tint.a},
          {c4.x, c4.y, g.u0, g.v1, emissive, tint.r, tint.g, tint.b, tint.a},
      };
      frame.append_quad({page, {}, nullptr, &drawn}, verts);
    }
  };
  if (shadow_offset.x != 0.0f || shadow_offset.y != 0.0f)
    emit(middle + shadow_offset, shadow, style(shadow));
  emit(middle, color, style(outline));
}

std::optional<vec2> measure_ui_text(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, float wrap_width, float zoom) {
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return std::nullopt;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return std::nullopt;
  const std::string& shown = text.display_text(l10n);
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  text::layout_options options;
  apply_text_style(text, options);
  options.font_size = font_size;
  options.box_width = std::max(0.0f, wrap_width);
  options.box_height = 0.0f;
  options.overflow = text::text_overflow::wrap;
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * zoom)));
  return measured_size(text, font->face, shown, options);
}

std::optional<vec2> measure_ui_string(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, const std::string& str, float zoom) {
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return std::nullopt;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return std::nullopt;
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  text::layout_options options;
  apply_text_style(text, options);
  options.font_size = font_size;
  options.box_width = 0.0f;
  options.box_height = 0.0f;
  options.overflow = text::text_overflow::wrap; // box_width 0: no wrapping
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * zoom)));
  return measured_size(text, font->face, str, options);
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

#endif // WISH_IMGUI_ENABLED
