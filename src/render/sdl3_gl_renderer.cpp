// MIT License © 2026 Binary Dice Games
/// @file sdl3_gl_renderer.cpp
/// @brief Implements sdl3_gl_renderer (spec/07_rendering/DESIGN.md's
/// "`sdl3_gl_renderer`" section).
#include "src/imgui/ui_scale.hpp"
#include "src/imgui/injected_input.hpp"
#include "src/core/hash.hpp"
#include "src/render/window_scale.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/sdl3_window_video.hpp"
#include "src/render/ui_font.hpp"
#include "src/render/window_icon.hpp"
#include "src/packaging/vfs.hpp"

#ifdef GENIE_SDL3_GL_ENABLED

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/png_encode.hpp"
#include "src/perf/memory_report.hpp"
#include "src/render/perf_backend.hpp"

#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <implot.h>

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

// Float render targets (spec/34_post_processing/DESIGN.md section 3.4); not
// in every system GL 1.1 header.
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS 0x821D
#endif
#ifndef GL_REPEAT
#define GL_REPEAT 0x2901
#endif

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
  uint64_t hash =
      hash_bytes(desc.vertex_shader.glsl_desktop_source.data(), desc.vertex_shader.glsl_desktop_source.size());
  hash = hash_bytes(
      desc.fragment_shader.glsl_desktop_source.data(), desc.fragment_shader.glsl_desktop_source.size(), hash);
  hash = hash_bytes(&desc.vertex_stride, sizeof(desc.vertex_stride), hash);
  hash = hash_bytes(&desc.color_target_count, sizeof(desc.color_target_count), hash);
  hash = hash_bytes(&desc.blend_mode, sizeof(desc.blend_mode), hash);
  for (const gpu_sampler_state& sampler : desc.fragment_shader.samplers)
    hash = hash_bytes(&sampler, sizeof(sampler), hash);
  for (const std::string& name : desc.fragment_shader.glsl_sampler_names)
    hash = hash_bytes(name.data(), name.size(), hash);
  hash =
      hash_bytes(desc.fragment_shader.glsl_uniform_block.data(), desc.fragment_shader.glsl_uniform_block.size(), hash);
  return hash;
}

struct gl_attr {
  GLint components = 4;
  GLenum type = GL_FLOAT;
  GLboolean normalized = GL_FALSE;
  bool integer = false; ///< Read as an integer by the shader.
};

gl_attr to_gl_attr(gpu_vertex_attr::format fmt) {
  switch (fmt) {
    case gpu_vertex_attr::format::float2:
      return {2, GL_FLOAT};
    case gpu_vertex_attr::format::float3:
      return {3, GL_FLOAT};
    case gpu_vertex_attr::format::float4:
      return {4, GL_FLOAT};
    case gpu_vertex_attr::format::ushort2_norm:
      return {2, GL_UNSIGNED_SHORT, GL_TRUE};
    case gpu_vertex_attr::format::ubyte4_norm:
      return {4, GL_UNSIGNED_BYTE, GL_TRUE};
    case gpu_vertex_attr::format::uint1:
      return {1, GL_UNSIGNED_INT, GL_FALSE, true};
  }
  return {};
}

} // namespace

sdl3_gl_renderer::sdl3_gl_renderer(
    const char* title, int width, int height, int font_size, const bdg::wish::render_fn_map& extra_render_fns)
    : imgui_renderer(extra_render_fns), title_(title), width_(width), height_(height), font_size_(font_size) {}

sdl3_gl_renderer::~sdl3_gl_renderer() {
  teardown();
}

void sdl3_gl_renderer::load_gl_functions() {
#define GENIE_GL_LOAD(member, name) \
  gl_.member = reinterpret_cast<decltype(gl_.member)>(SDL_GL_GetProcAddress(name))
  GENIE_GL_LOAD(GenFramebuffers, "glGenFramebuffers");
  GENIE_GL_LOAD(BindFramebuffer, "glBindFramebuffer");
  GENIE_GL_LOAD(DeleteFramebuffers, "glDeleteFramebuffers");
  GENIE_GL_LOAD(FramebufferTexture2D, "glFramebufferTexture2D");
  GENIE_GL_LOAD(DrawBuffers, "glDrawBuffers");
  GENIE_GL_LOAD(CheckFramebufferStatus, "glCheckFramebufferStatus");
  GENIE_GL_LOAD(GenVertexArrays, "glGenVertexArrays");
  GENIE_GL_LOAD(BindVertexArray, "glBindVertexArray");
  GENIE_GL_LOAD(DeleteVertexArrays, "glDeleteVertexArrays");
  GENIE_GL_LOAD(GenBuffers, "glGenBuffers");
  GENIE_GL_LOAD(BindBuffer, "glBindBuffer");
  GENIE_GL_LOAD(BufferData, "glBufferData");
  GENIE_GL_LOAD(DeleteBuffers, "glDeleteBuffers");
  GENIE_GL_LOAD(BindBufferBase, "glBindBufferBase");
  GENIE_GL_LOAD(VertexAttribPointer, "glVertexAttribPointer");
  GENIE_GL_LOAD(EnableVertexAttribArray, "glEnableVertexAttribArray");
  GENIE_GL_LOAD(CreateShader, "glCreateShader");
  GENIE_GL_LOAD(ShaderSource, "glShaderSource");
  GENIE_GL_LOAD(CompileShader, "glCompileShader");
  GENIE_GL_LOAD(GetShaderiv, "glGetShaderiv");
  GENIE_GL_LOAD(GetShaderInfoLog, "glGetShaderInfoLog");
  GENIE_GL_LOAD(DeleteShader, "glDeleteShader");
  GENIE_GL_LOAD(CreateProgram, "glCreateProgram");
  GENIE_GL_LOAD(AttachShader, "glAttachShader");
  GENIE_GL_LOAD(LinkProgram, "glLinkProgram");
  GENIE_GL_LOAD(GetProgramiv, "glGetProgramiv");
  GENIE_GL_LOAD(GetProgramInfoLog, "glGetProgramInfoLog");
  GENIE_GL_LOAD(DeleteProgram, "glDeleteProgram");
  GENIE_GL_LOAD(UseProgram, "glUseProgram");
  GENIE_GL_LOAD(GetUniformLocation, "glGetUniformLocation");
  GENIE_GL_LOAD(Uniform1i, "glUniform1i");
  GENIE_GL_LOAD(GetUniformBlockIndex, "glGetUniformBlockIndex");
  GENIE_GL_LOAD(UniformBlockBinding, "glUniformBlockBinding");
  GENIE_GL_LOAD(ActiveTexture, "glActiveTexture");
  GENIE_GL_LOAD(BlendFuncSeparate, "glBlendFuncSeparate");
  GENIE_GL_LOAD(BlendEquation, "glBlendEquation");
  GENIE_GL_LOAD(GetStringi, "glGetStringi");
  GENIE_GL_LOAD(VertexAttribIPointer, "glVertexAttribIPointer");
  GENIE_GL_LOAD(DisableVertexAttribArray, "glDisableVertexAttribArray");
  GENIE_GL_LOAD(GenSamplers, "glGenSamplers");
  GENIE_GL_LOAD(DeleteSamplers, "glDeleteSamplers");
  GENIE_GL_LOAD(BindSampler, "glBindSampler");
  GENIE_GL_LOAD(SamplerParameteri, "glSamplerParameteri");
  GENIE_GL_LOAD(GenerateMipmap, "glGenerateMipmap");
#undef GENIE_GL_LOAD

#ifdef GENIE_GL_ES
  // GLES 3.0 can sample RGBA16F but only renders to it with
  // EXT_color_buffer_float (WebGL2 exposes the same name).
  float_targets_supported_ = false;
  if (gl_.GetStringi) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
      const auto* name = reinterpret_cast<const char*>(gl_.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
      if (name && std::strcmp(name, "GL_EXT_color_buffer_float") == 0)
        float_targets_supported_ = true;
    }
  }
