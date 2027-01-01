// MIT License © 2026 Binary Dice Games
/// @file sdl3_gpu_renderer.cpp
/// @brief Implements sdl3_gpu_renderer (spec/07_rendering/DESIGN.md's
/// "`sdl3_gpu_renderer`" section).
///
/// IMPORTANT: authored without a working local build against real SDL3/
/// ImGui headers (extern/wish's SDL3 submodule was not available while
/// this was written -- see spec/07_rendering/DESIGN.md's "`sdl3_gpu_renderer`"
/// section). Function/struct names below are believed accurate from SDL3's
/// public GPU API and the vendored ImGui version's imgui_impl_sdlgpu3 backend,
/// cross-checked against SDL3's SDL_gpu.h where fetchable, but several details
/// are explicitly flagged inline as needing verification against a real build:
/// exact struct field names for a few less-common types (e.g.
/// SDL_GPUGraphicsPipelineTargetInfo), the SPIR-V descriptor set convention
/// (believed: vertex stage sets 0/1, fragment stage sets 2/3, matching this
/// file's shaders), and ImGui's SDL3-platform-backend GPU entry point's exact
/// name.
#include "src/imgui/ui_scale.hpp"
#include "src/imgui/injected_input.hpp"
#include "src/core/hash.hpp"
#include "src/render/window_scale.hpp"
#include "src/render/sdl3_gpu_renderer.hpp"
#include "src/packaging/vfs.hpp"

#ifdef GENIE_SDL3_GPU_ENABLED

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/render/png_encode.hpp"
#include "src/perf/memory_report.hpp"
#include "src/render/perf_backend.hpp"
#include "src/render/sdl3_window_video.hpp"
#include "src/render/ui_font.hpp"
#include "src/render/window_icon.hpp"

#include <imgui_impl_sdl3.h>
#include <implot.h>
#include <imgui_impl_sdlgpu3.h>

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <stdexcept>

namespace bdg::genie {

namespace {

uint64_t pass_shape_key(const gpu_pass_desc& desc) {
  uint64_t hash = hash_bytes(&desc.width, sizeof(desc.width));
  hash = hash_bytes(&desc.height, sizeof(desc.height), hash);
  hash = hash_bytes(&desc.color_count, sizeof(desc.color_count), hash);
  hash = hash_bytes(&desc.slot, sizeof(desc.slot), hash);
  hash = hash_bytes(&desc.format, sizeof(desc.format), hash);
  return hash;
}

uint64_t pipeline_desc_key(const gpu_pipeline_desc& desc) {
  uint64_t hash = hash_bytes(desc.vertex_shader.bytecode.data(), desc.vertex_shader.bytecode.size());
  hash = hash_bytes(desc.fragment_shader.bytecode.data(), desc.fragment_shader.bytecode.size(), hash);
  hash = hash_bytes(&desc.vertex_stride, sizeof(desc.vertex_stride), hash);
  hash = hash_bytes(&desc.color_target_count, sizeof(desc.color_target_count), hash);
  hash = hash_bytes(&desc.written_color_targets, sizeof(desc.written_color_targets), hash);
  hash = hash_bytes(&desc.blend_mode, sizeof(desc.blend_mode), hash);
  hash = hash_bytes(&desc.target_format, sizeof(desc.target_format), hash);
  hash = hash_bytes(&desc.fragment_shader.sampler_count, sizeof(desc.fragment_shader.sampler_count), hash);
  hash = hash_bytes(&desc.fragment_shader.uniform_buffer_size, sizeof(desc.fragment_shader.uniform_buffer_size), hash);
  for (const gpu_sampler_state& sampler : desc.fragment_shader.samplers)
    hash = hash_bytes(&sampler, sizeof(sampler), hash);
  return hash;
}

SDL_GPUVertexElementFormat to_sdl_format(gpu_vertex_attr::format fmt) {
  switch (fmt) {
    case gpu_vertex_attr::format::float2:
      return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    case gpu_vertex_attr::format::float3:
      return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    case gpu_vertex_attr::format::float4:
      return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    case gpu_vertex_attr::format::ushort2_norm:
      return SDL_GPU_VERTEXELEMENTFORMAT_USHORT2_NORM;
    case gpu_vertex_attr::format::ubyte4_norm:
      return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    case gpu_vertex_attr::format::uint1:
      return SDL_GPU_VERTEXELEMENTFORMAT_UINT;
  }
  return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
}

/// Size of one geometry chunk; a larger upload gets a chunk of its own size.
constexpr uint32_t kGeometryChunkBytes = 4u << 20;
/// Submits whose geometry may be in flight before the oldest is waited for.
constexpr size_t kMaxGeometrySlots = 8;

/// Colour targets a pass can have.
constexpr size_t kMaxColorTargets = 4;

// One shared color format for every G-buffer/lit-result target; there is no
// depth attachment (spec/28_unified_deferred_rendering/DESIGN.md).
constexpr SDL_GPUTextureFormat kColorTargetFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kHdrTargetFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

SDL_GPUTextureFormat to_sdl_target_format(gpu_target_format format) {
  return format == gpu_target_format::RGBA16F ? kHdrTargetFormat : kColorTargetFormat;
}

/// @brief IEEE half -> float (render-target readback of RGBA16F targets).
float half_to_float(uint16_t h) {
  const uint32_t sign = (h & 0x8000u) << 16;
  uint32_t exponent = (h >> 10) & 0x1Fu;
  uint32_t mantissa = h & 0x3FFu;
  uint32_t bits = 0;
  if (exponent == 0) {
    if (mantissa != 0) { // subnormal: normalize
      exponent = 127 - 15 + 1;
      while ((mantissa & 0x400u) == 0) {
        mantissa <<= 1;
        --exponent;
      }
      mantissa &= 0x3FFu;
      bits = sign | (exponent << 23) | (mantissa << 13);
    } else {
      bits = sign;
    }
  } else if (exponent == 31) {
    bits = sign | 0x7F800000u | (mantissa << 13);
  } else {
    bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
  }
  float out;
  std::memcpy(&out, &bits, sizeof(out));
  return out;
}

} // namespace

sdl3_gpu_renderer::sdl3_gpu_renderer(
    const char* title, int width, int height, int font_size, const bdg::wish::render_fn_map& extra_render_fns)
    : imgui_renderer(extra_render_fns), title_(title), width_(width), height_(height), font_size_(font_size) {}

sdl3_gpu_renderer::~sdl3_gpu_renderer() {
  teardown();
}

void sdl3_gpu_renderer::setup() {
  // Closing the window arrives as SDL_EVENT_WINDOW_CLOSE_REQUESTED only, so
  // the editor can ask first; SDL_EVENT_QUIT (Ctrl+C, the OS) always quits.
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
  SDL_Init(SDL_INIT_VIDEO);
  SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  if (fullscreen_)
    flags |= SDL_WINDOW_FULLSCREEN; // desktop-resolution fullscreen
  window_ = SDL_CreateWindow(title_.c_str(), width_, height_, flags);
  if (!window_)
    throw renderer_unavailable(std::string("sdl3_gpu_renderer: SDL_CreateWindow failed: ") + SDL_GetError());
  set_display_scale(SDL_GetWindowDisplayScale(window_));
  scale_window(window_, width_, height_);
  set_genie_window_icon(window_); // best effort

  device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, /*debug_mode=*/false, /*name=*/nullptr);
  if (!device_)
    throw renderer_unavailable(std::string("sdl3_gpu_renderer: SDL_CreateGPUDevice failed: ") + SDL_GetError());

  if (!SDL_ClaimWindowForGPUDevice(device_, window_))
    throw renderer_unavailable(
        std::string("sdl3_gpu_renderer: SDL_ClaimWindowForGPUDevice failed: ") + SDL_GetError());

