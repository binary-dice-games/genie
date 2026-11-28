// MIT License © 2026 Binary Dice Games
/// @file sdl3_gl_renderer.cpp
/// @brief Implements sdl3_gl_renderer (spec/07_rendering/DESIGN.md's
/// "`sdl3_gl_renderer`" section).
#include "src/render/sdl3_gl_renderer.hpp"

#ifdef GENIE_SDL3_GL_ENABLED

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/png_encode.hpp"

#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <stb_image.h>

#include <cstring>
#include <stdexcept>

namespace bdg::genie {

namespace {

// FNV-1a over raw bytes -- used to key both the target-group cache (by pass
// shape) and the pipeline cache (by shader source + vertex layout),
// mirroring sdl3_gpu_renderer's identical content-hash cache contract.
uint64_t fnv1a(const void* data, size_t size, uint64_t seed = 1469598103934665603ull) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  uint64_t hash = seed;
  for (size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

uint64_t pass_shape_key(const gpu_pass_desc& desc) {
  uint64_t hash = fnv1a(&desc.width, sizeof(desc.width));
  hash = fnv1a(&desc.height, sizeof(desc.height), hash);
  hash = fnv1a(&desc.color_count, sizeof(desc.color_count), hash);
  bool ds = desc.depth_stencil;
  hash = fnv1a(&ds, sizeof(ds), hash);
  return hash;
}

uint64_t pipeline_desc_key(const gpu_pipeline_desc& desc) {
  uint64_t hash = fnv1a(desc.vertex_shader.glsl_desktop_source.data(), desc.vertex_shader.glsl_desktop_source.size());
  hash = fnv1a(
      desc.fragment_shader.glsl_desktop_source.data(), desc.fragment_shader.glsl_desktop_source.size(), hash);
  hash = fnv1a(&desc.vertex_stride, sizeof(desc.vertex_stride), hash);
  hash = fnv1a(&desc.color_target_count, sizeof(desc.color_target_count), hash);
  hash = fnv1a(&desc.depth_test, sizeof(desc.depth_test), hash);
  hash = fnv1a(&desc.depth_write, sizeof(desc.depth_write), hash);
  hash = fnv1a(&desc.blend_enabled, sizeof(desc.blend_enabled), hash);
  return hash;
}

void to_gl_attr(gpu_vertex_attr::format fmt, GLint& component_count) {
  switch (fmt) {
    case gpu_vertex_attr::format::float2:
      component_count = 2;
      return;
    case gpu_vertex_attr::format::float3:
      component_count = 3;
      return;
    case gpu_vertex_attr::format::float4:
      component_count = 4;
      return;
  }
  component_count = 4;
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
  GENIE_GL_LOAD(ClearDepthf, "glClearDepthf");
#undef GENIE_GL_LOAD
}

void sdl3_gl_renderer::setup() {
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
    throw std::runtime_error(std::string("sdl3_gl_renderer: SDL_CreateWindow failed: ") + SDL_GetError());

  gl_context_ = SDL_GL_CreateContext(window_);
  if (!gl_context_)
    throw std::runtime_error(std::string("sdl3_gl_renderer: SDL_GL_CreateContext failed: ") + SDL_GetError());

  if (!SDL_GL_MakeCurrent(window_, gl_context_))
    throw std::runtime_error(std::string("sdl3_gl_renderer: SDL_GL_MakeCurrent failed: ") + SDL_GetError());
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
  ImFontConfig font_cfg;
  font_cfg.SizePixels = font_size_;
  io.Fonts->AddFontDefault(&font_cfg);

  ImGui_ImplSDL3_InitForOpenGL(window_, gl_context_);
#ifdef GENIE_GL_ES
  ImGui_ImplOpenGL3_Init("#version 300 es");
#else
  ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
}

void sdl3_gl_renderer::teardown() {
  for (auto& [key, group] : target_groups_)
    destroy_target_group(group);
  target_groups_.clear();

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

  if (uniform_buffer_)
    gl_.DeleteBuffers(1, &uniform_buffer_);
  uniform_buffer_ = 0;

  for (auto& [key, id] : texture_cache_) {
    auto tex = static_cast<GLuint>(id);
    if (tex)
      glDeleteTextures(1, &tex);
  }
  texture_cache_.clear();
  for (auto& [key, id] : solid_texture_cache_) {
    auto tex = static_cast<GLuint>(id);
    if (tex)
      glDeleteTextures(1, &tex);
  }
  solid_texture_cache_.clear();

  if (ImGui::GetCurrentContext()) {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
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
    if (event.type == SDL_EVENT_QUIT)
      quit_.store(true, std::memory_order_release);
    else
      activity = true;
  }
  return activity || quit_.load(std::memory_order_acquire);
}

void sdl3_gl_renderer::begin_frame() {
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
}

void sdl3_gl_renderer::end_frame() {
  count_presented_frame();
  ImGui::Render();
  ImDrawData* draw_data = ImGui::GetDrawData();

  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
  int draw_w = 0, draw_h = 0;
  SDL_GetWindowSizeInPixels(window_, &draw_w, &draw_h);
  glViewport(0, 0, draw_w, draw_h);
  glClearColor(30.0f / 255.0f, 30.0f / 255.0f, 30.0f / 255.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  ImGui_ImplOpenGL3_RenderDrawData(draw_data);

#ifdef WISH_AUTOMATION_ENABLED
  // Service any pending screenshot requests here -- after draw data has been
  // submitted to the default framebuffer but before SDL_GL_SwapWindow(), the
  // last point at which glReadPixels() still sees this frame's pixels.
  {
    std::deque<std::promise<std::vector<uint8_t>>> pending;
    {
      auto lock = pending_screenshots_.wlock();
      pending = std::move(*lock);
      lock->clear();
    }
    if (!pending.empty()) {
      auto png = capture_frame_png(draw_w, draw_h);
      for (auto& p : pending)
        p.set_value(png);
    }
  }
#endif

  SDL_GL_SwapWindow(window_);
}

GLuint sdl3_gl_renderer::create_rgba8_texture(uint32_t width, uint32_t height, const void* pixels) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA,
      GL_UNSIGNED_BYTE, pixels);
  glBindTexture(GL_TEXTURE_2D, 0);
  return tex;
}

void sdl3_gl_renderer::upload_pixels_to_texture(GLuint tex, uint32_t width, uint32_t height, const void* pixels) {
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexSubImage2D(
      GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE,
      pixels);
  glBindTexture(GL_TEXTURE_2D, 0);
}

ImTextureID sdl3_gl_renderer::get_or_load_texture(const std::string& src, const std::filesystem::path&,
    const std::unordered_map<std::string, uint32_t>*) {
  auto it = texture_cache_.find(src);
  if (it != texture_cache_.end())
    return it->second;

  int w = 0, h = 0, channels = 0;
  unsigned char* pixels = stbi_load(src.c_str(), &w, &h, &channels, 4);
  if (!pixels)
    return texture_cache_[src] = ImTextureID{};

  GLuint tex = create_rgba8_texture(static_cast<uint32_t>(w), static_cast<uint32_t>(h), pixels);
  stbi_image_free(pixels);

  ImTextureID id = static_cast<ImTextureID>(tex);
  texture_cache_[src] = id;
  return id;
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
  uint64_t key = pass_shape_key(desc);
  auto it = target_groups_.find(key);
  if (it != target_groups_.end() && it->second.width == desc.width && it->second.height == desc.height)
    return it->second;

  target_group_state group;
  group.width = desc.width;
  group.height = desc.height;
  gl_.GenFramebuffers(1, &group.fbo);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, group.fbo);

