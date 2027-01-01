// MIT License © 2026 Binary Dice Games
/// @file genie_shaders.cpp
/// @brief Wraps the generated SPIR-V byte-array headers (built by
///        cmake/CompileShader.cmake from src/imgui/shaders/*.glsl) as
///        std::vector<uint8_t>, so genie_ui_renderer.cpp never needs to
///        reference the generated headers' build-directory paths directly.
#include "src/imgui/genie_shaders.hpp"

#include "geometry_filter_frag_spv.h"
#include "geometry_frag_spv.h"
#include "geometry_vert_spv.h"
#include "lighting_ambient_frag_spv.h"
#include "lighting_frag_spv.h"
#include "lighting_lit_frag_spv.h"
#include "lighting_targets_frag_spv.h"
#include "lighting_vert_spv.h"
#include "shadow_blur_frag_spv.h"
#include "shadow_erase_frag_spv.h"
#include "shadow_stamp_ground_frag_spv.h"
#include "shadow_stamp_receive_frag_spv.h"
#include "shadow_stamp_vert_spv.h"
#include "aux_vert_spv.h"
#include "aux_frag_spv.h"
#include "post_compose_frag_spv.h"
#include "post_resolve_frag_spv.h"
#include "post_present_frag_spv.h"
#include "post_region_frag_spv.h"

namespace bdg::genie {

const std::vector<uint8_t>& geometry_vert_spv() {
  static const std::vector<uint8_t> kBytes(geometry_vert_spv_bytes, geometry_vert_spv_bytes + geometry_vert_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& geometry_frag_spv() {
  static const std::vector<uint8_t> kBytes(geometry_frag_spv_bytes, geometry_frag_spv_bytes + geometry_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& geometry_filter_frag_spv() {
  static const std::vector<uint8_t> kBytes(
      geometry_filter_frag_spv_bytes, geometry_filter_frag_spv_bytes + geometry_filter_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& lighting_vert_spv() {
  static const std::vector<uint8_t> kBytes(lighting_vert_spv_bytes, lighting_vert_spv_bytes + lighting_vert_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& lighting_frag_spv() {
  static const std::vector<uint8_t> kBytes(lighting_frag_spv_bytes, lighting_frag_spv_bytes + lighting_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& lighting_targets_frag_spv() {
  static const std::vector<uint8_t> kBytes(lighting_targets_frag_spv_bytes, lighting_targets_frag_spv_bytes + lighting_targets_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& lighting_lit_frag_spv() {
  static const std::vector<uint8_t> kBytes(lighting_lit_frag_spv_bytes, lighting_lit_frag_spv_bytes + lighting_lit_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& lighting_ambient_frag_spv() {
  static const std::vector<uint8_t> kBytes(lighting_ambient_frag_spv_bytes, lighting_ambient_frag_spv_bytes + lighting_ambient_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& shadow_stamp_vert_spv() {
  static const std::vector<uint8_t> kBytes(shadow_stamp_vert_spv_bytes, shadow_stamp_vert_spv_bytes + shadow_stamp_vert_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& shadow_stamp_ground_frag_spv() {
  static const std::vector<uint8_t> kBytes(shadow_stamp_ground_frag_spv_bytes, shadow_stamp_ground_frag_spv_bytes + shadow_stamp_ground_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& shadow_stamp_receive_frag_spv() {
  static const std::vector<uint8_t> kBytes(shadow_stamp_receive_frag_spv_bytes, shadow_stamp_receive_frag_spv_bytes + shadow_stamp_receive_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& shadow_erase_frag_spv() {
  static const std::vector<uint8_t> kBytes(shadow_erase_frag_spv_bytes, shadow_erase_frag_spv_bytes + shadow_erase_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& shadow_blur_frag_spv() {
  static const std::vector<uint8_t> kBytes(shadow_blur_frag_spv_bytes, shadow_blur_frag_spv_bytes + shadow_blur_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& post_compose_frag_spv() {
  static const std::vector<uint8_t> kBytes(post_compose_frag_spv_bytes, post_compose_frag_spv_bytes + post_compose_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& post_resolve_frag_spv() {
  static const std::vector<uint8_t> kBytes(post_resolve_frag_spv_bytes, post_resolve_frag_spv_bytes + post_resolve_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& post_present_frag_spv() {
  static const std::vector<uint8_t> kBytes(post_present_frag_spv_bytes, post_present_frag_spv_bytes + post_present_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& post_region_frag_spv() {
  static const std::vector<uint8_t> kBytes(post_region_frag_spv_bytes, post_region_frag_spv_bytes + post_region_frag_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& aux_vert_spv() {
  static const std::vector<uint8_t> kBytes(aux_vert_spv_bytes, aux_vert_spv_bytes + aux_vert_spv_bytes_size);
  return kBytes;
}

const std::vector<uint8_t>& aux_frag_spv() {
  static const std::vector<uint8_t> kBytes(aux_frag_spv_bytes, aux_frag_spv_bytes + aux_frag_spv_bytes_size);
  return kBytes;
}

} // namespace bdg::genie
