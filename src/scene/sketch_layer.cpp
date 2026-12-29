// MIT License © 2026 Binary Dice Games
/// @file sketch_layer.cpp
/// @brief Registers SketchLayer and implements its element collection
///        (spec/32_sketch_layer/DESIGN.md section 3.1).
#include "src/scene/sketch_layer.hpp"

#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cctype>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t element_key(int32_t id) {
  return key_t{"e" + std::to_string(id)};
}

std::string lower_trimmed(std::string_view v) {
  std::size_t a = 0;
  std::size_t b = v.size();
  while (a < b && std::isspace(static_cast<unsigned char>(v[a])))
    ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(v[b - 1])))
    --b;
  std::string out(v.substr(a, b - a));
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
  return out;
}

std::string layer_name(key_t key, const layer& l) {
  auto n = l.get_as<std::string>("name"_key, std::string{});
  if (n.empty())
    if (auto readable = lookup_registered_key_name(key.id))
      n = *readable;
  return n;
}

} // namespace

float sketch_layer::opacity() const {
  return std::clamp(get_as<float>("opacity"_key, 0.9f), 0.0f, 1.0f);
}

sketch_plane sketch_layer::plane() const {
  sketch_plane out;
  const key_t k = get_as<key_t>("view"_key, "Ground"_key);
  for (int i = 0; i <= static_cast<int>(sketch_view::west); ++i)
    if (key_t{sketch_view_name(static_cast<sketch_view>(i))}.id == k.id)
      out.view = static_cast<sketch_view>(i);
  out.depth = get_as<float>("depth"_key, 0.0f);
  return out;
}

void sketch_layer::set_plane(const sketch_plane& plane) {
  (*this)["view"_key] = key_t{sketch_view_name(plane.view)};
  (*this)["depth"_key] = plane.depth;
}

dynamic* sketch_layer::elements_collection() const {
  auto* f = findField<dynamic_ptr>("elements"_key);
  return f && *f ? f->get() : nullptr;
}

std::size_t sketch_layer::element_count() const {
  std::size_t n = 0;
  if (auto* c = elements_collection())
    c->forEachChild<sketch_element>([&n](key_t, sketch_element&) { ++n; });
  return n;
}

std::vector<sketch_element*> sketch_layer::elements() const {
  std::vector<sketch_element*> out;
  if (auto* c = elements_collection())
    c->forEachChild<sketch_element>([&out](key_t, sketch_element& e) { out.push_back(&e); });
  std::stable_sort(out.begin(), out.end(), [](const sketch_element* a, const sketch_element* b) {
    return a->order() != b->order() ? a->order() < b->order() : a->id() < b->id();
  });
  return out;
}

sketch_element* sketch_layer::find_element(int32_t id) const {
  auto* c = elements_collection();
  if (!c)
    return nullptr;
  auto* f = c->findField<dynamic_ptr>(element_key(id));
  return f ? dynamic_cast<sketch_element*>(f->get()) : nullptr;
}

sketch_element* sketch_layer::add_element(std::shared_ptr<sketch_element> element) {
  if (!element || element_count() >= sketch_limits::kMaxElements)
    return nullptr;
  int32_t id = std::max<int32_t>(1, get_as<int32_t>("next_id"_key, 1));
  (*this)["next_id"_key] = id + 1;
  int32_t top = 0;
  for (auto* e : elements())
    top = std::max(top, e->order());
  (*element)["id"_key] = id;
  (*element)["order"_key] = top + 1;
  if (element->get_as<int32_t>("seed"_key, 0) == 0)
    (*element)["seed"_key] = int32_t{id * 2654435 + 17};
  set_collection_entry(*this, "elements"_key, element_key(id), dynamic_ptr{std::static_pointer_cast<dynamic>(element)});
  return find_element(id);
}

int32_t sketch_layer::allocate_id() {
  int32_t id = std::max<int32_t>(1, get_as<int32_t>("next_id"_key, 1));
  (*this)["next_id"_key] = id + 1;
  return id;
}

int32_t sketch_layer::top_order() const {
  int32_t top = 0;
  for (auto* e : elements())
    top = std::max(top, e->order());
  return top;
}

sketch_element* sketch_layer::put_element(std::shared_ptr<sketch_element> element) {
  if (!element)
    return nullptr;
  int32_t id = element->id();
  if (id <= 0)
    return nullptr;
  if (get_as<int32_t>("next_id"_key, 1) <= id)
    (*this)["next_id"_key] = id + 1;
  set_collection_entry(*this, "elements"_key, element_key(id), dynamic_ptr{std::static_pointer_cast<dynamic>(element)});
  return find_element(id);
}

bool sketch_layer::remove_element(int32_t id) {
  if (!find_element(id))
    return false;
  remove_collection_entry(*this, "elements"_key, element_key(id));
  return true;
}

bool sketch_layer::clamp_limits() {
  bool changed = false;
  auto all = elements();
  while (all.size() > sketch_limits::kMaxElements) {
    auto* worst = *std::max_element(all.begin(), all.end(),
        [](const sketch_element* a, const sketch_element* b) { return a->id() < b->id(); });
    remove_element(worst->id());
    all = elements();
    changed = true;
  }
  for (auto* e : all)
    changed = e->clamp_limits() || changed;
  return changed;
}