  group.color_textures.resize(static_cast<size_t>(desc.color_count));
  std::vector<GLenum> draw_buffers(static_cast<size_t>(desc.color_count));
  for (int i = 0; i < desc.color_count; ++i) {
    GLuint tex = create_rgba8_texture(static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height), nullptr);
    group.color_textures[static_cast<size_t>(i)] = tex;
    GLenum attachment = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D, tex, 0);
    draw_buffers[static_cast<size_t>(i)] = attachment;
  }
  gl_.DrawBuffers(static_cast<GLsizei>(draw_buffers.size()), draw_buffers.data());

  if (desc.depth_stencil) {
    glGenTextures(1, &group.depth_texture);
    glBindTexture(GL_TEXTURE_2D, group.depth_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, static_cast<GLsizei>(desc.width),
        static_cast<GLsizei>(desc.height), 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, group.depth_texture, 0);
  }

  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);

  if (it != target_groups_.end())
    destroy_target_group(it->second);
  target_groups_[key] = std::move(group);
  return target_groups_[key];
}

void sdl3_gl_renderer::destroy_target_group(target_group_state& group) {
  for (auto tex : group.color_textures) {
    if (tex)
      glDeleteTextures(1, &tex);
  }
  if (group.depth_texture)
    glDeleteTextures(1, &group.depth_texture);
  if (group.fbo)
    gl_.DeleteFramebuffers(1, &group.fbo);
}