#else
  float_targets_supported_ = true; // core in desktop GL 3.0+
#endif
}

bool sdl3_gl_renderer::backend_supports_target_format(gpu_target_format format) const {
  return format == gpu_target_format::RGBA8 || float_targets_supported_;
}

void sdl3_gl_renderer::setup() {
  // Closing the window arrives as SDL_EVENT_WINDOW_CLOSE_REQUESTED only, so
  // the editor can ask first; SDL_EVENT_QUIT (Ctrl+C, the OS) always quits.
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
  SDL_Init(SDL_INIT_VIDEO);

#ifdef GENIE_GL_ES
  // GLES 3.0 profile (WebGL2 in the browser build, see
  // spec/20_webassembly/DESIGN.md section 3).
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

  SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  if (fullscreen_)
    flags |= SDL_WINDOW_FULLSCREEN; // desktop-resolution fullscreen
  window_ = SDL_CreateWindow(title_.c_str(), width_, height_, flags);
  if (!window_)
    throw renderer_unavailable(std::string("sdl3_gl_renderer: SDL_CreateWindow failed: ") + SDL_GetError());
  set_display_scale(SDL_GetWindowDisplayScale(window_));
  scale_window(window_, width_, height_);
  set_genie_window_icon(window_); // best effort

  gl_context_ = SDL_GL_CreateContext(window_);
  if (!gl_context_)
    throw renderer_unavailable(std::string("sdl3_gl_renderer: SDL_GL_CreateContext failed: ") + SDL_GetError());

  if (!SDL_GL_MakeCurrent(window_, gl_context_))
    throw renderer_unavailable(std::string("sdl3_gl_renderer: SDL_GL_MakeCurrent failed: ") + SDL_GetError());
  // Vsync off: wish::server::render_loop() already paces frames independent
  // of vsync (its kMinFrameInterval cap, ~60 FPS) precisely because vsync
  // "may be unavailable or a no-op on some drivers" -- on some OpenGL
  // stacks (e.g. a software/passthrough driver under WSL with no real
  // display refresh signal), SDL_GL_SwapWindow() under
  // SDL_GL_SetSwapInterval(1) can block indefinitely waiting for a vblank that
  // never arrives, which freezes the render thread (and, since it never returns
  // to poll_events(), makes the whole window appear unresponsive -- it stops
  // pumping the window manager's close/redraw events too).
  // SDL_GL_SetSwapInterval(0) makes every swap return immediately, matching
  // sdl3_gpu_renderer's own reliance on the render loop's sleep-based cap
  // rather than driver vsync.
#ifdef __EMSCRIPTEN__
  // In the browser, the swap interval picks how Emscripten schedules the
  // main loop: 1 is requestAnimationFrame (display-paced, paused in
  // background tabs), 0 would fall back to setTimeout. The WSL hang above
  // can't happen here.
  SDL_GL_SetSwapInterval(1);
#else
  // Opt-in (set_window_options()), for drivers known to deliver vblanks.
  SDL_GL_SetSwapInterval(vsync_ ? 1 : 0);
#endif

  load_gl_functions();

  ImGui::CreateContext();
  ImPlot::CreateContext(); // for Plot widgets (the performance panel)
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  // See sdl3_gpu_renderer.cpp's identical setup lines for why both of these
  // are needed here (docking off by default; body click-drag over a Window
  // -- e.g. the Viewport's scene image -- would otherwise also drag it).
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  // Editor convention (Godot/Unity): dragging a panel's tab docks it
  // without holding Shift (spec/21_editor_ux/DESIGN.md section 10).
  io.ConfigDockingWithShift = false;
  io.ConfigWindowsMoveFromTitleBarOnly = true;
  ImGui::GetStyle().ScaleAllSizes(ui_scale());
  set_ui_font_size(font_size_);
  add_ui_font(static_cast<float>(font_size_) * ui_scale());

  ImGui_ImplSDL3_InitForOpenGL(window_, gl_context_);
#ifdef GENIE_GL_ES
  ImGui_ImplOpenGL3_Init("#version 300 es");
#else
  ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
}