  SDL_GPUSamplerCreateInfo sampler_info{};
  sampler_info.min_filter = SDL_GPU_FILTER_LINEAR;
  sampler_info.mag_filter = SDL_GPU_FILTER_LINEAR;
  sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
  sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  default_sampler_ = SDL_CreateGPUSampler(device_, &sampler_info);
  // With mipmaps (spec/73_texture_filtering), one per limit; the others read
  // the full-size image only (max_lod 0).
  sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
  for (SDL_GPUSampler*& sampler : mipmap_samplers_) {
    sampler_info.max_lod += 1.0f;
    sampler = SDL_CreateGPUSampler(device_, &sampler_info);
  }
  sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
  sampler_info.max_lod = 0.0f;
  // Point sampling for textures registered via set_texture_filter(Nearest)
  // (pixel-art atlases, spec/13_asset_toolchains/DESIGN.md).
  sampler_info.min_filter = SDL_GPU_FILTER_NEAREST;
  sampler_info.mag_filter = SDL_GPU_FILTER_NEAREST;
  nearest_sampler_ = SDL_CreateGPUSampler(device_, &sampler_info);
  // Repeat-wrapping variants for gpu_shader_desc::samplers overrides (post
  // effects' noise textures, spec/34_post_processing/DESIGN.md section 3.1).
  sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
  sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
  sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
  nearest_repeat_sampler_ = SDL_CreateGPUSampler(device_, &sampler_info);
  sampler_info.min_filter = SDL_GPU_FILTER_LINEAR;
  sampler_info.mag_filter = SDL_GPU_FILTER_LINEAR;
  linear_repeat_sampler_ = SDL_CreateGPUSampler(device_, &sampler_info);

  ImGui::CreateContext();
  ImPlot::CreateContext(); // for Plot widgets (the performance panel)
  ImPlot::CreateContext(); // for Plot widgets (the performance panel)
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  // Docking (wish's DockSpaceViewport/DockSpace elements, already registered
  // via wish::registry::register_all(), src/ui/ui_elements/docking.cpp) is
  // otherwise off by default -- genie's own renderers don't share wish's
  // sdl3_renderer.cpp/web_renderer.cpp setup, so it needs enabling here too.
  // MoveFromTitleBarOnly keeps a click-drag over a Window's *body* -- e.g.
  // the Viewport's borderless scene image -- from also dragging the window
  // (ImGui's default without this flag), while a title-bar drag still moves
  // it and edge-hover resize is unaffected either way.
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  // Editor convention (Godot/Unity): dragging a panel's tab docks it
  // without holding Shift (spec/21_editor_ux/DESIGN.md section 10).
  io.ConfigDockingWithShift = false;
  io.ConfigWindowsMoveFromTitleBarOnly = true;
  ImGui::GetStyle().ScaleAllSizes(ui_scale());
  set_ui_font_size(font_size_);
  add_ui_font(static_cast<float>(font_size_) * ui_scale());

  // NOTE: ImGui's SDL3 platform backend historically exposes
  // InitForSDLRenderer/InitForOpenGL/InitForVulkan/InitForOther entry
  // points; the vendored ImGui version pinned by wish is expected to add
  // an InitForSDLGPU (or an InitForOther-based path) for this backend --
  // confirm the exact symbol against the real vendored imgui_impl_sdl3.h
  // once buildable and adjust this call if it differs.
  ImGui_ImplSDL3_InitForSDLGPU(window_);

  // Vsync is opt-in (set_window_options()): without it, prefer a present
  // mode that never blocks and let the render loop's fps cap pace frames.
  if (!vsync_) {
    for (SDL_GPUPresentMode mode : {SDL_GPU_PRESENTMODE_MAILBOX, SDL_GPU_PRESENTMODE_IMMEDIATE}) {
      if (SDL_WindowSupportsGPUPresentMode(device_, window_, mode)) {
        SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode);
        break;
      }
    }
  }

  swapchain_format_ = SDL_GetGPUSwapchainTextureFormat(device_, window_);

  ImGui_ImplSDLGPU3_InitInfo init_info{};
  init_info.Device = device_;
  init_info.ColorTargetFormat = swapchain_format_;
  init_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
  ImGui_ImplSDLGPU3_Init(&init_info);
}

void sdl3_gpu_renderer::teardown() {
  for (auto& [key, group] : target_groups_)
    destroy_target_group(group);
  target_groups_.clear();
  for (auto& [key, group] : persistent_groups_)
    destroy_target_group(group);
  persistent_groups_.clear();

  for (auto& [key, compiled] : pipeline_cache_) {
    if (compiled.pipeline)
      SDL_ReleaseGPUGraphicsPipeline(device_, compiled.pipeline);
  }
  pipeline_cache_.clear();

  release_geometry();
  if (quad_indices_)
    SDL_ReleaseGPUBuffer(device_, quad_indices_);
  quad_indices_ = nullptr;
  quad_capacity_ = 0;

  if (download_transfer_)
    SDL_ReleaseGPUTransferBuffer(device_, download_transfer_);
  download_transfer_ = nullptr;
  download_transfer_capacity_ = 0;

  if (default_sampler_)
    SDL_ReleaseGPUSampler(device_, default_sampler_);
  default_sampler_ = nullptr;
  if (nearest_sampler_)
    SDL_ReleaseGPUSampler(device_, nearest_sampler_);
  nearest_sampler_ = nullptr;
  for (SDL_GPUSampler** sampler : {&linear_repeat_sampler_, &nearest_repeat_sampler_}) {
    if (*sampler)
      SDL_ReleaseGPUSampler(device_, *sampler);
    *sampler = nullptr;
  }
  for (SDL_GPUSampler*& sampler : mipmap_samplers_) {
    if (sampler)
      SDL_ReleaseGPUSampler(device_, sampler);
    sampler = nullptr;
  }

  // Only when setup() got as far as creating the ImGui context (same guard
  // as sdl3_gl_renderer::teardown()): a setup() that threw earlier (e.g. no
  // video device) left no backend to shut down, and ImGui asserts on that.
  cursor_.release();
  if (ImGui::GetCurrentContext()) {
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImPlot::DestroyContext();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
  }

  if (device_ && window_)
    SDL_ReleaseWindowFromGPUDevice(device_, window_);
  if (device_)
    SDL_DestroyGPUDevice(device_);
  if (window_)
    SDL_DestroyWindow(window_);
  device_ = nullptr;
  window_ = nullptr;
}

bool sdl3_gpu_renderer::should_quit() const {
  return quit_.load(std::memory_order_acquire) || close_requested();
}

bool sdl3_gpu_renderer::poll_events() {
  bool activity = false;
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && window_ &&
        event.window.windowID == SDL_GetWindowID(window_) && on_window_close())
      quit_.store(true, std::memory_order_release);
    if (event.type == SDL_EVENT_QUIT)
      quit_.store(true, std::memory_order_release);
    else
      activity = true;
  }
  return activity || quit_.load(std::memory_order_acquire);
}

void sdl3_gpu_renderer::begin_frame() {
  perf::monitor::instance().begin_frame();
#ifdef WISH_AUTOMATION_ENABLED
  // hit_test_map_ is cleared here (not in end_frame()) so a query answers
  // against a complete frame -- mirrors wish::sdl3_renderer::begin_frame().
  hit_test_map_.clear();

  // Drain synthetic text input queued by inject_text() and feed it to ImGui
  // directly, before NewFrame() -- see pending_text_inputs_'s doc comment on
  // wish::sdl3_renderer.
  {
    std::deque<std::string> texts;
    {
      auto lock = pending_text_inputs_.wlock();
      texts = std::move(*lock);
      lock->clear();
    }
    if (!texts.empty()) {
      ImGuiIO& io = ImGui::GetIO();
      for (const auto& t : texts)
        io.AddInputCharactersUTF8(t.c_str());
    }
  }
#endif

  cmd_ = SDL_AcquireGPUCommandBuffer(device_);
  ImGui_ImplSDLGPU3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  feed_injected_input(*injected_input());
  imgui_renderer::begin_frame(); // -> ImGui::NewFrame()
}

