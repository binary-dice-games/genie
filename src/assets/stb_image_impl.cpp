// MIT License © 2026 Binary Dice Games
/// @file stb_image_impl.cpp
/// @brief stb_image's implementation for builds without wish's web
///        renderer.
///
/// genie_core decodes images with stb_image (texture_asset.cpp,
/// genie_ui_renderer.cpp, sdl3_gl_renderer.cpp) but only includes its
/// header; the implementation normally comes from wish's
/// src/web/web_renderer.cpp (WISH_ENABLE_WEB). Builds with that off -- the
/// browser build, spec/20_webassembly/DESIGN.md -- compile this file
/// instead (see src/CMakeLists.txt), so the symbols are defined once.
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
