// MIT License © 2026 Binary Dice Games
/**
 * @file config.hpp
 * @brief Process-wide, read-only runtime configuration: parameters loaded
 *        once at startup from a JSON file (default "./genie.json") into a
 *        `bison::dynamic` tree that any thread can read afterward with no
 *        locking.
 *
 * Unlike every other manager in the engine (`asset_manager`, `scene_manager`,
 * ...), this is a single process-global instance rather than a per-session
 * one: it exists to answer questions like "what's the configured video
 * resolution?" from code that has no `genie::context` in scope (e.g.
 * renderer setup in `main()`, before a session exists). The structure of the
 * config file is not rigid -- unknown keys are simply never looked up, and
 * `get_as()` returns a caller-supplied default for any parameter that isn't
 * set, so new config keys never need a schema change here.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::config {

/**
 * @brief Load @p path as JSON and replace the process-wide config tree.
 *
 * Must be called once, before any other thread starts reading config values
 * -- typically the first thing `main()` does after parsing command-line
 * flags. After `load()` returns, `root()`/`get_as()` are safe to call
 * concurrently from any thread with no synchronization, because the loaded
 * tree is never mutated again until (if ever) a later `load()` call, which
 * must likewise happen with no concurrent readers.
 *
 * A missing file at @p path is not an error: it's the expected case for the
 * default path when no config file was authored, so the config tree is left
 * empty and every `get_as()` call simply returns its default.
 *
 * @param path Filesystem path to a JSON document, e.g. "./genie.json".
 * @throws std::exception if @p path exists but its contents don't parse as
 *         a JSON object (see `bison::extensions::from_json()`).
 */
void load(const std::string& path);

/**
 * @brief The process-wide config tree, as loaded by the most recent `load()`
 *        call, or an empty `dynamic` if `load()` was never called.
 *
 * Safe to call from any thread with no locking, subject to `load()`'s
 * threading contract above.
 */
/**
 * @brief Read @p path as one config layer for `load_layers()`.
 * @return The parsed JSON tree, or an empty tree if @p path doesn't exist.
 * @throws std::exception if the file exists but isn't valid JSON (the same
 *         contract as `load()`).
 */
bison::dynamic_ptr read_file(const std::string& path);

/**
 * @brief Replace the process-wide config tree with @p layers merged in
 *        order, later layers overriding earlier ones key by key.
 *
 * Objects merge recursively (`{"video": {"width": 1}}` then
 * `{"video": {"height": 2}}` gives both keys); any other value, arrays
 * included, replaces the earlier one. The layers themselves are never
 * modified. Same threading contract as `load()`: call once, before any
 * other thread reads config. The `genie` app passes the project's
 * `"settings"` then the `--config` file (spec/26_genie_app_and_demos/DESIGN.md
 * section 3.3).
 */
void load_layers(const std::vector<bison::dynamic_ptr>& layers);

const bison::dynamic& root();

/**
 * @brief How many times the process-wide tree has been replaced, plus one.
 *        Code that reads values every frame reads them again only when this
 *        changes (spec/66 CPU-7). Never 0.
 */
uint64_t revision();

/**
 * @brief Read one config value by dotted key path (e.g. "video.width"),
 *        walking one nested object per path segment.
 *
 * Returns @p dflt if any segment of @p dotted_path is absent, a segment
 * before the last one isn't a nested object, or the final value isn't a
 * @p T -- so an unset or unrecognized parameter always yields a
 * well-defined default instead of throwing.
 *
 * @tparam T          Requested scalar type (`bool`/`int32_t`/`float`/
 *                     `std::string`/...) -- see `bison::field::get_as()`.
 * @param dotted_path  e.g. "video.width" for `{"video": {"width": ...}}`.
 * @param dflt         Value returned when the path can't be resolved.
 */
template <typename T>
T get_as(const std::string& dotted_path, T dflt = T{}) {
  const bison::dynamic* cur = &root();
  size_t start = 0;
  while (true) {
    size_t dot = dotted_path.find('.', start);
    std::string segment = dotted_path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
    bison::key_t key{segment};
    if (dot == std::string::npos)
      return cur->get_as<T>(key, dflt);

    auto* child = cur->findField<bison::dynamic_ptr>(key);
    if (!child || !*child)
      return dflt;
    cur = child->get();
    start = dot + 1;
  }
}

} // namespace bdg::genie::config