void sdl3_gl_renderer::teardown() {
  destroy_gpu_timer();
  for (auto& [key, group] : target_groups_)
    destroy_target_group(group);
  target_groups_.clear();
  for (auto& [key, group] : persistent_groups_)
    destroy_target_group(group);
  persistent_groups_.clear();

  for (auto& [key, compiled] : pipeline_cache_) {
    if (compiled.vao)
      gl_.DeleteVertexArrays(1, &compiled.vao);
    if (compiled.vbo)
      gl_.DeleteBuffers(1, &compiled.vbo);
    if (compiled.ebo)
      gl_.DeleteBuffers(1, &compiled.ebo);
    if (compiled.program)
      gl_.DeleteProgram(compiled.program);
  }
  pipeline_cache_.clear();

  if (quad_vao_) {
    gl_.DeleteVertexArrays(1, &quad_vao_);
    gl_.DeleteBuffers(1, &quad_indices_);
    quad_vao_ = quad_indices_ = 0;
    quad_capacity_ = quad_attributes_ = 0;
  }
  for (GLuint& buffer : stream_buffers_) {
    if (buffer)
      gl_.DeleteBuffers(1, &buffer);
    buffer = 0;
  }
  if (sampler_objects_[0]) {
    gl_.DeleteSamplers(kSamplerObjects, sampler_objects_);
    std::fill(std::begin(sampler_objects_), std::end(sampler_objects_), 0);
  }
  bound_samplers_ = {};
  forget_gl_state();

  if (uniform_buffer_)
    gl_.DeleteBuffers(1, &uniform_buffer_);
  uniform_buffer_ = 0;

  for (auto& [key, id] : texture_cache_) {
    auto tex = static_cast<GLuint>(id);
    if (tex)
      glDeleteTextures(1, &tex);
  }
  texture_cache_.clear();
  texture_dims_.clear();
  resident_textures_ = 0;
  resident_texture_bytes_ = 0;
  for (auto& [key, id] : solid_texture_cache_) {
    auto tex = static_cast<GLuint>(id);
    if (tex)
      glDeleteTextures(1, &tex);
  }
  solid_texture_cache_.clear();

  cursor_.release();
  if (ImGui::GetCurrentContext()) {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
  }

  if (gl_context_)
    SDL_GL_DestroyContext(gl_context_);
  if (window_)
    SDL_DestroyWindow(window_);
  gl_context_ = nullptr;
  window_ = nullptr;
}

bool sdl3_gl_renderer::should_quit() const {
  return quit_.load(std::memory_order_acquire) || close_requested();
}

bool sdl3_gl_renderer::poll_events() {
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

#if !defined(GENIE_GL_ES) && !defined(__EMSCRIPTEN__)
namespace {

struct timer_functions {
  PFNGLGENQUERIESPROC gen = nullptr;
  PFNGLDELETEQUERIESPROC destroy = nullptr;
  PFNGLBEGINQUERYPROC begin = nullptr;
  PFNGLENDQUERYPROC end = nullptr;
  PFNGLGETQUERYOBJECTIVPROC get_int = nullptr;
  PFNGLGETQUERYOBJECTUI64VPROC get_u64 = nullptr;
  bool ok = false;
};

/// Loaded on first use, with the renderer's context current.
const timer_functions& timers() {
  static const timer_functions f = [] {
    timer_functions t;
    auto load = [](const char* name) { return SDL_GL_GetProcAddress(name); };
    t.gen = reinterpret_cast<PFNGLGENQUERIESPROC>(load("glGenQueries"));
    t.destroy = reinterpret_cast<PFNGLDELETEQUERIESPROC>(load("glDeleteQueries"));
    t.begin = reinterpret_cast<PFNGLBEGINQUERYPROC>(load("glBeginQuery"));
    t.end = reinterpret_cast<PFNGLENDQUERYPROC>(load("glEndQuery"));
    t.get_int = reinterpret_cast<PFNGLGETQUERYOBJECTIVPROC>(load("glGetQueryObjectiv"));
    t.get_u64 = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VPROC>(load("glGetQueryObjectui64v"));
    t.ok = t.gen && t.destroy && t.begin && t.end && t.get_int && t.get_u64;
    return t;
  }();
  return f;
}

} // namespace

void sdl3_gl_renderer::begin_gpu_timer() {
  perf::monitor& m = perf::monitor::instance();
  if (!m.enabled() || !timers().ok)
    return;
  if (!timer_queries_[0])
    timers().gen(kTimerQueries, timer_queries_);
  for (int i = 0; i < kTimerQueries; ++i) {
    GLint ready = 0;
    if (timer_pending_[i])
      timers().get_int(timer_queries_[i], GL_QUERY_RESULT_AVAILABLE, &ready);
    if (ready) {
      GLuint64 ns = 0;
      timers().get_u64(timer_queries_[i], GL_QUERY_RESULT, &ns);
      gpu_ms_ = static_cast<double>(ns) / 1.0e6;
      timer_pending_[i] = false;
    }
  }
  if (gpu_ms_ >= 0.0)
    m.set(perf::counter_id::gpu_ms, gpu_ms_);
  // A query the GPU has not finished is skipped rather than waited for.
  if (!timer_pending_[timer_index_]) {
    timers().begin(GL_TIME_ELAPSED, timer_queries_[timer_index_]);
    timer_open_ = true;
  }
}

void sdl3_gl_renderer::end_gpu_timer() {
  if (!timer_open_)
    return;
  timers().end(GL_TIME_ELAPSED);
  timer_open_ = false;
  timer_pending_[timer_index_] = true;
  timer_index_ = (timer_index_ + 1) % kTimerQueries;
}

void sdl3_gl_renderer::destroy_gpu_timer() {
  if (timer_queries_[0])
    timers().destroy(kTimerQueries, timer_queries_);
  for (int i = 0; i < kTimerQueries; ++i) {
    timer_queries_[i] = 0;
    timer_pending_[i] = false;
  }
  timer_open_ = false;
  gpu_ms_ = -1.0;
}
#else
void sdl3_gl_renderer::begin_gpu_timer() {}
void sdl3_gl_renderer::end_gpu_timer() {}
void sdl3_gl_renderer::destroy_gpu_timer() {}
#endif

void sdl3_gl_renderer::begin_frame() {
  perf::monitor::instance().begin_frame();
  begin_gpu_timer();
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

  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  feed_injected_input(*injected_input());
  imgui_renderer::begin_frame(); // -> ImGui::NewFrame()
}

void sdl3_gl_renderer::render_server_frame(const std::vector<bdg::wish::sync_context_ptr>& sessions) {
  // See sdl3_gpu_renderer::render_server_frame()'s identical implementation
  // and update_session()'s doc comment (genie_ui_renderer.hpp) for the
  // rationale.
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

void sdl3_gl_renderer::render_session(const bdg::wish::ui_element& root, const bdg::wish::context& s) {
  std::optional<perf::scope> panel;
  if (is_perf_panel(root))
    panel.emplace(perf::system_id::perf_panel);
  bdg::wish::imgui_renderer::render_session(root, s);
}

void sdl3_gl_renderer::end_frame() {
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
  publish_backend_memory(draw_data, texture_dims_, dynamic_texture_dims_,
      [](auto tex) { return reinterpret_cast<const void*>(static_cast<uintptr_t>(tex)); },
      {}, target_groups_, persistent_groups_);

  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
  int draw_w = 0, draw_h = 0;
  SDL_GetWindowSizeInPixels(window_, &draw_w, &draw_h);
  glViewport(0, 0, draw_w, draw_h);
  glClearColor(30.0f / 255.0f, 30.0f / 255.0f, 30.0f / 255.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  ImGui_ImplOpenGL3_RenderDrawData(draw_data);

  // Before SDL_GL_SwapWindow(), the last point at which glReadPixels() still
  // sees this frame's pixels.
  if (frame_capture_wanted())
    complete_frame_captures(
        static_cast<uint32_t>(draw_w), static_cast<uint32_t>(draw_h), read_frame_rgba(draw_w, draw_h));

  perf_submit.reset();
  end_gpu_timer();
  perf::monitor::instance().begin_present();
  SDL_GL_SwapWindow(window_);
  perf::monitor::instance().end_present();
}

std::vector<uint8_t> sdl3_gl_renderer::read_frame_rgba(int width, int height) {
  if (width <= 0 || height <= 0)
    return {};

  std::vector<uint8_t> bottom_up(static_cast<size_t>(width) * height * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());

  // glReadPixels' origin is bottom-left; captures are top-down -- flip.
  std::vector<uint8_t> top_down(bottom_up.size());
  size_t row_bytes = static_cast<size_t>(width) * 4;
  for (int row = 0; row < height; ++row)
    std::memcpy(
        top_down.data() + row * row_bytes, bottom_up.data() + (height - 1 - row) * row_bytes, row_bytes);
  return top_down;
}

GLuint sdl3_gl_renderer::create_rgba8_texture(uint32_t width, uint32_t height, const void* pixels) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0); // complete for the mipmapped sampler
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
      GL_UNSIGNED_BYTE, pixels);
  glBindTexture(GL_TEXTURE_2D, 0);
  return tex;
}

