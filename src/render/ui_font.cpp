// MIT License © 2026 Binary Dice Games
/// @file ui_font.cpp
/// @brief Implementation of ui_font.hpp.
#include "src/render/ui_font.hpp"

#include <imgui.h>
#include <miniz.h>
#include <miniz_zip.h>

#include <cstddef>
#include <cstdio>

namespace bdg::wish {

// Defined in wish's generated embedded_resources.cpp (the archive
// resource_store::extract_to() unpacks into every session's res/ folder).
extern const unsigned char g_resource_archive_data[];
extern const std::size_t g_resource_archive_size;

} // namespace bdg::wish

namespace bdg::genie {

namespace {

constexpr const char* kUiFontEntry = "fonts/default.ttf";

/// The font file's bytes, allocated with IM_ALLOC for the atlas to own, or
/// nullptr.
void* read_ui_font(std::size_t& size) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_mem(&zip, wish::g_resource_archive_data, wish::g_resource_archive_size, 0))
    return nullptr;
  void* data = nullptr;
  mz_zip_archive_file_stat st{};
  const int index = mz_zip_reader_locate_file(&zip, kUiFontEntry, nullptr, 0);
  if (index >= 0 && mz_zip_reader_file_stat(&zip, static_cast<mz_uint>(index), &st)) {
    size = static_cast<std::size_t>(st.m_uncomp_size);
    data = IM_ALLOC(size);
    if (!mz_zip_reader_extract_to_mem(&zip, static_cast<mz_uint>(index), data, size, 0)) {
      IM_FREE(data);
      data = nullptr;
    }
  }
  mz_zip_reader_end(&zip);
  return data;
}

} // namespace

ImFont* add_ui_font(float size_px) {
  ImFontAtlas* atlas = ImGui::GetIO().Fonts;
  ImFontConfig config;
  std::size_t size = 0;
  if (void* data = read_ui_font(size)) {
    std::snprintf(config.Name, sizeof(config.Name), "%s", kUiFontEntry);
    return atlas->AddFontFromMemoryTTF(data, static_cast<int>(size), size_px, &config);
  }
  std::fprintf(stderr, "[genie] embedded UI font %s is missing; using ImGui's built-in font\n", kUiFontEntry);
  config.SizePixels = size_px;
  return atlas->AddFontDefault(&config);
}

} // namespace bdg::genie