gpu_target_group sdl3_gl_renderer::begin_gpu_pass(const gpu_pass_desc& desc) {
  target_group_state& group = target_group_for(desc);
  gl_.BindFramebuffer(GL_FRAMEBUFFER, group.fbo);
  glViewport(0, 0, group.width, group.height);

  std::vector<GLenum> draw_buffers(group.color_textures.size());
  for (size_t i = 0; i < draw_buffers.size(); ++i)
    draw_buffers[i] = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
  gl_.DrawBuffers(static_cast<GLsizei>(draw_buffers.size()), draw_buffers.data());

  if (desc.depth_source) {
    // Reuse a foreign group's already-written depth attachment (the
    // geometry pass's, for the particle pass's occlusion test) instead of
    // this pass's own -- absent here since depth_stencil is false for a
    // pass that borrows its depth this way.
    auto* source_group = reinterpret_cast<target_group_state*>(desc.depth_source);
    if (source_group->depth_texture)
      gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, source_group->depth_texture, 0);
  } else if (group.depth_texture) {
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, group.depth_texture, 0);
  }

  GLbitfield clear_mask = desc.load_existing_color ? 0 : GL_COLOR_BUFFER_BIT;
  if (!desc.depth_source && group.depth_texture) {
    // glClear(GL_DEPTH_BUFFER_BIT) is a silent no-op whenever GL_DEPTH_WRITEMASK
    // is currently false -- and draw_gpu() leaves it false as global GL state
    // after any depth_write=false pipeline draws (the lighting/particle
    // passes both set one). Without this, the *next* frame's geometry pass
    // clear here would be swallowed, leaving the depth buffer holding the
    // previous frame's already-written values: new geometry then depth-tests
    // (GL_LESS) against stale-but-often-identical depth, failing outright for
    // an unchanged scene (nothing redrawn -> black) or against spatially
    // stale values once the camera moves (partially-failing tests -> the
    // "corrupted meshes" artifact). glDepthMask only needs to be true for the
    // clear itself; draw_gpu() sets the correct mask again before every draw.
    glDepthMask(GL_TRUE);
#ifdef GENIE_GL_ES
    gl_.ClearDepthf(1.0f); // GLES has no double-precision glClearDepth
#else
    glClearDepth(1.0);
#endif
    clear_mask |= GL_DEPTH_BUFFER_BIT;
  }
  if (clear_mask != 0) {
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(clear_mask);
  }

  current_group_ = &group;
  return reinterpret_cast<gpu_target_group>(&group);
}