void sdl3_gpu_renderer::render_server_frame(const std::vector<bdg::wish::sync_context_ptr>& sessions) {
  // Ticks every session's managers exactly once per frame, before any
  // Viewport renders below -- see update_session()'s doc comment
  // (genie_ui_renderer.hpp) for why this must live here rather than in
  // render_viewport_deferred().
  for (const auto& sc : sessions) {
    if (!sc)
      continue;
    bdg::wish::context_wlock lock{*sc};
    update_session(*this, *lock);
  }
  // Everything drawn from here to end_frame() is UI, minus what the
  // Viewports time themselves.
  perf_ui_.emplace(perf::system_id::ui_widgets);
}

void sdl3_gpu_renderer::render_session(const bdg::wish::ui_element& root, const bdg::wish::context& s) {
  std::optional<perf::scope> panel;
  if (is_perf_panel(root))
    panel.emplace(perf::system_id::perf_panel);
  bdg::wish::imgui_renderer::render_session(root, s);
}

void sdl3_gpu_renderer::end_frame() {
  count_presented_frame();
  cursor_.apply();
  // Sizes no viewport has any more, e.g. after a panel was resized.
  release_idle_targets(target_groups_, ++target_frame_, [this](target_group_state& g) { destroy_target_group(g); });
  perf_ui_.reset();
  perf_frame_closer perf_closer;
  std::optional<perf::scope> perf_submit;
  perf_submit.emplace(perf::system_id::ui_submit);
  ImGui::Render();
  ImDrawData* draw_data = ImGui::GetDrawData();
  note_textures_used(*draw_data);
  report_backend_counters(
      draw_data, resident_textures_, resident_texture_bytes_, target_groups_, persistent_groups_);
  publish_backend_memory(
      draw_data,
      texture_dims_,
      dynamic_texture_dims_,
      [](auto* tex) { return static_cast<const void*>(tex); },
      {{"Sprite geometry buffers", geometry_bytes()},
       {"Upload staging buffers", geometry_bytes()},
       {"Capture staging buffer", download_transfer_capacity_}},
      target_groups_,
      persistent_groups_);

  Uint32 sw = 0, sh = 0;
  SDL_GPUTexture* swapchain_tex = nullptr;
  perf::monitor::instance().begin_present();
  bool acquired = SDL_WaitAndAcquireGPUSwapchainTexture(cmd_, window_, &swapchain_tex, &sw, &sh);
  perf::monitor::instance().end_present();
  if (acquired && swapchain_tex && cmd_) {
    ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, cmd_);

    SDL_GPUColorTargetInfo target{};
    target.texture = swapchain_tex;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    target.clear_color = SDL_FColor{30.0f / 255.0f, 30.0f / 255.0f, 30.0f / 255.0f, 1.0f};

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd_, &target, 1, nullptr);
    ImGui_ImplSDLGPU3_RenderDrawData(draw_data, cmd_, pass);
    SDL_EndGPURenderPass(pass);

    // Frame capture: record a GPU copy of the just-drawn swapchain texture
    // into a download transfer buffer in this same command buffer, then
    // (unlike the plain submit below) submit with a fence and wait on it,
    // since the buffer is only valid to read once the copy has executed.
    if (frame_capture_wanted()) {
      uint32_t needed = sw * sh * 4;
      if (!download_transfer_ || download_transfer_capacity_ < needed) {
        if (download_transfer_)
          SDL_ReleaseGPUTransferBuffer(device_, download_transfer_);
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        info.size = needed;
        download_transfer_ = SDL_CreateGPUTransferBuffer(device_, &info);
        download_transfer_capacity_ = download_transfer_ ? needed : 0;
      }

      std::vector<uint8_t> rgba;
      if (download_transfer_) {
        SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd_);
        SDL_GPUTextureRegion src{};
        src.texture = swapchain_tex;
        src.w = sw;
        src.h = sh;
        src.d = 1;
        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = download_transfer_;
        SDL_DownloadFromGPUTexture(copy_pass, &src, &dst);
        SDL_EndGPUCopyPass(copy_pass);

        if (submit_frame_commands(/*wait=*/true))
          rgba = read_download_rgba(sw, sh);
      }
      complete_frame_captures(sw, sh, std::move(rgba));
    }
  }

  perf::monitor::instance().begin_present();
  if (cmd_)
    submit_frame_commands(/*wait=*/false);
  perf::monitor::instance().end_present();
}

void sdl3_gpu_renderer::release_stale_texture(const std::string& src) {
  if (texture_cache_.count(src) && texture_times_[src] != write_time_of(src))
    release_texture(src);
}

void sdl3_gpu_renderer::release_texture(const std::string& src) {
  auto it = texture_cache_.find(src);
  if (it == texture_cache_.end())
    return;
  if (it->second) { // a failed load is cached as no texture
    SDL_ReleaseGPUTexture(device_, reinterpret_cast<SDL_GPUTexture*>(it->second));
    set_texture_filter(it->second, texture_filter::Linear); // forget the handle
    note_texture_released(it->second);
    const auto [w, h] = texture_dims_[src];
    --resident_textures_;
    resident_texture_bytes_ -= path_texture_bytes(w, h);
  }
  texture_dims_.erase(src);
  texture_times_.erase(src);
  texture_cache_.erase(it);
}

ImTextureID sdl3_gpu_renderer::get_or_load_texture(const std::string& src, const std::filesystem::path&,
    const std::unordered_map<std::string, uint32_t>*) {
  auto it = texture_cache_.find(src);
  if (it != texture_cache_.end()) {
    note_texture_used(it->second);
    return it->second;
  }

  // Taken before reading, so a write during the read counts as newer.
  texture_times_[src] = write_time_of(src);
  int w = 0, h = 0, channels = 0;
  // Through genie's virtual file system, so packaged textures load too
  // (spec/36_asset_packages section 4.3).
  unsigned char* pixels = nullptr;
  if (auto data = vfs::read_all(src))
    pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(data->data()),
        static_cast<int>(data->size()), &w, &h, &channels, 4);
  if (!pixels)
    return texture_cache_[src] = ImTextureID{};

  SDL_GPUTexture* tex = create_path_texture(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  upload_texture_region(tex, static_cast<uint32_t>(w), 0, static_cast<uint32_t>(h), pixels, /*cycle=*/false);
  stbi_image_free(pixels);
  make_mipmaps(tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h));

  ImTextureID id = reinterpret_cast<ImTextureID>(tex);
  texture_cache_[src] = id;
  note_texture(id, src);
  ++resident_textures_;
  resident_texture_bytes_ += path_texture_bytes(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  texture_dims_[src] = {static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
  return id;
}

SDL_GPUTexture* sdl3_gpu_renderer::create_path_texture(uint32_t width, uint32_t height) {
  SDL_GPUTextureCreateInfo info{};
  info.type = SDL_GPU_TEXTURETYPE_2D;
  info.format = kColorTargetFormat;
  // Mipmaps are made by drawing into them.
  info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  info.width = width;
  info.height = height;
  info.layer_count_or_depth = 1;
  info.num_levels = static_cast<Uint32>(1 + mip_levels_of(width, height));
  info.sample_count = SDL_GPU_SAMPLECOUNT_1;
  return SDL_CreateGPUTexture(device_, &info);
}

void sdl3_gpu_renderer::make_mipmaps(SDL_GPUTexture* tex, uint32_t width, uint32_t height) {
  if (!tex || mip_levels_of(width, height) == 0)
    return;
  // Not inside a render pass, as in upload_texture_region().
  const bool own = !cmd_ || current_render_pass_;
  SDL_GPUCommandBuffer* cmd = own ? SDL_AcquireGPUCommandBuffer(device_) : cmd_;
  SDL_GenerateMipmapsForGPUTexture(cmd, tex);
  if (own)
    submit(cmd);
}

void sdl3_gpu_renderer::upload_pixels_to_texture(SDL_GPUTexture* tex, uint32_t width, uint32_t height,
    const void* pixels) {
  // cycle=true: SDL_GPU versions the backing memory instead of stalling on
  // GPU work still reading the previous contents, which matters for
  // update_dynamic_texture(): the texture may be bound by an earlier draw.
  upload_texture_region(tex, width, 0, height, pixels, /*cycle=*/true);
}

void sdl3_gpu_renderer::upload_texture_region(
    SDL_GPUTexture* tex,
    uint32_t width,
    uint32_t y,
    uint32_t rows,
    const void* pixels,
    bool cycle) {
  const uint32_t byte_size = width * rows * 4u;
  SDL_GPUTransferBufferCreateInfo transfer_info{};
  transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transfer_info.size = byte_size;
  SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transfer_info);
  void* mapped = transfer ? SDL_MapGPUTransferBuffer(device_, transfer, /*cycle=*/false) : nullptr;
  if (!mapped) {
    if (transfer)
      SDL_ReleaseGPUTransferBuffer(device_, transfer);
    return;
  }
  std::memcpy(mapped, pixels, byte_size);
  SDL_UnmapGPUTransferBuffer(device_, transfer);

  // A copy pass cannot open inside a render pass, nor can there be one
  // without a command buffer (loads outside a frame).
  const bool own = !cmd_ || current_render_pass_;
  SDL_GPUCommandBuffer* cmd = own ? SDL_AcquireGPUCommandBuffer(device_) : cmd_;
  SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd);
  SDL_GPUTextureTransferInfo src_info{};
  src_info.transfer_buffer = transfer;
  src_info.pixels_per_row = width;
  src_info.rows_per_layer = rows;
  SDL_GPUTextureRegion dst_region{};
  dst_region.texture = tex;
  dst_region.y = y;
  dst_region.w = width;
  dst_region.h = rows;
  dst_region.d = 1;
  SDL_UploadToGPUTexture(copy_pass, &src_info, &dst_region, cycle);
  SDL_EndGPUCopyPass(copy_pass);
  if (own)
    submit(cmd);
  // Released once the GPU is done with it.
  SDL_ReleaseGPUTransferBuffer(device_, transfer);
}

