// MIT License © 2026 Binary Dice Games
/**
 * @file stb_impl.cpp
 * @brief Single translation unit providing the stb_image/stb_image_write/
 *        stb_rect_pack/stb_image_resize2 implementations for
 *        `genie_toolchains` (`texture_atlas_toolchain.cpp`'s image decode/
 *        encode/pack/downscale needs).
 *
 * Deliberately its own tiny .cpp, never included alongside the
 * `*_IMPLEMENTATION` macros anywhere else in this target -- these headers
 * generate real function bodies once the macro is defined, so exactly one
 * translation unit per final binary may define it. `genie_toolchains` is
 * never linked into the same binary as wish's own `web_renderer.cpp` (the
 * only other place in this tree that defines `STB_IMAGE_IMPLEMENTATION`) --
 * see src/CMakeLists.txt's comment on `genie_toolchains`' stb include path
 * for why that's safe.
 */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_RECT_PACK_IMPLEMENTATION
#define STB_IMAGE_RESIZE_IMPLEMENTATION

#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#include <stb_rect_pack.h>
