// MIT License © 2026 Binary Dice Games
/**
 * @file render_backend_fixture.hpp
 * @brief A test fixture parameterised over genie's real renderers, for
 *        pixel tests of shaders baked by the real toolchains: sdl3_gl on
 *        llvmpipe, sdl3_gpu on lavapipe. Skips when glslc or the backend is
 *        unavailable.
 */
#pragma once

#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/postfx_toolchain.hpp"

#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif

#include <server/renderer.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

namespace bdg::genie::test {

enum class backend { gl, gpu };
inline constexpr backend kBackends[] = {backend::gl, backend::gpu};

inline std::string backend_name(const ::testing::TestParamInfo<backend>& info) {
  return info.param == backend::gl ? "sdl3_gl" : "sdl3_gpu";
}

/// @brief An object with a pose at the origin.
inline std::shared_ptr<object> make_object() {
  using namespace bdg::bison;
  auto obj = dynamic::instantiate<object>("genie"_key, "Object"_key);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key))});
  return obj;
}

class render_backend_test : public ::testing::TestWithParam<backend> {
 protected:
  void SetUp() override {
    register_engine_classes();
#ifdef _WIN32
    if (std::system("glslc --version >NUL 2>&1") != 0)
#else
    if (std::system("glslc --version >/dev/null 2>&1") != 0)
#endif
      GTEST_SKIP() << "glslc not on PATH";
#ifdef GENIE_SDL3_GL_ENABLED
    if (GetParam() == backend::gl)
      renderer_ = std::make_unique<sdl3_gl_renderer>("render test", 64, 64, 16);
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
    if (GetParam() == backend::gpu)
      renderer_ = std::make_unique<sdl3_gpu_renderer>("render test", 64, 64, 16);
#endif
    if (!renderer_)
      GTEST_SKIP() << "backend not compiled in";
    try {
      renderer_->setup();
    } catch (const std::exception& e) {
      renderer_.reset();
      GTEST_SKIP() << "backend unavailable: " << e.what();
    }
    gpu_ = dynamic_cast<deferred_capable_renderer*>(renderer_.get());
    host_.start();
    gs_ = host_.ctx;
  }

  void TearDown() override {
    host_.stop();
    if (renderer_)
      renderer_->teardown();
  }

  /// @brief Runs @p draw inside one frame and ImGui window.
  template <typename Fn>
  void in_frame(Fn&& draw) {
    renderer_->begin_frame();
    ImGui::SetNextWindowPos({0, 0}); // the display is only 64 x 64
    ImGui::SetNextWindowSize({600, 600});
    ImGui::Begin("render test");
    draw();
    ImGui::End();
    renderer_->end_frame();
  }

  /// @brief Bakes the post effect postfx/<name>.postfx with the real
  ///        toolchain; its sources go to `source_dir()`.
  /// @param declaration  `.meta` fields besides toolchain and sources.
  void bake_effect(const std::string& name, const std::string& declaration, const std::string& body) {
    const auto src = source_dir() / "postfx";
    const auto out = gs_->resource_dir / "postfx";
    std::filesystem::create_directories(src);
    std::filesystem::create_directories(out);
    std::ofstream(src / (name + ".post.glsl")) << body;
    std::ofstream(src / (name + ".meta")) << R"({"toolchain": "postfx", "sources": [{"role": "main", "path": ")"
                                          << name << R"(.post.glsl"}], )" << declaration << "}";
    std::string error;
    auto meta = toolchains::parse_asset_meta(src / (name + ".meta"), error);
    ASSERT_TRUE(meta) << error;
    std::vector<std::filesystem::path> outputs;
    ASSERT_TRUE(toolchains::postfx_toolchain{"glslc"}.process(
        {name, meta->raw, {{"main", src / (name + ".post.glsl")}}, out, false, src / (name + ".meta")}, outputs, error))
        << error;
  }

  /// @brief The session's asset sources, inside its sandbox.
  std::filesystem::path source_dir() {
    const auto dir = gs_->resource_dir / "sources";
    gs_->asset_manager->set_source_dir(dir);
    return dir;
  }

  /// @brief Requests asset @p path and waits until it settles.
  bool wait_loaded(const std::string& path, bison::key_t klass) {
    auto a = gs_->asset_manager->load(path, klass);
    for (int i = 0; i < 1000 && a && a->state() == bison::key_t{"loading"}; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return a && a->state() == bison::key_t{"loaded"};
  }

  session_host host_{std::make_unique<wish::null_renderer>()};
  context* gs_ = nullptr;
  std::unique_ptr<wish::imgui_renderer> renderer_;
  deferred_capable_renderer* gpu_ = nullptr;
};

} // namespace bdg::genie::test
