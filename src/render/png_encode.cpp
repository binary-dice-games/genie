// MIT License © 2026 Binary Dice Games
/// @file png_encode.cpp
/// @brief Implementation of genie::encode_png_rgba (png_encode.hpp).
#include "src/render/png_encode.hpp"

// Static (file-local) stb_image_write functions: see png_encode.hpp.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace bdg::genie {

std::vector<uint8_t>
encode_png_rgba(const uint8_t* rgba, int width, int height, int row_bytes) {
  std::vector<uint8_t> png_bytes;
  auto write_cb = [](void* ctx, void* data, int size) {
    auto* out = static_cast<std::vector<uint8_t>*>(ctx);
    const auto* bytes = static_cast<uint8_t*>(data);
    out->insert(out->end(), bytes, bytes + size);
  };
  if (!stbi_write_png_to_func(
          write_cb, &png_bytes, width, height, 4, rgba, row_bytes))
    png_bytes.clear();
  return png_bytes;
}

} // namespace bdg::genie