GLuint sdl3_gl_renderer::create_rgba16f_texture(uint32_t width, uint32_t height) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
      GL_HALF_FLOAT, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);
  return tex;
}

void sdl3_gl_renderer::make_mipmaps(GLuint tex, uint32_t width, uint32_t height) {
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mip_levels_of(width, height));
  gl_.GenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
}

void sdl3_gl_renderer::upload_pixels_to_texture(GLuint tex, uint32_t width, uint32_t height, const void* pixels) {
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexSubImage2D(
      GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE,
      pixels);
  glBindTexture(GL_TEXTURE_2D, 0);
}

void sdl3_gl_renderer::release_stale_texture(const std::string& src) {
  if (texture_cache_.count(src) && texture_times_[src] != write_time_of(src))
    release_texture(src);
}

void sdl3_gl_renderer::release_texture(const std::string& src) {
  auto it = texture_cache_.find(src);
  if (it == texture_cache_.end())
    return;
  if (it->second) { // a failed load is cached as no texture
    GLuint tex = static_cast<GLuint>(it->second);
    forget_gl_state();
    glDeleteTextures(1, &tex);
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

ImTextureID sdl3_gl_renderer::get_or_load_texture(const std::string& src, const std::filesystem::path&,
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

  GLuint tex = create_rgba8_texture(static_cast<uint32_t>(w), static_cast<uint32_t>(h), pixels);
  stbi_image_free(pixels);
  make_mipmaps(tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h));

  ImTextureID id = static_cast<ImTextureID>(tex);
  texture_cache_[src] = id;
  note_texture(id, src);
  ++resident_textures_;
  resident_texture_bytes_ += path_texture_bytes(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  texture_dims_[src] = {static_cast<uint32_t>(w), static_cast<uint32_t>(h)};
  return id;
}

void sdl3_gl_renderer::upload_texture_rows(
    const std::string& src, int width, int height, const uint8_t* rgba, int first_row, int rows) {
  if (texture_cache_.count(src))
    return; // loaded meanwhile; a leftover partial texture dies with the context
  auto it = partial_textures_.find(src);
  if (it == partial_textures_.end()) {
    if (first_row != 0)
      return;
    it = partial_textures_
             .emplace(src, create_rgba8_texture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), nullptr))
             .first;
  }
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, it->second);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first_row, width, rows, GL_RGBA, GL_UNSIGNED_BYTE,
      rgba + static_cast<size_t>(first_row) * static_cast<size_t>(width) * 4u);
  glBindTexture(GL_TEXTURE_2D, 0);
  if (first_row + rows >= height) {
    make_mipmaps(it->second, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    texture_cache_[src] = static_cast<ImTextureID>(it->second);
    note_texture(texture_cache_[src], src);
    ++resident_textures_;
    resident_texture_bytes_ += path_texture_bytes(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    texture_dims_[src] = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    texture_times_[src] = write_time_of(src);
    partial_textures_.erase(it);
  }
}

ImFont* sdl3_gl_renderer::get_or_load_font(const std::string& path, float size) {
  FontKey key{path, size};
  auto it = font_cache_.find(key);
  if (it != font_cache_.end())
    return it->second;

  ImFont* loaded =
      std::filesystem::exists(path) ? ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size) : nullptr;
  font_cache_[key] = loaded;
  return nullptr; // Not uploaded to the GPU yet this frame -- ready next frame.
}

