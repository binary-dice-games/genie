// MIT License © 2026 Binary Dice Games
/// @file config.cpp
#include "src/config/config.hpp"

#include <atomic>
#include <fstream>
#include <sstream>

namespace bdg::genie::config {

namespace {

std::atomic<uint64_t> g_revision{1};

// Function-local static: value-initialised to a real, empty `dynamic`
// (`dynamic_ptr`'s own default-argument constructor, not a null
// `shared_ptr`) the first time either load() or root() runs, so root()
// never needs to special-case "never loaded".
bison::dynamic_ptr& storage() {
  static bison::dynamic_ptr root{};
  return root;
}

// from_json() turns a JSON array it can't store as a vector field (strings,
// objects) into a dynamic with indexed keys 0..n-1 (plus hidden metadata).
// Key 0 never comes from a name hash, so its presence marks such an array,
// which replaces rather than merges.
bool is_index_array(const bison::dynamic& d) {
  bool has_zero = false;
  d.forEach([&](bison::key_t key, const bison::field&) { has_zero = has_zero || key.id == 0; });
  return has_zero;
}

// Deep-merges @p src into @p dst: an object-valued member merges into the
// same-named object already in @p dst (copied first, so no caller's tree is
// ever mutated), anything else -- scalars, arrays -- replaces it.
void merge_into(bison::dynamic& dst, const bison::dynamic& src) {
  src.forEach([&](bison::key_t key, const bison::field& f) {
    if (const auto* child = f.get<bison::dynamic_ptr>(); child && *child && !is_index_array(**child)) {
      bison::dynamic_ptr merged{};
      if (auto* existing = dst.findField<bison::dynamic_ptr>(key);
          existing && *existing && !is_index_array(**existing))
        merge_into(*merged, **existing);
      merge_into(*merged, **child);
      dst[key] = merged;
    } else {
      dst[key] = f;
    }
  });
}

} // namespace

bison::dynamic_ptr read_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    // Expected for the default path when no config file was authored --
    // an empty layer leaves every parameter at its caller-supplied default.
    return bison::dynamic_ptr{};
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();
  return bison::extensions::from_json(buffer.str());
}

void load_layers(const std::vector<bison::dynamic_ptr>& layers) {
  bison::dynamic_ptr merged{};
  for (const auto& layer : layers)
    if (layer)
      merge_into(*merged, *layer);
  storage() = merged;
  ++g_revision;
}

void load(const std::string& path) {
  load_layers({read_file(path)});
}

const bison::dynamic& root() {
  return *storage();
}

uint64_t revision() {
  return g_revision.load(std::memory_order_relaxed);
}

} // namespace bdg::genie::config
