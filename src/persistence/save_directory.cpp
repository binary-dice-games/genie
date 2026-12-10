// MIT License © 2026 Binary Dice Games
/**
 * @file save_directory.cpp
 * @brief Save directory resolution (spec/43_persistence section 5.2).
 */
#include "src/persistence/save_directory.hpp"

#include "src/persistence/save_manager.hpp"
#include "src/server/project.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/threading.h>
#endif

#include <fstream>
#include <sstream>

namespace bdg::genie {

std::filesystem::path save_directory_for(
    const project* proj,
    bool editor_mode,
    const std::filesystem::path& sandbox_dir) {
  const std::filesystem::path fallback = sandbox_dir / "genie" / "saves";
  const std::filesystem::path configured = default_save_directory({});
  if (!configured.empty())
    return configured;
  if (!proj)
    return fallback;
#ifdef __EMSCRIPTEN__
  (void)editor_mode; // the page's files vanish on reload: always IndexedDB
  return std::filesystem::path{"/genie/saves"};
#else
  if (editor_mode)
    return proj->root / kProjectLocalDir / "saves";
  if (char* pref =
          SDL_GetPrefPath(proj->organization.c_str(), proj->name.c_str())) {
    std::filesystem::path dir = std::filesystem::path{pref} / "saves";
    SDL_free(pref);
    return dir;
  }
  return fallback;
#endif
}

void mount_save_storage() {
#ifdef __EMSCRIPTEN__
  // clang-format off
  EM_ASM({
    try { FS.mkdir('/genie'); } catch (e) {}
    try { FS.mkdir('/genie/saves'); } catch (e) {}
    FS.mount(IDBFS, {}, '/genie/saves');
    FS.syncfs(true, function(err) {
      if (err) console.warn('[genie] reading saved games failed: ' + err);
    });
  });
  // clang-format on
#endif
}

void sync_save_storage() {
#ifdef __EMSCRIPTEN__
  // clang-format off
  MAIN_THREAD_ASYNC_EM_ASM({
    FS.syncfs(false, function(err) {
      if (err) console.warn('[genie] storing saved games failed: ' + err);
    });
  });
  // clang-format on
#endif
}

void ignore_project_local_dir(const std::filesystem::path& project_root) {
  const auto file = project_root / ".gitignore";
  std::string text;
  {
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    text = ss.str();
  }
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line == ".genie/" || line == ".genie" || line == "/.genie/" ||
        line == "/.genie")
      return;
  }
  std::ofstream out(file, std::ios::binary | std::ios::app);
  if (!text.empty() && text.back() != '\n')
    out << '\n';
  out << ".genie/\n";
}

} // namespace bdg::genie