void sdl3_gpu_renderer::upload_texture_rows(
    const std::string& src, int width, int height, const uint8_t* rgba, int first_row, int rows) {
  if (texture_cache_.count(src))
    return; // loaded meanwhile; a leftover partial texture dies with the device
  auto it = partial_textures_.find(src);
  if (it == partial_textures_.end()) {
    if (first_row != 0)
      return;
    it = partial_textures_
             .emplace(src, create_path_texture(static_cast<uint32_t>(width), static_cast<uint32_t>(height)))
             .first;
  }

  // No cycling: it would discard the rows uploaded before this band.
  upload_texture_region(
      it->second,
      static_cast<uint32_t>(width),
      static_cast<uint32_t>(first_row),
      static_cast<uint32_t>(rows),
      rgba + static_cast<size_t>(first_row) * static_cast<size_t>(width) * 4u,
      /*cycle=*/false);

  if (first_row + rows >= height) {
    make_mipmaps(it->second, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    texture_cache_[src] = reinterpret_cast<ImTextureID>(it->second);
    note_texture(texture_cache_[src], src);
    ++resident_textures_;
    resident_texture_bytes_ += path_texture_bytes(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    texture_dims_[src] = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    texture_times_[src] = write_time_of(src);
    partial_textures_.erase(it);
  }
}

ImFont* sdl3_gpu_renderer::get_or_load_font(const std::string& path, float size) {
  FontKey key{path, size};
  auto it = font_cache_.find(key);
  if (it != font_cache_.end())
    return it->second;

  ImFont* loaded =
      std::filesystem::exists(path) ? ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size) : nullptr;
  font_cache_[key] = loaded;
  return nullptr; // Not uploaded to the GPU yet this frame -- ready next frame.
}

sdl3_gpu_renderer::target_group_state& sdl3_gpu_renderer::target_group_for(const gpu_pass_desc& desc) {
  // Shape-keyed groups are shared by every pass of that shape; a non-zero
  // target_id owns its own persistent group (spec/34 DESIGN 5.5).
  auto& groups = desc.target_id != 0 ? persistent_groups_ : target_groups_;
  const uint64_t key = desc.target_id != 0 ? desc.target_id : pass_shape_key(desc);
  auto it = groups.find(key);
  if (it != groups.end() && it->second.width == desc.width && it->second.height == desc.height &&
      it->second.format == desc.format && it->second.color_textures.size() == static_cast<size_t>(desc.color_count)) {
    it->second.last_used = target_frame_;
    return it->second;
  }

  target_group_state group;
  group.last_used = target_frame_;
  group.width = desc.width;
  group.height = desc.height;
  group.format = desc.format;
  group.color_textures.resize(static_cast<size_t>(desc.color_count));
  for (int i = 0; i < desc.color_count; ++i) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = to_sdl_target_format(desc.format);
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<Uint32>(desc.width);
    info.height = static_cast<Uint32>(desc.height);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    group.color_textures[static_cast<size_t>(i)] = SDL_CreateGPUTexture(device_, &info);
  }

  if (it != groups.end())
    destroy_target_group(it->second);
  groups[key] = std::move(group);
  return groups[key];
}

void sdl3_gpu_renderer::release_gpu_targets(uint64_t target_id) {
  auto it = persistent_groups_.find(target_id);
  if (it == persistent_groups_.end())
    return;
  destroy_target_group(it->second);
  persistent_groups_.erase(it);
}