std::vector<std::pair<std::string, sketch_layer*>> sketch_layers(const scene& s) {
  std::vector<std::pair<std::string, sketch_layer*>> out;
  s.for_each_layer_ordered([&out](key_t key, layer& l) {
    if (auto* sl = dynamic_cast<sketch_layer*>(&l))
      out.emplace_back(layer_name(key, l), sl);
  });
  return out;
}

std::optional<key_t> sketch_layer_key(const scene& s, const sketch_layer* layer) {
  std::optional<key_t> found;
  s.for_each_layer_ordered([&](key_t k, ::bdg::genie::layer& l) {
    if (&l == layer)
      found = k;
  });
  return found;
}

sketch_layer* find_sketch_layer_by_key(const scene& s, key_t key) {
  sketch_layer* found = nullptr;
  s.for_each_layer_ordered([&](key_t k, ::bdg::genie::layer& l) {
    if (k.id == key.id)
      found = dynamic_cast<sketch_layer*>(&l);
  });
  return found;
}

std::string sketch_layer_name(const scene& s, const sketch_layer* layer) {
  for (auto& [n, l] : sketch_layers(s))
    if (l == layer)
      return n;
  return {};
}

sketch_layer* find_sketch_layer(const scene& s, std::string_view name) {
  std::string want = lower_trimmed(name);
  for (auto& [n, l] : sketch_layers(s))
    if (lower_trimmed(n) == want)
      return l;
  return nullptr;
}

bool sketch_name_available(const scene& s, std::string_view name, const sketch_layer* ignore) {
  std::string want = lower_trimmed(name);
  if (want.empty())
    return false;
  for (auto& [n, l] : sketch_layers(s))
    if (l != ignore && lower_trimmed(n) == want)
      return false;
  return true;
}

std::string unique_sketch_name(const scene& s, const std::string& base) {
  if (sketch_name_available(s, base))
    return base;
  for (int i = 2;; ++i) {
    std::string candidate = base + " " + std::to_string(i);
    if (sketch_name_available(s, candidate))
      return candidate;
  }
}

sketch_layer* create_sketch_layer(scene& s, const std::string& name) {
  std::string unique = unique_sketch_name(s, name.empty() ? std::string{"Sketch"} : name);
  auto layer_ptr = dynamic::instantiate<sketch_layer>("genie"_key, "SketchLayer"_key);
  (*layer_ptr)["name"_key] = unique;
  // Sketch layers draw above game layers whatever their order; keep the
  // order past every existing layer so sketches order among themselves.
  int32_t top = 0;
  s.for_each_layer_ordered([&top](key_t, layer& l) { top = std::max(top, l.get_as<int32_t>("order"_key, 0)); });
  (*layer_ptr)["order"_key] = top + 1;
  // Layer keys are one-way hashes: register the readable name so the Hierarchy
  // and MCP show it (scene::load() does the same from the saved "name").
  const std::string key_name = s.free_layer_key(unique);
  register_key_name(key_t{key_name}.id, key_name);
  s.add_layer(key_t{key_name}, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_ptr)});
  if (s.get_as<std::string>("active_sketch"_key, std::string{}).empty())
    s["active_sketch"_key] = unique;
  return layer_ptr.get();
}

void clamp_sketch_limits(scene& s) {
  for (auto& [n, l] : sketch_layers(s))
    l->clamp_limits();
}

void register_sketch_layer() {
  auto proto = dynamic_ptr{"SketchLayer"_rkey, {}};
  proto->addField("elements"_rkey, field{dynamic_ptr{key_t{0U}, {}}, attr<DisplayName>("Elements"),
                                        attr<Description>("The drawn elements of this sketch."),
                                        attr<Category>("Content"), attr<Hidden>()});
  proto->addField("next_id"_rkey, field{int32_t{1}, attr<DisplayName>("Next Id"),
                                       attr<Description>("Id the next element receives; ids are never reused."),
                                       attr<Category>("Content"), attr<Hidden>()});
  proto->addField("opacity"_rkey, field{0.9f, attr<DisplayName>("Opacity"), attr<Range>(0.0, 1.0),
                                       attr<Description>("Whole-sketch fade so the scene shows through."),
                                       attr<Category>("Behavior")});
  proto->addField("view"_rkey,
      field{"Ground"_rkey, attr<DisplayName>("View"),
          attr<Description>("The view the sketch is drawn for: the ground (top and isometric views), or a vertical "
                            "sheet facing a side view."),
          attr<Enum>(Enum::table{{"Ground", 0}, {"North", 1}, {"East", 2}, {"South", 3}, {"West", 4}}),
          attr<Category>("Behavior")});
  proto->addField("depth"_rkey, field{0.0f, attr<DisplayName>("Depth"),
                                     attr<Description>("Side sketches: how far the sheet stands from the world origin "
                                                       "towards the viewer, world units."),
                                     attr<Category>("Behavior")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sketch Layer"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A named hand-drawn sketch overlaid on the scene: vector shapes, symbols and notes the "
                        "user draws to show an agent where things should go. World space, editor only."));
  dynamic::addClass("genie"_key, std::move(proto), "Layer"_key,
      dynamic::make_factory<sketch_layer>("genie"_key, "SketchLayer"_key));
}

} // namespace bdg::genie
