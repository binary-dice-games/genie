// MIT License © 2026 Binary Dice Games
/// @file config.cpp
#include "src/config/config.hpp"

#include <fstream>
#include <sstream>

namespace bdg::genie::config {

namespace {

// Function-local static: value-initialised to a real, empty `dynamic`
// (`dynamic_ptr`'s own default-argument constructor, not a null
// `shared_ptr`) the first time either load() or root() runs, so root()
// never needs to special-case "never loaded".
bison::dynamic_ptr& storage() {
  static bison::dynamic_ptr root{};
  return root;
}

} // namespace

void load(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    // Expected for the default path when no config file was authored --
    // leave every parameter at its caller-supplied default.
    storage() = bison::dynamic_ptr{};
    return;
  }

  std::ostringstream buffer;
  buffer << in.rdbuf();
  storage() = bison::extensions::from_json(buffer.str());
}

const bison::dynamic& root() {
  return *storage();
}

} // namespace bdg::genie::config
