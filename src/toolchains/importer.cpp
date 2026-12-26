// MIT License © 2026 Binary Dice Games
/// @file importer.cpp
#include "src/toolchains/importer.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <system_error>

#if !defined(_WIN32)
#include <sys/wait.h>
#endif

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

constexpr int kExitMissingModule = 3; ///< import_request.py's EXIT_MISSING_MODULE.

/// @p s as one word of a shell command.
std::string shell_quote(const std::string& s) {
#if defined(_WIN32)
  return "\"" + s + "\"";
#else
  std::string out = "'";
  for (char c : s)
    out += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return out + "'";
#endif
}

/// Runs @p command, passing each line of its output to @p on_line.
/// @return Its exit code, or -1 if it did not start or was killed.
int run_lines(std::string command, const std::function<void(const std::string&)>& on_line) {
  command += " 2>&1";
  std::fflush(nullptr);
#if defined(_WIN32)
  command = "\"" + command + "\""; // cmd.exe strips one outer quote pair
  FILE* pipe = _popen(command.c_str(), "r");
#else
  FILE* pipe = popen(command.c_str(), "r");
#endif
  if (!pipe)
    return -1;
  std::string line;
  const auto flush = [&] {
    if (!line.empty() && on_line)
      on_line(line);
    line.clear();
  };
  for (int c = std::fgetc(pipe); c != EOF; c = std::fgetc(pipe)) {
    if (c == '\n' || c == '\r')
      flush();
    else
      line += static_cast<char>(c);
  }
  flush();
#if defined(_WIN32)
  return _pclose(pipe);
#else
  const int status = pclose(pipe);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

} // namespace

fs::path find_importers_dir(const fs::path& processor_dir) {
  std::error_code ec;
#ifdef GENIE_IMPORTERS_DIR
  if (const fs::path built{GENIE_IMPORTERS_DIR}; fs::exists(built / kImporterRegistryName, ec))
    return built;
#endif
  const fs::path beside = processor_dir / "tools" / "import";
  return !processor_dir.empty() && fs::exists(beside / kImporterRegistryName, ec) ? beside : fs::path{};
}

std::optional<std::map<std::string, importer_info>> read_importers(const fs::path& dir) {
  std::ifstream in(dir / kImporterRegistryName, std::ios::binary);
  if (dir.empty() || !in)
    return std::nullopt;
  try {
    std::map<std::string, importer_info> out;
    const json doc = json::parse(in);
    for (const auto& e : doc.at("importers"))
      out[e.at("name").get<std::string>()] = {dir / e.at("script").get<std::string>(), e.at("version").get<uint32_t>()};
    return out;
  } catch (const json::exception&) {
    return std::nullopt;
  }
}

std::string find_python(const std::string& preferred) {
  std::vector<std::string> candidates{"python3", "python"};
  if (const char* variable = std::getenv("GENIE_PYTHON"); variable && *variable)
    candidates = {variable};
  if (!preferred.empty())
    candidates = {preferred};
  for (const auto& candidate : candidates)
    if (run_lines(shell_quote(candidate) + " --version", {}) == 0)
      return candidate;
  return {};
}

importer_result run_importer(const std::string& python, const fs::path& script, const importer_request& request,
    const std::function<void(const std::string&)>& log) {
  importer_result out;
  const auto utf8 = [](const fs::path& p) {
    const auto text = p.generic_u8string();
    return std::string(text.begin(), text.end());
  };
  const fs::path request_file = request.work_dir / "request.json";
  const fs::path report_file = request.work_dir / "report.json";
  // Through a file: no text of a project reaches a shell.
  json doc{{"name", request.name}, {"options", json::parse(request.options)}, {"base_dir", utf8(request.base_dir)},
      {"assets", utf8(request.assets_dir)}, {"report", utf8(report_file)}, {"sources", json::array()}};
  for (const auto& source : request.sources)
    doc["sources"].push_back(utf8(source));
  {
    std::ofstream file(request_file, std::ios::binary | std::ios::trunc);
    file << doc.dump(2);
    if (!file) {
      out.error = "cannot write " + request_file.string();
      return out;
    }
  }

  std::string last_line, last_error;
  const int code = run_lines(shell_quote(python) + " -u -X utf8 " + shell_quote(script.string()) + " --request " +
          shell_quote(request_file.string()),
      [&](const std::string& line) {
        last_line = line;
        if (line.rfind("error: ", 0) == 0)
          last_error = line.substr(7);
        if (log)
          log(line);
      });
  if (code != 0) {
    out.state = code == kExitMissingModule ? importer_result::status::unavailable : importer_result::status::failed;
    out.error = !last_error.empty() ? last_error
        : !last_line.empty()        ? last_line
                                    : "the importer ended with code " + std::to_string(code);
    return out;
  }
  try {
    std::ifstream file(report_file, std::ios::binary);
    const json report = json::parse(file);
    for (const auto& input : report.at("inputs")) {
      const auto text = input.get<std::string>();
      out.inputs.emplace_back(std::u8string(text.begin(), text.end()));
    }
  } catch (const json::exception&) {
    out.error = "the importer wrote no report";
    return out;
  }
  out.state = importer_result::status::done;
  return out;
}

} // namespace bdg::genie::toolchains
