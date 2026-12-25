// MIT License © 2026 Binary Dice Games
/**
 * @file shader_compile.hpp
 * @brief Compiling and validating the GLSL the `shader` and `postfx`
 *        toolchains generate: `glslc` to SPIR-V, `glslangValidator` for the
 *        GLSL 3.30 and ES 3.00 forms (spec/62_shader_thumbnails/DESIGN.md
 *        section 3.2).
 */
#pragma once

#include <filesystem>
#include <string>

namespace bdg::genie::toolchains {

/// @brief @p s in double quotes, as one shell argument.
std::string quote(const std::string& s);

/// @brief Runs @p command with stdout/stderr captured into @p log, through
///        the temporary file @p log_path. @return Its exit status.
int run_captured(std::string command, const std::filesystem::path& log_path, std::string& log);

/// @brief Reads @p path as bytes. @return Whether it could be read.
bool read_text(const std::filesystem::path& path, std::string& out);

/// @brief Writes @p text to @p path. @return Whether it could be written.
bool write_text(const std::filesystem::path& path, const std::string& text);

/// @brief One generated shader on its way through the tools.
struct shader_unit {
  std::string glslc_path;
  std::string validator_path;       ///< `glslangValidator`; empty: not validated.
  std::filesystem::path output_dir; ///< Also holds the temporary files.
  std::string stem;                 ///< Output file name without `.frag.*`.
  std::string label;                ///< How errors name it (`pass "main"`).
  std::string author_path;          ///< Replaces temporary paths in errors.
};

/// @brief Whether @p validator_path runs (its absence skips validation).
bool validator_available(const std::string& validator_path, const std::filesystem::path& log_path);

/// @brief Compiles the complete `#version 450` text @p glsl450 to
///        `<stem>.frag.spv`, set in @p spv_out.
bool compile_spirv(const shader_unit& unit, const std::string& glsl450, std::filesystem::path& spv_out,
    std::string& error);

/// @brief Writes the complete `#version 330 core` text @p glsl330 to
///        `<stem>.frag.glsl`, set in @p glsl_out, and validates it and its
///        GLSL ES 3.00 rewrite when `unit.validator_path` is set.
bool write_glsl(const shader_unit& unit, const std::string& glsl330, std::filesystem::path& glsl_out,
    std::string& error);

} // namespace bdg::genie::toolchains