bool sdl3_gpu_renderer::backend_supports_target_format(gpu_target_format format) const {
  if (format == gpu_target_format::RGBA8)
    return true;
  return device_ && SDL_GPUTextureSupportsFormat(device_, to_sdl_target_format(format), SDL_GPU_TEXTURETYPE_2D,
                        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

void sdl3_gpu_renderer::destroy_target_group(target_group_state& group) {
  for (auto* tex : group.color_textures) {
    if (tex)
      SDL_ReleaseGPUTexture(device_, tex);
  }
}

gpu_target_group sdl3_gpu_renderer::begin_gpu_pass(const gpu_pass_desc& desc) {
  target_group_state& group = target_group_for(desc);

  SDL_GPUColorTargetInfo color_targets[kMaxColorTargets];
  const size_t target_count = std::min(group.color_textures.size(), std::size(color_targets));
  for (size_t i = 0; i < target_count; ++i) {
    color_targets[i] = SDL_GPUColorTargetInfo{};
    color_targets[i].texture = group.color_textures[i];
    color_targets[i].load_op = SDL_GPU_LOADOP_CLEAR;
    color_targets[i].store_op = SDL_GPU_STOREOP_STORE;
    color_targets[i].clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
  }

  current_render_pass_ =
      SDL_BeginGPURenderPass(cmd_, color_targets, static_cast<Uint32>(target_count), nullptr);
  current_pass_w_ = group.width;
  current_pass_h_ = group.height;
  forget_bindings();
  return reinterpret_cast<gpu_target_group>(&group);
}

void sdl3_gpu_renderer::set_gpu_scissor(const std::optional<rect>& clip) {
  if (!current_render_pass_)
    return;
  SDL_Rect r{0, 0, current_pass_w_, current_pass_h_};
  if (clip) {
    // Vertex clip y = -1 lands on the target's first row (as in the GL
    // backend), which is the scissor's origin row.
    const float w = static_cast<float>(current_pass_w_);
    const float h = static_cast<float>(current_pass_h_);
    const int x0 = static_cast<int>(std::lround((clip->min.x + 1.0f) * 0.5f * w));
    const int x1 = static_cast<int>(std::lround((clip->max.x + 1.0f) * 0.5f * w));
    const int y0 = static_cast<int>(std::lround((clip->min.y + 1.0f) * 0.5f * h));
    const int y1 = static_cast<int>(std::lround((clip->max.y + 1.0f) * 0.5f * h));
    r.x = std::clamp(x0, 0, current_pass_w_);
    r.y = std::clamp(y0, 0, current_pass_h_);
    r.w = std::max(0, std::clamp(x1, 0, current_pass_w_) - r.x);
    r.h = std::max(0, std::clamp(y1, 0, current_pass_h_) - r.y);
  }
  SDL_SetGPUScissor(current_render_pass_, &r);
}

void sdl3_gpu_renderer::end_gpu_pass() {
  if (current_render_pass_) {
    SDL_EndGPURenderPass(current_render_pass_);
    current_render_pass_ = nullptr;
  }
}

bool sdl3_gpu_renderer::read_gpu_target(gpu_target_group targets, int color_index, std::vector<uint8_t>& rgba) {
  rgba.clear();
  auto* group = reinterpret_cast<target_group_state*>(targets);
  if (!group || !cmd_ || current_render_pass_ || color_index < 0 ||
      static_cast<size_t>(color_index) >= group->color_textures.size())
    return false;

  const bool hdr = group->format == gpu_target_format::RGBA16F;
  const Uint32 pixel_count = static_cast<Uint32>(group->width) * static_cast<Uint32>(group->height);
  const Uint32 byte_size = pixel_count * (hdr ? 8u : 4u);
  SDL_GPUTransferBufferCreateInfo info{};
  info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  info.size = byte_size;
  SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &info);
  if (!transfer)
    return false;

  // Copy into a download buffer, then submit this frame's commands so far
  // (the render passes that produced the target) with a fence and wait. The
  // swapchain has not been acquired yet this frame (end_frame() does that),
  // so a fresh command buffer carries on with the rest of the frame.
  SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd_);
  SDL_GPUTextureRegion src{};
  src.texture = group->color_textures[static_cast<size_t>(color_index)];
  src.w = static_cast<Uint32>(group->width);
  src.h = static_cast<Uint32>(group->height);
  src.d = 1;
  SDL_GPUTextureTransferInfo dst{};
  dst.transfer_buffer = transfer;
  SDL_DownloadFromGPUTexture(copy_pass, &src, &dst);
  SDL_EndGPUCopyPass(copy_pass);

  const bool submitted = submit_frame_commands(/*wait=*/true);
  cmd_ = SDL_AcquireGPUCommandBuffer(device_);
  bool ok = false;
  if (submitted) {
    if (void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, /*cycle=*/false)) {
      if (hdr) {
        // RGBA16F: clamp each half to [0, 1] and quantize, as glReadPixels
        // does for sdl3_gl_renderer.
        const auto* halves = static_cast<const uint16_t*>(mapped);
        rgba.resize(static_cast<size_t>(pixel_count) * 4);
        for (size_t i = 0; i < rgba.size(); ++i) {
          const float v = std::clamp(half_to_float(halves[i]), 0.0f, 1.0f);
          rgba[i] = static_cast<uint8_t>(v * 255.0f + 0.5f);
        }
      } else {
        rgba.assign(static_cast<const uint8_t*>(mapped), static_cast<const uint8_t*>(mapped) + byte_size);
      }
      SDL_UnmapGPUTransferBuffer(device_, transfer);
      ok = true; // kColorTargetFormat is R8G8B8A8: already RGBA order
    }
  }
  SDL_ReleaseGPUTransferBuffer(device_, transfer);
  return ok;
}

gpu_pipeline_id sdl3_gpu_renderer::create_gpu_pipeline(const gpu_pipeline_desc& desc) {
  const uint64_t key = pipeline_desc_key(desc);
  auto [first, last] = pipeline_cache_.equal_range(key);
  for (auto it = first; it != last; ++it) {
    if (it->second.desc == desc) // the hash alone may collide
      return it->second.pipeline ? reinterpret_cast<gpu_pipeline_id>(&it->second) : nullptr;
  }

  SDL_GPUShaderCreateInfo vs_info{};
  vs_info.code_size = desc.vertex_shader.bytecode.size();
  vs_info.code = desc.vertex_shader.bytecode.data();
  vs_info.entrypoint = desc.vertex_shader.entry_point.c_str();
  vs_info.format = SDL_GPU_SHADERFORMAT_SPIRV;
  vs_info.stage = SDL_GPU_SHADERSTAGE_VERTEX;
  vs_info.num_samplers = desc.vertex_shader.sampler_count;
  vs_info.num_uniform_buffers = desc.vertex_shader.uniform_buffer_size > 0 ? 1 : 0;
  SDL_GPUShader* vertex_shader = SDL_CreateGPUShader(device_, &vs_info);

  SDL_GPUShaderCreateInfo fs_info{};
  fs_info.code_size = desc.fragment_shader.bytecode.size();
  fs_info.code = desc.fragment_shader.bytecode.data();
  fs_info.entrypoint = desc.fragment_shader.entry_point.c_str();
  fs_info.format = SDL_GPU_SHADERFORMAT_SPIRV;
  fs_info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  fs_info.num_samplers = desc.fragment_shader.sampler_count;
  fs_info.num_uniform_buffers = desc.fragment_shader.uniform_buffer_size > 0 ? 1 : 0;
  SDL_GPUShader* fragment_shader = SDL_CreateGPUShader(device_, &fs_info);

  std::vector<SDL_GPUVertexAttribute> attrs(desc.vertex_layout.size());
  for (size_t i = 0; i < attrs.size(); ++i) {
    attrs[i] = SDL_GPUVertexAttribute{};
    attrs[i].location = static_cast<Uint32>(i);
    attrs[i].buffer_slot = desc.vertex_layout[i].buffer;
    attrs[i].format = to_sdl_format(desc.vertex_layout[i].fmt);
    attrs[i].offset = desc.vertex_layout[i].offset;
  }
  SDL_GPUVertexBufferDescription vbuf_desc[2]{};
  vbuf_desc[0].pitch = desc.vertex_stride;
  vbuf_desc[1].slot = 1;
  vbuf_desc[1].pitch = desc.second_stride;
  vbuf_desc[0].input_rate = vbuf_desc[1].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

  std::vector<SDL_GPUColorTargetDescription> color_targets(static_cast<size_t>(desc.color_target_count));
  for (auto& t : color_targets) {
    t = SDL_GPUColorTargetDescription{};
    t.format = to_sdl_target_format(desc.target_format);
    const gpu_blend_mode blend = desc.blend_mode;
    if (blend == gpu_blend_mode::Max) {
      // Shadow stamps: keep the larger value per channel (factors are ignored).
      t.blend_state.enable_blend = true;
      t.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
      t.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
      t.blend_state.color_blend_op = SDL_GPU_BLENDOP_MAX;
      t.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
      t.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
      t.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_MAX;
    } else if (blend == gpu_blend_mode::Erase) {
      // dst *= 1 - src_alpha in every channel.
      t.blend_state.enable_blend = true;
      t.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
      t.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
      t.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
      t.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
      t.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
      t.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    } else if (blend == gpu_blend_mode::Over) {
      // Standard alpha blending, matching the proven blendFuncSeparate() the
      // wish base client already uses for widget compositing
      // (extern/wish/resources/embedded/web/client.js).
      t.blend_state.enable_blend = true;
      t.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
      t.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
      t.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
      t.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
      t.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
      t.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    }
  }

  // Targets the fragment shader does not write must not receive its undefined
  // outputs.
  for (size_t i = 0; i < color_targets.size(); ++i) {
    if (desc.written_color_targets > 0 && i >= static_cast<size_t>(desc.written_color_targets)) {
      color_targets[i].blend_state.enable_color_write_mask = true;
      color_targets[i].blend_state.color_write_mask = 0;
    }
  }

  SDL_GPUGraphicsPipelineCreateInfo pipeline_info{};
  pipeline_info.vertex_shader = vertex_shader;
  pipeline_info.fragment_shader = fragment_shader;
  pipeline_info.vertex_input_state.vertex_buffer_descriptions = vbuf_desc;
  pipeline_info.vertex_input_state.num_vertex_buffers = desc.second_stride ? 2 : 1;
  pipeline_info.vertex_input_state.vertex_attributes = attrs.data();
  pipeline_info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attrs.size());
  pipeline_info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  pipeline_info.target_info.color_target_descriptions = color_targets.data();
  pipeline_info.target_info.num_color_targets = static_cast<Uint32>(color_targets.size());
  pipeline_info.target_info.has_depth_stencil_target = false;

  SDL_GPUGraphicsPipeline* pipeline = (vertex_shader && fragment_shader)
      ? SDL_CreateGPUGraphicsPipeline(device_, &pipeline_info)
      : nullptr;

  if (vertex_shader)
    SDL_ReleaseGPUShader(device_, vertex_shader);
  if (fragment_shader)
    SDL_ReleaseGPUShader(device_, fragment_shader);

  // A failed compile (missing or invalid bytecode) returns null so callers
  // can fall back (spec/34_post_processing/DESIGN.md goal 5); the failure is
  // cached too, so it is not retried every frame.
  const auto inserted = pipeline_cache_.emplace(key, compiled_pipeline{desc, pipeline});
  return pipeline ? reinterpret_cast<gpu_pipeline_id>(&inserted->second) : nullptr;
}

