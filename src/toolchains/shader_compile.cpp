// MIT License © 2026 Binary Dice Games
/// @file shader_compile.cpp
#include "src/toolchains/shader_compile.hpp"

#include "src/render/gl_gbuffer_shaders.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace bdg::genie::toolchains {

namespace {

/// @brief Replaces every occurrence of @p from in @p text with @p to.
std::string replace_all(std::string text, const std::string& from, const std::string& to) {
  if (from.empty())
    return text;
  size_t pos = 0;
  while ((pos = text.find(from, pos)) != std::string::npos) {
    text.replace(pos, from.size(), to);
    pos += to.size();
  }
  return text;
}

} // namespace

std::string quote(const std::string& s) {
  return "\"" + s + "\"";
}

int run_captured(std::string command, const std::filesystem::path& log_path, std::string& log) {
  command += " > " + quote(log_path.string()) + " 2>&1";
#ifdef _WIN32
  command = "\"" + command + "\""; // see shader_toolchain.cpp
#endif
  const int ret = std::system(command.c_str());
  std::ifstream file(log_path);
  log.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  file.close();
  std::error_code ec;
  std::filesystem::remove(log_path, ec);
  return ret;
}

bool read_text(const std::filesystem::path& path, std::string& out) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;
  out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return true;
}

bool write_text(const std::filesystem::path& path, const std::string& text) {
#ifdef _WIN32
  // "N": not inherited. Other bake threads spawn compilers; one holding this
  // handle would make our own compiler fail to open the file.
  FILE* file = _wfopen(path.c_str(), L"wbN");
  if (!file)
    return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
  return std::fclose(file) == 0 && ok;
#else
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
  return static_cast<bool>(file);
#endif
}

bool validator_available(const std::string& validator_path, const std::filesystem::path& log_path) {
  std::string log;
  return !validator_path.empty() && run_captured(quote(validator_path) + " --version", log_path, log) == 0;
}

bool compile_spirv(const shader_unit& unit, const std::string& glsl450, std::filesystem::path& spv_out,
    std::string& error) {
  const std::filesystem::path tmp = unit.output_dir / (unit.stem + ".tmp450.frag");
  spv_out = unit.output_dir / (unit.stem + ".frag.spv");
  if (!write_text(tmp, glsl450)) {
    error = "failed writing " + tmp.string();
    return false;
  }
  std::string log;
  const int ret = run_captured(quote(unit.glslc_path) + " -fshader-stage=fragment " + quote(tmp.string()) + " -o " +
          quote(spv_out.string()),
      unit.output_dir / (unit.stem + ".glslc.log"), log);
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  const auto size = std::filesystem::file_size(spv_out, ec);
  if (ret != 0 || ec || size == 0) {
    error = "glslc failed compiling " + unit.label + ":\n" + replace_all(log, tmp.string(), unit.author_path);
    return false;
  }
  return true;
}

bool write_glsl(const shader_unit& unit, const std::string& glsl330, std::filesystem::path& glsl_out,
    std::string& error) {
  glsl_out = unit.output_dir / (unit.stem + ".frag.glsl");
  if (!write_text(glsl_out, glsl330)) {
    error = "failed writing " + glsl_out.string();
    return false;
  }
  if (unit.validator_path.empty())
    return true;
  const std::pair<const char*, std::string> forms[] = {
      {"GLSL 3.30", glsl330},
      {"GLSL ES 3.00", gl_gbuffer_shaders::to_gles300(glsl330)},
  };
  for (const auto& [version, text] : forms) {
    const std::filesystem::path tmp = unit.output_dir / (unit.stem + ".tmpgl.frag");
    write_text(tmp, text);
    std::string log;
    const int ret = run_captured(quote(unit.validator_path) + " " + quote(tmp.string()),
        unit.output_dir / (unit.stem + ".vlog"), log);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (ret != 0) {
      error = unit.label + " is not valid " + version + ":\n" + replace_all(log, tmp.string(), unit.author_path);
      return false;
    }
  }
  return true;
}

} // namespace bdg::genie::toolchains
