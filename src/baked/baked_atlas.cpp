// MIT License © 2026 Binary Dice Games
/// @file baked_atlas.cpp
#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_tree.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kAtlasFormat{{'G', 'A', 'T', 'L'}, kAtlasFormatVersion, "atlas"};

} // namespace

std::vector<uint8_t> encode_atlas(const atlas_data& data) {
  auto root = node();
  (*root)[key_t{"page_width"}] = data.page_width;
  (*root)[key_t{"page_height"}] = data.page_height;
  (*root)[key_t{"filter"}] = data.filter;
  (*root)[key_t{"albedo_pages"}] = data.albedo_pages;
  (*root)[key_t{"normal_pages"}] = data.normal_pages;
  (*root)[key_t{"images"}] = make_list(data.images, [](const atlas_image_record& img) {
    auto n = node();
    (*n)[key_t{"name"}] = img.name;
    (*n)[key_t{"rect"}] = std::vector<int32_t>{img.page, img.x, img.y, img.w, img.h};
    (*n)[key_t{"anim"}] = img.anim;
    (*n)[key_t{"frame"}] = img.frame;
    (*n)[key_t{"pivot"}] = std::vector<float>{img.pivot_x, img.pivot_y};
    if (img.slice) {
      auto s = node();
      (*s)[key_t{"source"}] = img.slice->source;
      (*s)[key_t{"grid"}] = std::vector<int32_t>{img.slice->col, img.slice->row, img.slice->cols, img.slice->rows};
      (*n)[key_t{"slice"}] = s;
    }
    if (img.border != std::array<int32_t, 4>{})
      (*n)[key_t{"border"}] = std::vector<int32_t>{img.border.begin(), img.border.end()};
    if (!img.points.empty())
      (*n)[key_t{"points"}] = make_list(img.points, [](const atlas_point_record& pt) {
        auto p = node();
        (*p)[key_t{"name"}] = pt.name;
        (*p)[key_t{"pos"}] = std::vector<float>{pt.x, pt.y};
        return p;
      });
    if (img.collider) {
      auto c = node();
      (*c)[key_t{"shape"}] = img.collider->shape;
      (*c)[key_t{"values"}] = img.collider->values;
      (*n)[key_t{"collider"}] = c;
    }
    if (img.occluder) {
      auto o = node();
      (*o)[key_t{"shape"}] = img.occluder->shape;
      (*o)[key_t{"values"}] = img.occluder->values;
      (*n)[key_t{"occluder"}] = o;
    }
    return n;
  });
  return write(kAtlasFormat, *root);
}

atlas_data decode_atlas(const uint8_t* bytes, size_t size) {
  return decode(kAtlasFormat, bytes, size, [](const dynamic& root) {
    atlas_data data;
    data.page_width = get<int32_t>(root, "page_width");
    data.page_height = get<int32_t>(root, "page_height");
    data.filter = get<std::string>(root, "filter");
    data.albedo_pages = get<int32_t>(root, "albedo_pages");
    data.normal_pages = get<int32_t>(root, "normal_pages");
    read_list(root, "images", [&](const dynamic& n) {
      atlas_image_record img;
      img.name = get<std::string>(n, "name");
      const auto r = get<std::vector<int32_t>>(n, "rect");
      if (r.size() != 5)
        malformed("image rect");
      img.page = r[0];
      img.x = r[1];
      img.y = r[2];
      img.w = r[3];
      img.h = r[4];
      img.anim = get<std::string>(n, "anim");
      img.frame = get<int32_t>(n, "frame");
      const auto p = get<std::vector<float>>(n, "pivot");
      if (p.size() != 2)
        malformed("image pivot");
      img.pivot_x = p[0];
      img.pivot_y = p[1];
      if (n.findField(key_t{"slice"})) {
        const dynamic& s = child(n, "slice");
        atlas_slice_record sl;
        sl.source = get<std::string>(s, "source");
        const auto g = get<std::vector<int32_t>>(s, "grid");
        if (g.size() != 4)
          malformed("slice grid");
        sl.col = g[0];
        sl.row = g[1];
        sl.cols = g[2];
        sl.rows = g[3];
        img.slice = sl;
      }
      if (n.findField(key_t{"border"})) {
        const auto b = get<std::vector<int32_t>>(n, "border");
        if (b.size() != 4)
          malformed("image border");
        std::copy(b.begin(), b.end(), img.border.begin());
      }
      if (n.findField(key_t{"points"}))
        read_list(n, "points", [&](const dynamic& p) {
          atlas_point_record pt;
          pt.name = get<std::string>(p, "name");
          const auto pos = get<std::vector<float>>(p, "pos");
          if (pos.size() != 2)
            malformed("point position");
          pt.x = pos[0];
          pt.y = pos[1];
          img.points.push_back(std::move(pt));
        });
      if (n.findField(key_t{"collider"})) {
        const dynamic& c = child(n, "collider");
        atlas_collider_record col;
        col.shape = get<std::string>(c, "shape");
        col.values = get<std::vector<float>>(c, "values");
        img.collider = std::move(col);
      }
      if (n.findField(key_t{"occluder"})) {
        const dynamic& o = child(n, "occluder");
        atlas_occluder_record occ;
        occ.shape = get<std::string>(o, "shape");
        occ.values = get<std::vector<float>>(o, "values");
        img.occluder = std::move(occ);
      }
      data.images.push_back(std::move(img));
    });
    return data;
  });
}