sdl3_gl_renderer::target_group_state& sdl3_gl_renderer::target_group_for(const gpu_pass_desc& desc) {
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
  gl_.GenFramebuffers(1, &group.fbo);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, group.fbo);

  group.color_textures.resize(static_cast<size_t>(desc.color_count));
  std::vector<GLenum> draw_buffers(static_cast<size_t>(desc.color_count));
  for (int i = 0; i < desc.color_count; ++i) {
    GLuint tex = desc.format == gpu_target_format::RGBA16F
        ? create_rgba16f_texture(static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height))
        : create_rgba8_texture(static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height), nullptr);
    group.color_textures[static_cast<size_t>(i)] = tex;
    GLenum attachment = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D, tex, 0);
    draw_buffers[static_cast<size_t>(i)] = attachment;
  }
  gl_.DrawBuffers(static_cast<GLsizei>(draw_buffers.size()), draw_buffers.data());

  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);

  if (it != groups.end())
    destroy_target_group(it->second);
  groups[key] = std::move(group);
  return groups[key];
}

void sdl3_gl_renderer::release_gpu_targets(uint64_t target_id) {
  auto it = persistent_groups_.find(target_id);
  if (it == persistent_groups_.end())
    return;
  destroy_target_group(it->second);
  persistent_groups_.erase(it);
}

void sdl3_gl_renderer::destroy_target_group(target_group_state& group) {
  forget_gl_state();
  for (auto tex : group.color_textures) {
    if (tex)
      glDeleteTextures(1, &tex);
  }
  if (group.fbo)
    gl_.DeleteFramebuffers(1, &group.fbo);
}

gpu_target_group sdl3_gl_renderer::begin_gpu_pass(const gpu_pass_desc& desc) {
  target_group_state& group = target_group_for(desc);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, group.fbo);
  glViewport(0, 0, group.width, group.height);

  std::array<GLenum, 8> draw_buffers{}; // more than any pass has targets
  const size_t targets = std::min(group.color_textures.size(), draw_buffers.size());
  for (size_t i = 0; i < targets; ++i)
    draw_buffers[i] = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
  gl_.DrawBuffers(static_cast<GLsizei>(targets), draw_buffers.data());

  glDisable(GL_SCISSOR_TEST); // a pass starts unrestricted, and clears it all
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  current_group_ = &group;
  forget_gl_state();
  return reinterpret_cast<gpu_target_group>(&group);
}

void sdl3_gl_renderer::end_gpu_pass() {
  // ImGui draws with its own state: leave no sampler or vertex array bound.
  for (size_t unit = 0; unit < bound_samplers_.size(); ++unit) {
    if (bound_samplers_[unit]) {
      gl_.BindSampler(static_cast<GLuint>(unit), 0);
      bound_samplers_[unit] = 0;
    }
  }
  bind_vertex_array(0);
  gl_.ActiveTexture(GL_TEXTURE0);
  glDisable(GL_SCISSOR_TEST);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
  current_group_ = nullptr;
}

void sdl3_gl_renderer::set_gpu_scissor(const std::optional<rect>& clip) {
  if (!current_group_)
    return;
  if (!clip) {
    glDisable(GL_SCISSOR_TEST);
    return;
  }
  // GL maps clip-space y = -1 to row 0, glScissor's origin row.
  const float w = static_cast<float>(current_group_->width);
  const float h = static_cast<float>(current_group_->height);
  const int x0 = std::clamp(static_cast<int>(std::lround((clip->min.x + 1.0f) * 0.5f * w)), 0, current_group_->width);
  const int x1 = std::clamp(static_cast<int>(std::lround((clip->max.x + 1.0f) * 0.5f * w)), 0, current_group_->width);
  const int y0 = std::clamp(static_cast<int>(std::lround((clip->min.y + 1.0f) * 0.5f * h)), 0, current_group_->height);
  const int y1 = std::clamp(static_cast<int>(std::lround((clip->max.y + 1.0f) * 0.5f * h)), 0, current_group_->height);
  glEnable(GL_SCISSOR_TEST);
  glScissor(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
}

bool sdl3_gl_renderer::read_gpu_target(gpu_target_group targets, int color_index, std::vector<uint8_t>& rgba) {
  rgba.clear();
  auto* group = reinterpret_cast<target_group_state*>(targets);
  if (!group || !group->fbo || color_index < 0 || static_cast<size_t>(color_index) >= group->color_textures.size())
    return false;

  rgba.resize(static_cast<size_t>(group->width) * static_cast<size_t>(group->height) * 4);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, group->fbo);
  glReadBuffer(GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(color_index));
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  // Row 0 of the texture is the screen's top row (see begin_gpu_pass()'s
  // callers), which is also the first row glReadPixels returns: no flip.
  if (group->format == gpu_target_format::RGBA16F) {
    // Float colour buffers read back as GL_FLOAT (GLES 3.0 allows nothing
    // else for them); clamp and quantize like an RGBA8 read.
    std::vector<float> floats(rgba.size());
    glReadPixels(0, 0, group->width, group->height, GL_RGBA, GL_FLOAT, floats.data());
    for (size_t i = 0; i < rgba.size(); ++i)
      rgba[i] = static_cast<uint8_t>(std::clamp(floats[i], 0.0f, 1.0f) * 255.0f + 0.5f);
  } else {
    glReadPixels(0, 0, group->width, group->height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  }
  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

gpu_pipeline_id sdl3_gl_renderer::create_gpu_pipeline(const gpu_pipeline_desc& desc) {
  const uint64_t key = pipeline_desc_key(desc);
  auto [first, last] = pipeline_cache_.equal_range(key);
  for (auto it = first; it != last; ++it) {
    if (it->second.desc == desc) // the hash alone may collide
      return reinterpret_cast<gpu_pipeline_id>(&it->second);
  }

  auto compile = [&](GLenum stage, const std::string& desktop_source) -> GLuint {
    GLuint shader = gl_.CreateShader(stage);
#ifdef GENIE_GL_ES
    const std::string source = gl_gbuffer_shaders::to_gles300(desktop_source);
#else
    const std::string& source = desktop_source;
#endif
    const char* src = source.c_str();
    gl_.ShaderSource(shader, 1, &src, nullptr);
    gl_.CompileShader(shader);
    GLint ok = GL_FALSE;
    gl_.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
      char log[1024];
      GLsizei len = 0;
      gl_.GetShaderInfoLog(shader, sizeof(log), &len, log);
      gl_.DeleteShader(shader);
      throw std::runtime_error(std::string("sdl3_gl_renderer: shader compile failed: ") + std::string(log, len));
    }
    return shader;
  };

  GLuint vs = compile(GL_VERTEX_SHADER, desc.vertex_shader.glsl_desktop_source);
  GLuint fs = compile(GL_FRAGMENT_SHADER, desc.fragment_shader.glsl_desktop_source);

  GLuint program = gl_.CreateProgram();
  gl_.AttachShader(program, vs);
  gl_.AttachShader(program, fs);
  gl_.LinkProgram(program);
  GLint linked = GL_FALSE;
  gl_.GetProgramiv(program, GL_LINK_STATUS, &linked);
  gl_.DeleteShader(vs);
  gl_.DeleteShader(fs);
  if (linked == GL_FALSE) {
    char log[1024];
    GLsizei len = 0;
    gl_.GetProgramInfoLog(program, sizeof(log), &len, log);
    gl_.DeleteProgram(program);
    throw std::runtime_error(std::string("sdl3_gl_renderer: program link failed: ") + std::string(log, len));
  }

  compiled_pipeline compiled;
  compiled.desc = desc;
  compiled.program = program;

  forget_gl_state();
  gl_.GenVertexArrays(1, &compiled.vao);
  gl_.GenBuffers(1, &compiled.vbo);
  gl_.GenBuffers(1, &compiled.ebo);
  gl_.BindVertexArray(compiled.vao);
  set_attributes(desc, 0, compiled.vbo, 0);
  gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, compiled.ebo);
  gl_.BindVertexArray(0);

  // Sampler uniform locations, in declared texture order: a fixed
  // candidate-name list for the built-in shaders. Texture i is unit i, set
  // once here.
  static const char* const kSamplerNames[] = {
      "albedo_tex", "normal_tex", "shadow_tex", "facing_tex", "occlusion_tex", "sight_tex"};
  std::vector<GLint> locations;
  if (desc.fragment_shader.glsl_sampler_names.empty()) {
    for (const char* name : kSamplerNames) {
      GLint loc = gl_.GetUniformLocation(program, name);
      if (loc >= 0)
        locations.push_back(loc);
    }
  } else {
    // Named bindings (post-processing passes, spec/34 DESIGN 5.4, and
    // sprite shaders, spec/63 section 3.3): every
    // binding keeps its slot even if the compiler dropped an unused sampler
    // (location -1), so texture i always lands on unit i.
    for (const std::string& name : desc.fragment_shader.glsl_sampler_names)
      locations.push_back(gl_.GetUniformLocation(program, name.c_str()));
  }
  compiled.samplers = std::min(locations.size(), kMaxUnits);
  gl_.UseProgram(program);
  for (size_t i = 0; i < compiled.samplers; ++i) {
    if (locations[i] >= 0)
      gl_.Uniform1i(locations[i], static_cast<GLint>(i));
  }

  const std::string& block_name = desc.fragment_shader.glsl_uniform_block.empty()
      ? std::string("LightingUniforms")
      : desc.fragment_shader.glsl_uniform_block;
  compiled.uniform_block_index = gl_.GetUniformBlockIndex(program, block_name.c_str());
  if (compiled.uniform_block_index != GL_INVALID_INDEX)
    gl_.UniformBlockBinding(program, compiled.uniform_block_index, /*binding=*/0);

  const auto inserted = pipeline_cache_.emplace(key, std::move(compiled));
  return reinterpret_cast<gpu_pipeline_id>(&inserted->second);
}

