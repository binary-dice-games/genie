// MIT License © 2026 Binary Dice Games
/**
 * @file imgui_gles_backend.cpp
 * @brief Dear ImGui's OpenGL backend for the GLES / WebGL2 profile, without
 *        its questions to the context.
 *
 * The backend asks for some twenty pieces of GL state around every frame, to
 * put them back afterwards. In a browser each answer waits for the GPU process
 * to catch up: 2 to 4 ms per frame on a desktop CPU. genie owns the context
 * and sets what it needs before every use (`sdl3_gl_renderer`), so the answers
 * here are the state it leaves between its passes.
 */
#include <imgui_impl_opengl3.h> // picks the GLES version

#if defined(IMGUI_IMPL_OPENGL_ES2)
#define GL_GLEXT_PROTOTYPES // the vertex array extension
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#else
#include <GLES3/gl3.h>
#endif

namespace {

/// `glGetIntegerv()` for state the backend saves; anything else, like the
/// limits it reads once, comes from the context.
void known_integer(GLenum name, GLint* out) {
  switch (name) {
    case GL_ACTIVE_TEXTURE:
      *out = GL_TEXTURE0;
      return;
    case GL_BLEND_SRC_RGB:
    case GL_BLEND_SRC_ALPHA:
      *out = GL_ONE;
      return;
    case GL_BLEND_DST_RGB:
    case GL_BLEND_DST_ALPHA:
      *out = GL_ZERO;
      return;
    case GL_BLEND_EQUATION_RGB:
    case GL_BLEND_EQUATION_ALPHA:
      *out = GL_FUNC_ADD;
      return;
    case GL_UNPACK_ALIGNMENT:
      *out = 4;
      return;
    // Every pass sets its own viewport and scissor.
    case GL_VIEWPORT:
    case GL_SCISSOR_BOX:
      out[0] = out[1] = out[2] = out[3] = 0;
      return;
    // Nothing stays bound.
    case GL_CURRENT_PROGRAM:
    case GL_TEXTURE_BINDING_2D:
    case GL_ARRAY_BUFFER_BINDING:
    case GL_ELEMENT_ARRAY_BUFFER_BINDING:
#ifdef GL_VERTEX_ARRAY_BINDING
    case GL_VERTEX_ARRAY_BINDING:
    case GL_SAMPLER_BINDING:
    case GL_PIXEL_UNPACK_BUFFER_BINDING:
    case GL_UNPACK_ROW_LENGTH:
#else
    case GL_VERTEX_ARRAY_BINDING_OES:
#endif
      *out = 0;
      return;
    default:
      glGetIntegerv(name, out);
  }
}

/// `glIsEnabled()` of the same state: no pass leaves a test or blending on.
GLboolean known_enabled(GLenum) {
  return GL_FALSE;
}

} // namespace

#define glGetIntegerv known_integer
#define glIsEnabled known_enabled
#include <imgui_impl_opengl3.cpp>