atlas_data atlas_from_json(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string{"invalid JSON ("} + e.what() + ")");
  }
  if (!doc.is_object())
    throw std::runtime_error("an atlas manifest must be a JSON object");
  atlas_data data;
  auto int_of = [](const json& j, const char* key, int32_t fallback) {
    auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<int32_t>() : fallback;
  };
  auto str_of = [](const json& j, const char* key, const std::string& fallback) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : fallback;
  };
  const int32_t square = int_of(doc, "page_size", 0);
  data.page_width = int_of(doc, "page_width", square);
  data.page_height = int_of(doc, "page_height", square);
  if (data.page_width <= 0 || data.page_height <= 0)
    throw std::runtime_error("\"page_size\", or \"page_width\" and \"page_height\", must be positive integers");
  data.filter = str_of(doc, "filter", "linear");
  if (auto c = doc.find("channels"); c != doc.end() && c->is_object()) {
    data.albedo_pages = int_of(*c, "albedo", 0);
    data.normal_pages = int_of(*c, "normal", 0);
  }
  if (auto images = doc.find("images"); images != doc.end() && images->is_array()) {
    for (const auto& e : *images) {
      if (!e.is_object())
        continue;
      atlas_image_record img;
      img.name = str_of(e, "name", "");
      img.page = int_of(e, "page", -1);
      img.x = int_of(e, "x", 0);
      img.y = int_of(e, "y", 0);
      img.w = int_of(e, "w", 0);
      img.h = int_of(e, "h", 0);
      img.anim = str_of(e, "anim", "");
      img.frame = int_of(e, "frame", -1);
      if (auto p = e.find("pivot"); p != e.end() && p->is_array() && p->size() == 2 && (*p)[0].is_number() &&
          (*p)[1].is_number()) {
        img.pivot_x = (*p)[0].get<float>();
        img.pivot_y = (*p)[1].get<float>();
      }
      if (auto s = e.find("slice"); s != e.end() && s->is_object())
        img.slice = atlas_slice_record{
            str_of(*s, "source", ""), int_of(*s, "col", -1), int_of(*s, "row", -1), int_of(*s, "cols", 0),
            int_of(*s, "rows", 0)};
      if (auto b = e.find("border"); b != e.end() && b->is_array() && b->size() == 4)
        for (size_t k = 0; k < 4; ++k)
          img.border[k] = (*b)[k].is_number() ? (*b)[k].get<int32_t>() : 0;
      if (auto pts = e.find("points"); pts != e.end() && pts->is_array())
        for (const auto& pt : *pts) {
          auto pos = pt.is_object() ? pt.find("pivot") : pt.end();
          if (!pt.is_object() || pos == pt.end() || !pos->is_array() || pos->size() != 2)
            continue;
          img.points.push_back({str_of(pt, "name", ""), (*pos)[0].get<float>(), (*pos)[1].get<float>()});
        }
      if (auto c = e.find("collider"); c != e.end() && c->is_object() && c->contains("values"))
        img.collider = atlas_collider_record{str_of(*c, "shape", ""), (*c)["values"].get<std::vector<float>>()};
      if (auto o = e.find("occluder"); o != e.end() && o->is_object() && o->contains("values"))
        img.occluder = atlas_occluder_record{str_of(*o, "shape", ""), (*o)["values"].get<std::vector<float>>()};
      data.images.push_back(std::move(img));
    }
  }
  return data;
}

} // namespace bdg::genie::baked