void sdl3_gl_renderer::forget_gl_state() {
  bound_ = {};
  bound_.textures.fill(kUnknown);
}

void sdl3_gl_renderer::use_program(GLuint program) {
  if (bound_.program != program) {
    gl_.UseProgram(program);
    bound_.program = program;
  }
}

void sdl3_gl_renderer::bind_vertex_array(GLuint vao) {
  if (bound_.vao != vao) {
    gl_.BindVertexArray(vao);
    bound_.vao = vao;
  }
}

void sdl3_gl_renderer::bind_textures(
    const compiled_pipeline& compiled,
    std::span<const ImTextureID> textures,
    const quad_batch* batch) {
  if (!sampler_objects_[0]) {
    gl_.GenSamplers(kSamplerObjects, sampler_objects_);
    for (int i = 0; i < kSamplerObjects; ++i) {
      const GLint filter = i < kMipmapSamplers && i & 1 ? GL_NEAREST : GL_LINEAR;
      const GLint wrap = i < kMipmapSamplers && i & 2 ? GL_REPEAT : GL_CLAMP_TO_EDGE;
      const int mip_levels = i < kMipmapSamplers ? 0 : i - kMipmapSamplers + 1;
      gl_.SamplerParameteri(sampler_objects_[i], GL_TEXTURE_MIN_FILTER, mip_levels ? GL_LINEAR_MIPMAP_LINEAR : filter);
      gl_.SamplerParameteri(sampler_objects_[i], GL_TEXTURE_MAX_LOD, mip_levels);
      gl_.SamplerParameteri(sampler_objects_[i], GL_TEXTURE_MAG_FILTER, filter);
      gl_.SamplerParameteri(sampler_objects_[i], GL_TEXTURE_WRAP_S, wrap);
      gl_.SamplerParameteri(sampler_objects_[i], GL_TEXTURE_WRAP_T, wrap);
    }
  }
  const std::vector<gpu_sampler_state>& overrides = compiled.desc.fragment_shader.samplers;
  for (size_t i = 0; i < textures.size() && i < compiled.samplers; ++i) {
    note_texture_used(textures[i]);
    const auto texture = static_cast<GLuint>(textures[i]);
    if (bound_.textures[i] != texture) {
      gl_.ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
      glBindTexture(GL_TEXTURE_2D, texture);
      bound_.textures[i] = texture;
    }
    const gpu_sampler_state state = sampler_state_for(overrides, i, textures[i], batch);
    const bool nearest = state.filter == texture_filter::Nearest;
    const bool repeat = state.wrap == texture_wrap::Repeat;
    const GLuint sampler = sampler_objects_[state.mip_levels > 0
            ? kMipmapSamplers + std::min<int>(state.mip_levels, kMaxMipLevels) - 1
            : (nearest ? 1 : 0) + (repeat ? 2 : 0)];
    if (bound_samplers_[i] != sampler) {
      gl_.BindSampler(static_cast<GLuint>(i), sampler);
      bound_samplers_[i] = sampler;
    }
  }
}