// ── Geometry upload ──────────────────────────────────────────────────────────

SDL_GPUBufferBinding sdl3_gpu_renderer::push_geometry(const void* data, uint32_t size) {
  if (!geometry_) {
    // A slot the GPU is done with, else a new one, else wait for the oldest.
    geometry_slot* oldest = nullptr;
    for (const auto& slot : geometry_slots_) {
      if (!slot->fence || SDL_QueryGPUFence(device_, slot->fence)) {
        geometry_ = slot.get();
        break;
      }
      if (!oldest || slot->order < oldest->order)
        oldest = slot.get();
    }
    if (!geometry_ && geometry_slots_.size() < kMaxGeometrySlots) {
      geometry_slots_.push_back(std::make_unique<geometry_slot>());
      geometry_ = geometry_slots_.back().get();
    }
    if (!geometry_) {
      SDL_WaitForGPUFences(device_, true, &oldest->fence, 1);
      geometry_ = oldest;
    }
    if (geometry_->fence) {
      SDL_ReleaseGPUFence(device_, geometry_->fence);
      geometry_->fence = nullptr;
    }
    geometry_->at = 0;
    for (geometry_chunk& chunk : geometry_->chunks)
      chunk.used = 0;
  }

  auto& chunks = geometry_->chunks;
  size_t& at = geometry_->at;
  while (at < chunks.size() && chunks[at].size - chunks[at].used < size)
    ++at;
  if (at == chunks.size()) {
    geometry_chunk chunk;
    chunk.size = std::max(kGeometryChunkBytes, size);
    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size = chunk.size;
    chunk.staging = SDL_CreateGPUTransferBuffer(device_, &transfer_info);
    SDL_GPUBufferCreateInfo buffer_info{};
    buffer_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_INDEX;
    buffer_info.size = chunk.size;
    chunk.buffer = SDL_CreateGPUBuffer(device_, &buffer_info);
    if (!chunk.staging || !chunk.buffer) {
      if (chunk.staging)
        SDL_ReleaseGPUTransferBuffer(device_, chunk.staging);
      if (chunk.buffer)
        SDL_ReleaseGPUBuffer(device_, chunk.buffer);
      return SDL_GPUBufferBinding{nullptr, 0};
    }
    chunks.push_back(chunk);
  }

  geometry_chunk& chunk = chunks[at];
  if (!chunk.mapped) // no cycling: the slot's fence says the GPU is done
    chunk.mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, chunk.staging, /*cycle=*/false));
  if (!chunk.mapped)
    return SDL_GPUBufferBinding{nullptr, 0};
  std::memcpy(chunk.mapped + chunk.used, data, size);
  const SDL_GPUBufferBinding binding{chunk.buffer, chunk.used};
  chunk.used = std::min(chunk.size, (chunk.used + size + 15u) & ~15u);
  return binding;
}

void sdl3_gpu_renderer::submit(SDL_GPUCommandBuffer* cmd) {
  perf::count(perf::counter_id::gpu_submits, 1);
  SDL_SubmitGPUCommandBuffer(cmd);
}

bool sdl3_gpu_renderer::submit_frame_commands(bool wait) {
  // SDL_GPU runs command buffers in submit order, so this one copy pass makes
  // the data there for every draw recorded in cmd_.
  if (geometry_) {
    SDL_GPUCommandBuffer* upload = nullptr;
    SDL_GPUCopyPass* copy_pass = nullptr;
    for (geometry_chunk& chunk : geometry_->chunks) {
      if (!chunk.mapped)
        continue;
      SDL_UnmapGPUTransferBuffer(device_, chunk.staging);
      chunk.mapped = nullptr;
      if (!copy_pass) {
        upload = SDL_AcquireGPUCommandBuffer(device_);
        copy_pass = SDL_BeginGPUCopyPass(upload);
      }
      SDL_GPUTransferBufferLocation src{chunk.staging, 0};
      SDL_GPUBufferRegion dst{chunk.buffer, 0, chunk.used};
      SDL_UploadToGPUBuffer(copy_pass, &src, &dst, /*cycle=*/false);
    }
    if (copy_pass) {
      SDL_EndGPUCopyPass(copy_pass);
      submit(upload);
    }
  }

  SDL_GPUCommandBuffer* cmd = cmd_;
  cmd_ = nullptr;
  if (!geometry_ && !wait) {
    submit(cmd);
    return true;
  }
  perf::count(perf::counter_id::gpu_submits, 1);
  SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
  if (fence && wait)
    SDL_WaitForGPUFences(device_, true, &fence, 1);
  if (geometry_) {
    if (!fence) // never reuse memory the GPU may still read
      SDL_WaitForGPUIdle(device_);
    geometry_->fence = fence;
    geometry_->order = ++geometry_order_;
    geometry_ = nullptr;
  } else if (fence) {
    SDL_ReleaseGPUFence(device_, fence);
  }
  return fence != nullptr;
}

void sdl3_gpu_renderer::release_geometry() {
  if (!device_ || geometry_slots_.empty())
    return;
  SDL_WaitForGPUIdle(device_);
  for (const auto& slot : geometry_slots_) {
    if (slot->fence)
      SDL_ReleaseGPUFence(device_, slot->fence);
    for (geometry_chunk& chunk : slot->chunks) {
      if (chunk.mapped)
        SDL_UnmapGPUTransferBuffer(device_, chunk.staging);
      SDL_ReleaseGPUTransferBuffer(device_, chunk.staging);
      SDL_ReleaseGPUBuffer(device_, chunk.buffer);
    }
  }
  geometry_slots_.clear();
  geometry_ = nullptr;
}

uint64_t sdl3_gpu_renderer::geometry_bytes() const {
  uint64_t bytes = 0;
  for (const auto& slot : geometry_slots_) {
    for (const geometry_chunk& chunk : slot->chunks)
      bytes += chunk.size;
  }
  return bytes;
}

void sdl3_gpu_renderer::bind_samplers(
    const compiled_pipeline& compiled,
    std::span<const ImTextureID> textures,
    const quad_batch* batch) {
  if (textures.empty())
    return;
  const std::vector<gpu_sampler_state>& overrides = compiled.desc.fragment_shader.samplers;
  sampler_bindings_.resize(textures.size());
  for (size_t i = 0; i < textures.size(); ++i) {
    note_texture_used(textures[i]);
    sampler_bindings_[i].texture = reinterpret_cast<SDL_GPUTexture*>(textures[i]);
    const gpu_sampler_state state = sampler_state_for(overrides, i, textures[i], batch);
    const bool nearest = state.filter == texture_filter::Nearest;
    if (state.mip_levels > 0)
      sampler_bindings_[i].sampler = mipmap_samplers_[std::min<int>(state.mip_levels, kMaxMipLevels) - 1];
    else if (state.wrap == texture_wrap::Repeat)
      sampler_bindings_[i].sampler = nearest ? nearest_repeat_sampler_ : linear_repeat_sampler_;
    else
      sampler_bindings_[i].sampler = nearest ? nearest_sampler_ : default_sampler_;
  }
  SDL_BindGPUFragmentSamplers(
      current_render_pass_, 0, sampler_bindings_.data(), static_cast<Uint32>(sampler_bindings_.size()));
}