void sdl3_gl_renderer::end_gpu_pass() {
  // Detach a borrowed depth attachment so the source group's own FBO stays
  // the sole owner of that texture object between passes -- gpu_pass_desc::
  // depth_source's contract only asks for a read/depth-test-against, not a
  // multi-FBO shared attachment left dangling after this pass ends.
  if (current_group_) {
    gl_.BindFramebuffer(GL_FRAMEBUFFER, current_group_->fbo);
    gl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, current_group_->depth_texture, 0);
  }
  gl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
  current_group_ = nullptr;
}

gpu_pipeline_id sdl3_gl_renderer::create_gpu_pipeline(const gpu_pipeline_desc& desc) {
  uint64_t key = pipeline_desc_key(desc);
  auto it = pipeline_cache_.find(key);
  if (it != pipeline_cache_.end())
    return reinterpret_cast<gpu_pipeline_id>(&it->second);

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
  compiled.program = program;
  compiled.vertex_stride = desc.vertex_stride;
  compiled.depth_test = desc.depth_test;
  compiled.depth_write = desc.depth_write;
  compiled.blend_enabled = desc.blend_enabled;

  gl_.GenVertexArrays(1, &compiled.vao);
  gl_.GenBuffers(1, &compiled.vbo);
  gl_.GenBuffers(1, &compiled.ebo);
  gl_.BindVertexArray(compiled.vao);
  gl_.BindBuffer(GL_ARRAY_BUFFER, compiled.vbo);
  gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, compiled.ebo);
  for (size_t i = 0; i < desc.vertex_layout.size(); ++i) {
    GLint components = 4;
    to_gl_attr(desc.vertex_layout[i].fmt, components);
    gl_.EnableVertexAttribArray(static_cast<GLuint>(i));
    gl_.VertexAttribPointer(static_cast<GLuint>(i), components, GL_FLOAT, GL_FALSE,
        static_cast<GLsizei>(desc.vertex_stride), reinterpret_cast<const void*>(uintptr_t{desc.vertex_layout[i].offset}));
  }
  gl_.BindVertexArray(0);

  // Sampler uniform locations, in declared texture order (albedo/normal/
  // depth for geometry+lighting, albedo only for particle, then any
  // material-shader-declared textures beyond the fixed three) -- queried
  // generically by a fixed candidate-name list rather than requiring the
  // shader to name them a specific way, since a material's own custom
  // fragment shader isn't compiled on this backend (see
  // material_geometry_pipeline_desc()'s doc comment: no glsl_desktop_source
  // override exists for per-material shaders yet, so this backend always
  // falls back to the built-in geometry fragment shader).
  static const char* const kSamplerNames[] = {"uAlbedo", "uNormal", "uDepth"};
  for (const char* name : kSamplerNames) {
    GLint loc = gl_.GetUniformLocation(program, name);
    if (loc >= 0)
      compiled.sampler_locations.push_back(loc);
  }

  compiled.uniform_block_index = gl_.GetUniformBlockIndex(program, "LightingUniforms");
  if (compiled.uniform_block_index != GL_INVALID_INDEX)
    gl_.UniformBlockBinding(program, compiled.uniform_block_index, /*binding=*/0);

  auto [inserted_it, ok] = pipeline_cache_.emplace(key, compiled);
  return reinterpret_cast<gpu_pipeline_id>(&inserted_it->second);
}