void sdl3_gl_renderer::apply_draw_state(
    const compiled_pipeline& compiled, const void* uniform_data, size_t uniform_bytes) {
  if (uniform_data && uniform_bytes > 0 && compiled.uniform_block_index != GL_INVALID_INDEX) {
    if (!uniform_buffer_)
      gl_.GenBuffers(1, &uniform_buffer_);
    // Orphan-and-respecify every call (like the vertex buffers) rather than
    // tracking a grown capacity separately.
    gl_.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer_);
    gl_.BufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(uniform_bytes), uniform_data, GL_DYNAMIC_DRAW);
    gl_.BindBufferBase(GL_UNIFORM_BUFFER, 0, uniform_buffer_);
  }

  // No depth test anywhere: overlap is decided by draw order
  // (spec/28_unified_deferred_rendering/DESIGN.md).
  glDisable(GL_DEPTH_TEST);

  const gpu_blend_mode blend = compiled.desc.blend_mode;
  if (bound_.blend == blend)
    return;
  bound_.blend = blend;
  switch (blend) {
    case gpu_blend_mode::Over:
      glEnable(GL_BLEND);
      gl_.BlendEquation(GL_FUNC_ADD);
      gl_.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      break;
    case gpu_blend_mode::Max:
      glEnable(GL_BLEND);
      gl_.BlendEquation(GL_MAX);
      break;
    case gpu_blend_mode::Erase:
      glEnable(GL_BLEND);
      gl_.BlendEquation(GL_FUNC_ADD);
      gl_.BlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
      break;
    case gpu_blend_mode::None:
      glDisable(GL_BLEND);
      break;
  }
}

void sdl3_gl_renderer::set_attributes(
    const gpu_pipeline_desc& desc, uint32_t stream, GLuint buffer, uint32_t offset) {
  gl_.BindBuffer(GL_ARRAY_BUFFER, buffer);
  const auto stride = static_cast<GLsizei>(stream == 0 ? desc.vertex_stride : desc.second_stride);
  for (size_t i = 0; i < desc.vertex_layout.size(); ++i) {
    const gpu_vertex_attr& attr = desc.vertex_layout[i];
    if (attr.buffer != stream)
      continue;
    const gl_attr gl = to_gl_attr(attr.fmt);
    const auto location = static_cast<GLuint>(i);
    const void* at = reinterpret_cast<const void*>(uintptr_t{offset} + attr.offset);
    gl_.EnableVertexAttribArray(location);
    if (gl.integer)
      gl_.VertexAttribIPointer(location, gl.components, gl.type, stride, at);
    else
      gl_.VertexAttribPointer(location, gl.components, gl.type, gl.normalized, stride, at);
  }
}

void sdl3_gl_renderer::draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count,
    const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data,
    size_t uniform_bytes) {
  if (!current_group_ || !pipeline)
    return;

  auto* compiled = reinterpret_cast<compiled_pipeline*>(pipeline);
  use_program(compiled->program);
  bind_vertex_array(compiled->vao);

  uint32_t vbytes = compiled->desc.vertex_stride * static_cast<uint32_t>(vertex_count);
  uint32_t ibytes = static_cast<uint32_t>(index_count) * sizeof(uint16_t);
  gl_.BindBuffer(GL_ARRAY_BUFFER, compiled->vbo);
  gl_.BufferData(GL_ARRAY_BUFFER, vbytes, vertex_data, GL_STREAM_DRAW);
  gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, compiled->ebo);
  gl_.BufferData(GL_ELEMENT_ARRAY_BUFFER, ibytes, indices, GL_STREAM_DRAW);

  bind_textures(*compiled, textures);
  apply_draw_state(*compiled, uniform_data, uniform_bytes);
  glDrawElements(GL_TRIANGLES, index_count, GL_UNSIGNED_SHORT, nullptr);
}

geometry_buffer sdl3_gl_renderer::upload_geometry(std::span<const std::byte> vertices) {
  if (vertices.empty())
    return {};
  GLuint& buffer = stream_buffers_[stream_at_];
  stream_at_ = (stream_at_ + 1) % stream_buffers_.size();
  if (!buffer)
    gl_.GenBuffers(1, &buffer);
  // Respecified whole: the driver keeps the old storage for pending draws.
  gl_.BindBuffer(GL_ARRAY_BUFFER, buffer);
  gl_.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size()), vertices.data(), GL_STREAM_DRAW);
  return {buffer, 0};
}

void sdl3_gl_renderer::draw_quads(const quad_batch& batch) {
  if (!current_group_ || !batch.pipeline || !batch.vertices || batch.quad_count == 0)
    return;
  auto* compiled = reinterpret_cast<compiled_pipeline*>(batch.pipeline);
  if (!quad_vao_) {
    gl_.GenVertexArrays(1, &quad_vao_);
    gl_.GenBuffers(1, &quad_indices_);
  }
  use_program(compiled->program);
  bind_vertex_array(quad_vao_);

  // The element buffer binding belongs to the VAO.
  const uint32_t quads = batch.first_quad + batch.quad_count;
  if (quads > quad_capacity_) {
    quad_capacity_ = std::max({quads, quad_capacity_ * 2, 4096u});
    std::vector<uint32_t> indices;
    indices.reserve(size_t{quad_capacity_} * 6);
    for (uint32_t quad = 0; quad < quad_capacity_; ++quad) {
      for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
        indices.push_back(quad * 4 + corner);
    }
    gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_indices_);
    gl_.BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)),
        indices.data(), GL_STATIC_DRAW);
  }

  auto same = [](const geometry_buffer& a, const geometry_buffer& b) {
    return a.buffer == b.buffer && a.offset == b.offset;
  };
  if (bound_.quad_pipeline != compiled || !same(bound_.quad_vertices, batch.vertices) ||
      !same(bound_.quad_second, batch.second)) {
    for (uint32_t location = 0; location < quad_attributes_; ++location)
      gl_.DisableVertexAttribArray(location);
    quad_attributes_ = static_cast<uint32_t>(compiled->desc.vertex_layout.size());
    set_attributes(compiled->desc, 0, static_cast<GLuint>(batch.vertices.buffer), batch.vertices.offset);
    if (batch.second)
      set_attributes(compiled->desc, 1, static_cast<GLuint>(batch.second.buffer), batch.second.offset);
    bound_.quad_pipeline = compiled;
    bound_.quad_vertices = batch.vertices;
    bound_.quad_second = batch.second;
  }

  bind_textures(*compiled, batch.textures, &batch);
  apply_draw_state(*compiled, batch.uniforms.data(), batch.uniforms.size());
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(batch.quad_count * 6), GL_UNSIGNED_INT,
      reinterpret_cast<const void*>(uintptr_t{batch.first_quad} * 6 * sizeof(uint32_t)));
}

