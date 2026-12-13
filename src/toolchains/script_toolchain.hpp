// MIT License © 2026 Binary Dice Games
/**
 * @file script_toolchain.hpp
 * @brief genie::toolchains::script_toolchain -- syntax-checks a Python game
 *        script and installs it for the runtime (spec/23_scripting/DESIGN.md
 *        section 6.1, spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <string>

namespace bdg::genie::toolchains {

/**
 * Registered under `"script"`. Expects one `"script"` source role naming a
 * `.py` file; rejects files over 1 MiB or not valid UTF-8, compiles the
 * source in the same sandboxed PocketPy VM the engine uses (so a syntax
 * error fails the build with `file:line`), and copies it to
 * `<output_name>.py`. The engine still compiles the source at runtime.
 */
class script_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "script";
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Compile @p source without running it.
/// @return Empty if it compiles, else the traceback (@p filename in it).
std::string check_script_source(const std::string& source, const std::string& filename);

/// @brief Registers a `script_toolchain` under `"script"` into @p registry.
void register_script_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