void sdl3_gpu_renderer::forget_bindings() {
  bound_pipeline_ = nullptr;
  bound_vertices_[0] = bound_vertices_[1] = {};
  bound_quad_indices_ = false;
}

void sdl3_gpu_renderer::draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count,
    const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data,
    size_t uniform_bytes) {
  if (!current_render_pass_ || !pipeline)
    return;

  auto* compiled = reinterpret_cast<compiled_pipeline*>(pipeline);
  forget_bindings();
  SDL_BindGPUGraphicsPipeline(current_render_pass_, compiled->pipeline);

  uint32_t vbytes = compiled->desc.vertex_stride * static_cast<uint32_t>(vertex_count);
  uint32_t ibytes = static_cast<uint32_t>(index_count) * sizeof(uint16_t);

  const SDL_GPUBufferBinding vbinding = push_geometry(vertex_data, vbytes);
  const SDL_GPUBufferBinding ibinding = push_geometry(indices, ibytes);
  if (!vbinding.buffer || !ibinding.buffer)
    return;
  SDL_BindGPUVertexBuffers(current_render_pass_, 0, &vbinding, 1);
  SDL_BindGPUIndexBuffer(current_render_pass_, &ibinding, SDL_GPU_INDEXELEMENTSIZE_16BIT);
  bind_samplers(*compiled, textures);

  if (uniform_data && uniform_bytes > 0)
    SDL_PushGPUFragmentUniformData(cmd_, 0, uniform_data, static_cast<Uint32>(uniform_bytes));

  SDL_DrawGPUIndexedPrimitives(current_render_pass_, static_cast<Uint32>(index_count), 1, 0, 0, 0);
}

geometry_buffer sdl3_gpu_renderer::upload_geometry(std::span<const std::byte> vertices) {
  if (vertices.empty())
    return {};
  const SDL_GPUBufferBinding binding = push_geometry(vertices.data(), static_cast<uint32_t>(vertices.size()));
  return {reinterpret_cast<uintptr_t>(binding.buffer), binding.offset};
}

bool sdl3_gpu_renderer::reserve_quad_indices(uint32_t quads) {
  if (quads <= quad_capacity_)
    return true;
  const uint32_t capacity = std::max({quads, quad_capacity_ * 2, 4096u});
  const uint32_t bytes = capacity * 6 * sizeof(uint32_t);
  SDL_GPUBufferCreateInfo buffer_info{};
  buffer_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
  buffer_info.size = bytes;
  SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(device_, &buffer_info);
  SDL_GPUTransferBufferCreateInfo transfer_info{};
  transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transfer_info.size = bytes;
  SDL_GPUTransferBuffer* staging = SDL_CreateGPUTransferBuffer(device_, &transfer_info);
  auto* indices =
      staging ? static_cast<uint32_t*>(SDL_MapGPUTransferBuffer(device_, staging, /*cycle=*/false)) : nullptr;
  if (!buffer || !indices) {
    if (buffer)
      SDL_ReleaseGPUBuffer(device_, buffer);
    if (staging)
      SDL_ReleaseGPUTransferBuffer(device_, staging);
    return false;
  }
  for (uint32_t quad = 0; quad < capacity; ++quad) {
    for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
      *indices++ = quad * 4 + corner;
  }
  SDL_UnmapGPUTransferBuffer(device_, staging);
  // Submitted before the frame's commands, so there for every draw in them.
  SDL_GPUCommandBuffer* upload = SDL_AcquireGPUCommandBuffer(device_);
  SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(upload);
  const SDL_GPUTransferBufferLocation src{staging, 0};
  const SDL_GPUBufferRegion dst{buffer, 0, bytes};
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, /*cycle=*/false);
  SDL_EndGPUCopyPass(copy_pass);
  submit(upload);
  SDL_ReleaseGPUTransferBuffer(device_, staging);
  if (quad_indices_)
    SDL_ReleaseGPUBuffer(device_, quad_indices_); // freed once unused
  quad_indices_ = buffer;
  quad_capacity_ = capacity;
  bound_quad_indices_ = false;
  return true;
}

void sdl3_gpu_renderer::draw_quads(const quad_batch& batch) {
  if (!current_render_pass_ || !batch.pipeline || !batch.vertices || batch.quad_count == 0 ||
      !reserve_quad_indices(batch.first_quad + batch.quad_count))
    return;

  auto* compiled = reinterpret_cast<compiled_pipeline*>(batch.pipeline);
  if (bound_pipeline_ != compiled->pipeline) {
    SDL_BindGPUGraphicsPipeline(current_render_pass_, compiled->pipeline);
    bound_pipeline_ = compiled->pipeline;
  }
  const geometry_buffer streams[2] = {batch.vertices, batch.second};
  for (uint32_t slot = 0; slot < (batch.second ? 2u : 1u); ++slot) {
    const SDL_GPUBufferBinding binding{reinterpret_cast<SDL_GPUBuffer*>(streams[slot].buffer), streams[slot].offset};
    if (bound_vertices_[slot].buffer != binding.buffer || bound_vertices_[slot].offset != binding.offset) {
      SDL_BindGPUVertexBuffers(current_render_pass_, slot, &binding, 1);
      bound_vertices_[slot] = binding;
    }
  }
  if (!bound_quad_indices_) {
    const SDL_GPUBufferBinding indices{quad_indices_, 0};
    SDL_BindGPUIndexBuffer(current_render_pass_, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    bound_quad_indices_ = true;
  }
  bind_samplers(*compiled, batch.textures, &batch);
  if (!batch.uniforms.empty())
    SDL_PushGPUFragmentUniformData(cmd_, 0, batch.uniforms.data(), static_cast<Uint32>(batch.uniforms.size()));
  SDL_DrawGPUIndexedPrimitives(current_render_pass_, batch.quad_count * 6, 1, batch.first_quad * 6, 0, 0);
}

ImTextureID sdl3_gpu_renderer::gpu_target_texture(gpu_target_group targets, int color_index) {
  auto* group = reinterpret_cast<target_group_state*>(targets);
  if (!group || color_index < 0 || static_cast<size_t>(color_index) >= group->color_textures.size())
    return ImTextureID{};
  return reinterpret_cast<ImTextureID>(group->color_textures[static_cast<size_t>(color_index)]);
}

ImTextureID sdl3_gpu_renderer::create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  uint32_t key = (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
  auto it = solid_texture_cache_.find(key);
  if (it != solid_texture_cache_.end())
    return it->second;

  SDL_GPUTextureCreateInfo tex_info{};
  tex_info.type = SDL_GPU_TEXTURETYPE_2D;
  tex_info.format = kColorTargetFormat;
  tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
  tex_info.width = 1;
  tex_info.height = 1;
  tex_info.layer_count_or_depth = 1;
  tex_info.num_levels = 1;
  tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;
  SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &tex_info);

  const uint8_t pixel[4] = {r, g, b, a};
  upload_texture_region(tex, 1, 0, 1, pixel, /*cycle=*/false);

  ImTextureID id = reinterpret_cast<ImTextureID>(tex);
  solid_texture_cache_[key] = id;
  return id;
}

gpu_dynamic_texture sdl3_gpu_renderer::create_dynamic_texture(int width, int height) {
  SDL_GPUTextureCreateInfo tex_info{};
  tex_info.type = SDL_GPU_TEXTURETYPE_2D;
  tex_info.format = kColorTargetFormat;
  tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
  tex_info.width = static_cast<Uint32>(width);
  tex_info.height = static_cast<Uint32>(height);
  tex_info.layer_count_or_depth = 1;
  tex_info.num_levels = 1;
  tex_info.sample_count = SDL_GPU_SAMPLECOUNT_1;
  SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &tex_info);
  dynamic_texture_dims_[tex] = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
  return tex;
}

void sdl3_gpu_renderer::update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) {
  auto* sdl_tex = static_cast<SDL_GPUTexture*>(tex);
  auto it = dynamic_texture_dims_.find(sdl_tex);
  if (!sdl_tex || it == dynamic_texture_dims_.end())
    return;
  upload_pixels_to_texture(sdl_tex, it->second.first, it->second.second, rgba_pixels);
}

