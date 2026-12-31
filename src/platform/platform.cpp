// MIT License © 2026 Binary Dice Games
/// @file platform.cpp
#include "src/platform/platform.hpp"

#include <SDL3/SDL_cpuinfo.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace bdg::genie::platform {

namespace {

constexpr const char* kSystems[] = {"windows", "linux", "macos", "android", "ios", "browser"};
constexpr const char* kQualities[] = {"low", "medium", "high"};

template <typename Names>
bool contains(const Names& names, const std::string& name) {
  return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

std::vector<std::string> split_tags(const std::string& text) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t comma = std::min(text.find(',', start), text.size());
    std::string tag = text.substr(start, comma - start);
    tag.erase(0, tag.find_first_not_of(' '));
    tag.erase(tag.find_last_not_of(' ') + 1);
    if (!tag.empty())
      out.push_back(std::move(tag));
    start = comma + 1;
  }
  return out;
}

/// Sets @p slot to @p tag, unless another tag of its kind was given before.
void choose(std::string& slot, const std::string& tag) {
  if (!slot.empty() && slot != tag)
    throw std::runtime_error("\"" + slot + "\" and \"" + tag + "\" exclude each other");
  slot = tag;
}

info& storage() {
  static info platform = detect();
  return platform;
}

} // namespace

std::vector<std::string> info::tags() const {
  std::vector<std::string> out{mobile ? "mobile" : "desktop", os};
  if (touch)
    out.push_back("touch");
  out.push_back(quality);
  return out;
}

bool info::has(const std::string& tag) const {
  return contains(tags(), tag);
}

const std::vector<std::string>& all_tags() {
  static const std::vector<std::string> tags = [] {
    std::vector<std::string> out{"desktop", "mobile"};
    out.insert(out.end(), std::begin(kSystems), std::end(kSystems));
    out.push_back("touch");
    out.insert(out.end(), std::begin(kQualities), std::end(kQualities));
    return out;
  }();
  return tags;
}

bool is_tag(const std::string& tag) {
  return contains(all_tags(), tag);
}

info detect() {
  info out;
#if defined(__EMSCRIPTEN__)
  out.os = "browser";
  // clang-format off
  // iPads say they are Macs, but Macs have no touch screen.
  out.mobile = MAIN_THREAD_EM_ASM_INT({
    if (navigator.userAgentData && navigator.userAgentData.mobile) return 1;
    if (/Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent)) return 1;
    return /Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1 ? 1 : 0;
  }) != 0;
  // The main pointer: a laptop that also has a touch screen says "fine".
  out.touch = MAIN_THREAD_EM_ASM_INT({
    return typeof matchMedia === 'function' && matchMedia('(pointer: coarse)').matches ? 1 : 0;
  }) != 0;
  // Not in every browser: 0 is unknown.
  out.memory_mb = MAIN_THREAD_EM_ASM_INT({ return Math.round((navigator['deviceMemory'] || 0) * 1024); });
  out.cpu_cores = MAIN_THREAD_EM_ASM_INT({ return navigator.hardwareConcurrency || 0; });
  // clang-format on
#else
#if defined(_WIN32)
  out.os = "windows";
#elif defined(__ANDROID__)
  out.os = "android";
#elif defined(__APPLE__)
#if TARGET_OS_IPHONE
  out.os = "ios";
#else
  out.os = "macos";
#endif
#else
  out.os = "linux";
#endif
  out.mobile = out.touch = out.os == "android" || out.os == "ios";
  out.cpu_cores = SDL_GetNumLogicalCPUCores();
  out.memory_mb = SDL_GetSystemRAM();
#endif
  out.quality = estimate_quality(out);
  return out;
}

std::string estimate_quality(const info& machine) {
  const int32_t cores = machine.cpu_cores, memory = machine.memory_mb;
  // A little under 3, 4 and 8 GB: systems keep some of it for themselves.
  if ((cores > 0 && cores <= 2) || (memory > 0 && memory < (machine.mobile ? 2800 : 3700)))
    return "low";
  if (machine.mobile || (cores > 0 && cores <= 4) || (memory > 0 && memory < 7400))
    return "medium";
  return "high";
}

info with_tags(info base, const std::string& tags) {
  std::string os, form, quality;
  bool touch = false;
  for (const std::string& tag : split_tags(tags)) {
    if (contains(kSystems, tag))
      choose(os, tag);
    else if (contains(kQualities, tag))
      choose(quality, tag);
    else if (tag == "mobile" || tag == "desktop")
      choose(form, tag);
    else if (tag == "touch")
      touch = true;
    else {
      std::string known;
      for (const std::string& name : all_tags())
        known += (known.empty() ? "" : ", ") + name;
      throw std::runtime_error("unknown platform tag \"" + tag + "\" (expected " + known + ")");
    }
  }
  const bool phone_os = os == "android" || os == "ios";
  if (phone_os && form == "desktop")
    throw std::runtime_error("\"" + os + "\" and \"desktop\" exclude each other");
  if (!os.empty() && !phone_os && os != "browser" && form == "mobile")
    throw std::runtime_error("\"" + os + "\" and \"mobile\" exclude each other");

  info out = base;
  if (!os.empty())
    out.os = os;
  else if (form == "mobile" && !base.mobile && base.os != "browser")
    out.os = "android"; // a phone runs no desktop system
  if (phone_os || form == "mobile")
    out.mobile = out.touch = true;
  else if (form == "desktop" || (!os.empty() && os != "browser"))
    out.mobile = out.touch = false;
  if (form == "desktop" && os.empty() && (base.os == "android" || base.os == "ios"))
    out.os = "linux";
  if (touch)
    out.touch = true;
  if (!quality.empty())
    out.quality = quality;
  else if (out.mobile && !base.mobile)
    out.quality = "medium";
  out.simulated = base.simulated || out != base;
  return out;
}

const info& current() {
  return storage();
}

void set_current(info platform) {
  storage() = std::move(platform);
}

std::vector<bison::dynamic_ptr> settings_layers(const bison::dynamic_ptr& platforms, const info& platform) {
  std::vector<bison::dynamic_ptr> out;
  if (!platforms)
    return out;
  for (const std::string& tag : platform.tags())
    if (const auto* group = platforms->findField<bison::dynamic_ptr>(bison::key_t{tag}); group && *group)
      out.push_back(*group);
  return out;
}

} // namespace bdg::genie::platform