ImTextureID sdl3_gl_renderer::gpu_target_texture(gpu_target_group targets, int color_index) {
  auto* group = reinterpret_cast<target_group_state*>(targets);
  if (!group || color_index < 0 || static_cast<size_t>(color_index) >= group->color_textures.size())
    return ImTextureID{};
  return static_cast<ImTextureID>(group->color_textures[static_cast<size_t>(color_index)]);
}

ImTextureID sdl3_gl_renderer::create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  uint32_t key = (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
  auto it = solid_texture_cache_.find(key);
  if (it != solid_texture_cache_.end())
    return it->second;

  uint8_t pixel[4] = {r, g, b, a};
  GLuint tex = create_rgba8_texture(1, 1, pixel);
  ImTextureID id = static_cast<ImTextureID>(tex);
  solid_texture_cache_[key] = id;
  return id;
}

gpu_dynamic_texture sdl3_gl_renderer::create_dynamic_texture(int width, int height) {
  GLuint tex = create_rgba8_texture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), nullptr);
  dynamic_texture_dims_[tex] = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
  return reinterpret_cast<gpu_dynamic_texture>(static_cast<uintptr_t>(tex));
}

void sdl3_gl_renderer::update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) {
  auto gl_tex = static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex));
  auto it = dynamic_texture_dims_.find(gl_tex);
  if (!gl_tex || it == dynamic_texture_dims_.end())
    return;
  upload_pixels_to_texture(gl_tex, it->second.first, it->second.second, rgba_pixels);
}

void sdl3_gl_renderer::update_dynamic_texture_rows(
    gpu_dynamic_texture tex, const uint8_t* rgba_pixels, int first_row, int rows) {
  auto gl_tex = static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex));
  auto it = dynamic_texture_dims_.find(gl_tex);
  if (!gl_tex || it == dynamic_texture_dims_.end())
    return;
  const auto [width, height] = it->second;
  if (first_row < 0 || rows <= 0 || static_cast<uint32_t>(first_row + rows) > height)
    return;
  forget_gl_state();
  glBindTexture(GL_TEXTURE_2D, gl_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first_row, static_cast<GLsizei>(width), rows, GL_RGBA, GL_UNSIGNED_BYTE,
      rgba_pixels + static_cast<size_t>(first_row) * width * 4u);
  glBindTexture(GL_TEXTURE_2D, 0);
}

ImTextureID sdl3_gl_renderer::dynamic_texture_handle(gpu_dynamic_texture tex) {
  // Pointer/id-stable from the moment it's created -- see gpu_dynamic_texture's
  // doc comment (mirrors sdl3_gpu_renderer's identical contract).
  return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex));
}

void sdl3_gl_renderer::destroy_dynamic_texture(gpu_dynamic_texture tex) {
  forget_gl_state();
  auto gl_tex = static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex));
  if (!gl_tex)
    return;
  dynamic_texture_dims_.erase(gl_tex);
  perf::memory_monitor::instance().forget(tex);
  glDeleteTextures(1, &gl_tex);
}

// ── automation ───────────────────────────────────────────────────────────────

#ifdef WISH_AUTOMATION_ENABLED

void sdl3_gl_renderer::render_node(const bdg::wish::ui_element& node, const bdg::wish::context& s) {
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
  // just resolved for this node -- see that function's own comments.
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

void sdl3_gl_renderer::service_automation_queries(const bdg::wish::context& s) {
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

std::future<std::string> sdl3_gl_renderer::query_tree(uint32_t request_id, const std::string& root) {
  pending_tree_query q{request_id, root, {}};
  auto fut = q.reply.get_future();
  pending_tree_queries_.wlock()->push_back(std::move(q));
  return fut;
}

std::future<std::vector<uint8_t>> sdl3_gl_renderer::capture_screenshot() {
  return capture_png();
}

void sdl3_gl_renderer::inject_mouse_move(float x, float y) {
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_MOTION;
  event.motion.windowID = window_ ? SDL_GetWindowID(window_) : 0;
  event.motion.x = x;
  event.motion.y = y;
  SDL_PushEvent(&event);
}

void sdl3_gl_renderer::inject_mouse_button(int button, bool down) {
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

void sdl3_gl_renderer::inject_key(int keycode, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.windowID = window_ ? SDL_GetWindowID(window_) : 0;
  event.key.key = static_cast<SDL_Keycode>(keycode);
  event.key.down = down;
  SDL_PushEvent(&event);
}

void sdl3_gl_renderer::inject_text(const std::string& utf8) {
  pending_text_inputs_.wlock()->push_back(utf8);
}

#endif // WISH_AUTOMATION_ENABLED

// ── Video settings (spec/44_game_ui section 8.2) ────────────────────────────

void sdl3_gl_renderer::apply_video_request(const video_request& request) {
  apply_window_video(window_, request);
#ifndef __EMSCRIPTEN__ // the browser's main loop is display-paced (setup())
  if (request.vsync && window_ && *request.vsync != vsync_) {
    vsync_ = *request.vsync;
    SDL_GL_SetSwapInterval(vsync_ ? 1 : 0);
  }
#endif
}

void sdl3_gl_renderer::show_cursor(const cursor_image& cursor) {
  cursor_.request(cursor);
}

std::vector<display_mode> sdl3_gl_renderer::display_modes() const {
  return window_display_modes(window_);
}

std::optional<std::array<int, 4>> sdl3_gl_renderer::window_safe_area() const {
  return bdg::genie::window_safe_area(window_);
}

} // namespace bdg::genie

#endif // GENIE_SDL3_GL_ENABLED