void sdl3_gpu_renderer::update_dynamic_texture_rows(
    gpu_dynamic_texture tex, const uint8_t* rgba_pixels, int first_row, int rows) {
  auto* sdl_tex = static_cast<SDL_GPUTexture*>(tex);
  auto it = dynamic_texture_dims_.find(sdl_tex);
  if (!sdl_tex || it == dynamic_texture_dims_.end())
    return;
  const auto [width, height] = it->second;
  if (first_row < 0 || rows <= 0 || static_cast<uint32_t>(first_row + rows) > height)
    return;
  // Cycling would discard the other rows.
  const bool whole = static_cast<uint32_t>(rows) == height;
  upload_texture_region(sdl_tex, width, static_cast<uint32_t>(first_row), static_cast<uint32_t>(rows),
      rgba_pixels + static_cast<size_t>(first_row) * width * 4u, /*cycle=*/whole);
}

ImTextureID sdl3_gpu_renderer::dynamic_texture_handle(gpu_dynamic_texture tex) {
  // Pointer-stable from the moment it's created -- see gpu_dynamic_texture's
  // doc comment.
  return reinterpret_cast<ImTextureID>(tex);
}

void sdl3_gpu_renderer::destroy_dynamic_texture(gpu_dynamic_texture tex) {
  auto* sdl_tex = static_cast<SDL_GPUTexture*>(tex);
  if (!sdl_tex)
    return;
  dynamic_texture_dims_.erase(sdl_tex);
  perf::memory_monitor::instance().forget(tex);
  SDL_ReleaseGPUTexture(device_, sdl_tex);
}

// ── Frame capture ────────────────────────────────────────────────────────────

std::vector<uint8_t> sdl3_gpu_renderer::read_download_rgba(uint32_t width, uint32_t height) {
  // Called only once download_transfer_'s copy has been submitted and its
  // fence waited on (end_frame()), so the mapped memory is valid to read.
  void* mapped = SDL_MapGPUTransferBuffer(device_, download_transfer_, /*cycle=*/false);
  if (!mapped)
    return {};

  // Normalize to RGBA whatever the swapchain's channel order (commonly
  // B8G8R8A8 on Linux/Vulkan).
  std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4);
  const auto* src = static_cast<const uint8_t*>(mapped);
  bool swap_rb = swapchain_format_ == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
                 swapchain_format_ == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
  if (swap_rb) {
    for (size_t i = 0; i < rgba.size(); i += 4) {
      rgba[i + 0] = src[i + 2];
      rgba[i + 1] = src[i + 1];
      rgba[i + 2] = src[i + 0];
      rgba[i + 3] = src[i + 3];
    }
  } else {
    std::memcpy(rgba.data(), src, rgba.size());
  }
  SDL_UnmapGPUTransferBuffer(device_, download_transfer_);
  return rgba;
}

// ── automation ───────────────────────────────────────────────────────────────

#ifdef WISH_AUTOMATION_ENABLED

void sdl3_gpu_renderer::render_node(const bdg::wish::ui_element& node, const bdg::wish::context& s) {
  imgui_renderer::render_node(node, s); // unchanged dispatch/recursion

  // imgui_renderer::render_node() itself early-returns (draws nothing) for a
  // node with visible=false, before reaching the class dispatch table --
  // capturing GetItemRect*()/IsItem*() here would then read a stale,
  // unrelated item's state left over from whatever widget rendered before
  // this one. Mirrors wish::sdl3_renderer::render_node()'s identical guard.
  if (!node.visible())
    return;

  auto id = node.wish_id();
  if (id.id == 0)
    return; // node was never assigned an id (e.g. a manually built test tree)

  // last_resolved_rect_min_/max_ is the same rect imgui_renderer::render_node()
  // just resolved for this node (BeginGroup()/EndGroup()-wrapped containers,
  // self-reported Window/DockSpaceViewport rects, or the plain post-dispatch
  // item rect for a leaf) -- see that function's own comments.
  hit_test_map_[id] = bdg::wish::automation::hit_test_entry{
      last_resolved_rect_min_.x,
      last_resolved_rect_min_.y,
      last_resolved_rect_max_.x,
      last_resolved_rect_max_.y,
      ImGui::IsItemHovered(),
      ImGui::IsItemActive(),
      ImGui::IsItemVisible(),
  };
}

void sdl3_gpu_renderer::service_automation_queries(const bdg::wish::context& s) {
  std::deque<pending_tree_query> queries;
  {
    auto lock = pending_tree_queries_.wlock();
    queries = std::move(*lock);
    lock->clear();
  }
  for (auto& q : queries) {
    auto json = bdg::wish::automation::build_tree_snapshot(q.request_id, q.root, s.ui_objects, hit_test_map_);
    q.reply.set_value(std::move(json));
  }
}

std::future<std::string> sdl3_gpu_renderer::query_tree(uint32_t request_id, const std::string& root) {
  pending_tree_query q{request_id, root, {}};
  auto fut = q.reply.get_future();
  pending_tree_queries_.wlock()->push_back(std::move(q));
  return fut;
}

std::future<std::vector<uint8_t>> sdl3_gpu_renderer::capture_screenshot() {
  return capture_png();
}

void sdl3_gpu_renderer::inject_mouse_move(float x, float y) {
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_MOTION;
  event.motion.windowID = window_ ? SDL_GetWindowID(window_) : 0;
  event.motion.x = x;
  event.motion.y = y;
  SDL_PushEvent(&event);
}

void sdl3_gpu_renderer::inject_mouse_button(int button, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  event.button.windowID = window_ ? SDL_GetWindowID(window_) : 0;
  // 0 = left, 1 = right, 2 = middle -- mirrors SDL_BUTTON_LEFT/RIGHT/MIDDLE's
  // own numbering (see automation::automation_backend::inject_mouse_button's
  // doc comment).
  event.button.button =
      static_cast<Uint8>(button == 0 ? SDL_BUTTON_LEFT : (button == 1 ? SDL_BUTTON_RIGHT : SDL_BUTTON_MIDDLE));
  event.button.down = down;
  event.button.clicks = 1;
  SDL_PushEvent(&event);
}

void sdl3_gpu_renderer::inject_key(int keycode, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.windowID = window_ ? SDL_GetWindowID(window_) : 0;
  event.key.key = static_cast<SDL_Keycode>(keycode);
  event.key.down = down;
  SDL_PushEvent(&event);
}

void sdl3_gpu_renderer::inject_text(const std::string& utf8) {
  pending_text_inputs_.wlock()->push_back(utf8);
}

#endif // WISH_AUTOMATION_ENABLED

// ── Video settings (spec/44_game_ui section 8.2) ────────────────────────────

void sdl3_gpu_renderer::apply_video_request(const video_request& request) {
  apply_window_video(window_, request);
  if (request.vsync && device_ && window_ && *request.vsync != vsync_) {
    vsync_ = *request.vsync;
    SDL_GPUPresentMode chosen = SDL_GPU_PRESENTMODE_VSYNC; // always supported
    if (!vsync_)
      for (SDL_GPUPresentMode mode : {SDL_GPU_PRESENTMODE_MAILBOX, SDL_GPU_PRESENTMODE_IMMEDIATE})
        if (SDL_WindowSupportsGPUPresentMode(device_, window_, mode)) {
          chosen = mode;
          break;
        }
    SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, chosen);
  }
}

void sdl3_gpu_renderer::show_cursor(const cursor_image& cursor) {
  cursor_.request(cursor);
}

std::vector<display_mode> sdl3_gpu_renderer::display_modes() const {
  return window_display_modes(window_);
}

std::optional<std::array<int, 4>> sdl3_gpu_renderer::window_safe_area() const {
  return bdg::genie::window_safe_area(window_);
}

} // namespace bdg::genie

#endif // GENIE_SDL3_GPU_ENABLED
