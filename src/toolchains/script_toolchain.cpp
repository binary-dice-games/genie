// MIT License © 2026 Binary Dice Games
/// @file script_toolchain.cpp
#include "src/toolchains/script_toolchain.hpp"
#include "src/scripting/script_vm.hpp"

#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

constexpr std::size_t kMaxScriptBytes = 1u << 20;

bool valid_utf8(const std::string& text) {
  std::size_t i = 0;
  while (i < text.size()) {
    auto c = static_cast<unsigned char>(text[i]);
    int len = c < 0x80     ? 1
        : (c >> 5) == 0x6  ? 2
        : (c >> 4) == 0xE  ? 3
        : (c >> 3) == 0x1E ? 4
                           : 0;
    if (len == 0 || c == 0 || i + static_cast<std::size_t>(len) > text.size())
      return false;
    for (int k = 1; k < len; ++k)
      if ((static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) >>
           6) != 0x2)
        return false;
    i += static_cast<std::size_t>(len);
  }
  return true;
}

/// One VM for every check: process() runs on a thread pool, and VM slots
/// are a process-wide resource (spec/23_scripting/DESIGN.md section 10).
script_result check(const std::string& source, const std::string& filename) {
  static std::mutex m;
  static std::shared_ptr<script_vm> vm;
  std::lock_guard lock(m);
  if (!vm)
    vm = script_vm::create();
  return vm->compile_check(source, filename);
}

} // namespace

bool script_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("script");
  if (it == input.sources.end()) {
    error = "script toolchain requires a \"script\" source";
    return false;
  }
  const auto& source = it->second;
  std::error_code ec;
  auto size = std::filesystem::file_size(source, ec);
  if (ec || size > kMaxScriptBytes) {
    error = source.string() + (ec ? ": cannot read" : ": larger than 1 MiB");
    return false;
  }
  std::ifstream file(source, std::ios::binary);
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!valid_utf8(text)) {
    error = source.string() + ": not valid UTF-8";
    return false;
  }
  script_result r = check(text, source.filename().string());
  if (!r.ok) {
    error = source.string() + ": " + r.error;
    return false;
  }
  auto out = input.output_dir / (input.output_name + ".py");
  std::filesystem::copy_file(
      source, out, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    error = "failed copying to " + out.string() + ": " + ec.message();
    return false;
  }
  outputs.push_back(out);
  return true;
}

std::string check_script_source(const std::string& source, const std::string& filename) {
  script_result r = check(source, filename);
  return r.ok ? std::string{} : r.error;
}

void register_script_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<script_toolchain>());
}

} // namespace bdg::genie::toolchains