void sdl3_gl_renderer::draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count,
    const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data,
    size_t uniform_bytes) {
  if (!current_group_ || !pipeline)
    return;

  auto* compiled = reinterpret_cast<compiled_pipeline*>(pipeline);
  gl_.UseProgram(compiled->program);
  gl_.BindVertexArray(compiled->vao);

  uint32_t vbytes = compiled->vertex_stride * static_cast<uint32_t>(vertex_count);
  uint32_t ibytes = static_cast<uint32_t>(index_count) * sizeof(uint16_t);
  gl_.BindBuffer(GL_ARRAY_BUFFER, compiled->vbo);
  gl_.BufferData(GL_ARRAY_BUFFER, vbytes, vertex_data, GL_STREAM_DRAW);
  gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, compiled->ebo);
  gl_.BufferData(GL_ELEMENT_ARRAY_BUFFER, ibytes, indices, GL_STREAM_DRAW);

  for (size_t i = 0; i < textures.size() && i < compiled->sampler_locations.size(); ++i) {
    gl_.ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(textures[i]));
    // Per-texture filtering (set_texture_filter(), pixel-art atlases):
    // stored on the texture object itself, so it holds for every later
    // sample of this texture until changed again.
    const GLint filter = filter_of(textures[i]) == texture_filter::Nearest ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl_.Uniform1i(compiled->sampler_locations[i], static_cast<GLint>(i));
  }

  if (uniform_data && uniform_bytes > 0 && compiled->uniform_block_index != GL_INVALID_INDEX) {
    if (!uniform_buffer_)
      gl_.GenBuffers(1, &uniform_buffer_);
    // Orphan-and-respecify every call (like the vertex/index buffers above)
    // rather than tracking a grown capacity separately -- GL_DYNAMIC_DRAW
    // reallocates as needed, and this uniform block is small/fixed-size
    // per pipeline in practice (gpu_lighting_uniforms).
    gl_.BindBuffer(GL_UNIFORM_BUFFER, uniform_buffer_);
    gl_.BufferData(GL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(uniform_bytes), uniform_data, GL_DYNAMIC_DRAW);
    gl_.BindBufferBase(GL_UNIFORM_BUFFER, 0, uniform_buffer_);
  }

  if (compiled->depth_test) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
  } else {
    glDisable(GL_DEPTH_TEST);
  }
  glDepthMask(compiled->depth_write ? GL_TRUE : GL_FALSE);

  if (compiled->blend_enabled) {
    glEnable(GL_BLEND);
    gl_.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glDisable(GL_BLEND);
  }

  glDrawElements(GL_TRIANGLES, index_count, GL_UNSIGNED_SHORT, nullptr);

  gl_.BindVertexArray(0);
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

ImTextureID sdl3_gl_renderer::dynamic_texture_handle(gpu_dynamic_texture tex) {
  // Pointer/id-stable from the moment it's created -- see gpu_dynamic_texture's
  // doc comment (mirrors sdl3_gpu_renderer's identical contract).
  return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex));
}

void sdl3_gl_renderer::destroy_dynamic_texture(gpu_dynamic_texture tex) {
  auto gl_tex = static_cast<GLuint>(reinterpret_cast<uintptr_t>(tex));
  if (!gl_tex)
    return;
  dynamic_texture_dims_.erase(gl_tex);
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
  if (!node.get_as<bool>(bison::key_t{"visible"}, true))
    return;

  auto id = node.get_as<bison::key_t>(bison::key_t{"__wish_id"}, bison::key_t{});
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
  std::promise<std::vector<uint8_t>> promise;
  auto fut = promise.get_future();
  pending_screenshots_.wlock()->push_back(std::move(promise));
  return fut;
}

std::vector<uint8_t> sdl3_gl_renderer::capture_frame_png(int width, int height) {
  if (width <= 0 || height <= 0)
    return {};

  std::vector<uint8_t> bottom_up(static_cast<size_t>(width) * height * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());

  // glReadPixels' origin is bottom-left; PNG rows are top-down -- flip.
  std::vector<uint8_t> top_down(bottom_up.size());
  size_t row_bytes = static_cast<size_t>(width) * 4;
  for (int row = 0; row < height; ++row)
    std::memcpy(
        top_down.data() + row * row_bytes, bottom_up.data() + (height - 1 - row) * row_bytes, row_bytes);

  return encode_png_rgba(
      top_down.data(), width, height, static_cast<int>(row_bytes));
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

} // namespace bdg::genie

#endif // GENIE_SDL3_GL_ENABLED
