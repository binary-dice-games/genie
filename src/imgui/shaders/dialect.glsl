// The dialect macros every built-in shader body is written with (spec/66
// CLN-6). cmake/compose_shader.cmake puts the #version line and this file in
// front of a body: GLSL 4.50 for SPIR-V (glslc defines VULKAN) and GLSL 3.30
// core for sdl3_gl, which to_gles300() turns into GLSL ES 3.00. Bodies keep to
// the subset all three accept: explicit float literals, no int-to-float
// conversions.
#ifdef VULKAN
// Varyings are matched by location in SPIR-V, by name in GL.
#define VARYING(n) layout(location = n)
// SDL_GPU's binding convention: fragment samplers in set 2, uniforms in set 3.
#define SAMPLER(n) layout(set = 2, binding = n)
#define UNIFORM_BLOCK layout(set = 3, binding = 0, std140)
// SDL_GPU's clip space is Y-up over a top-left texture origin, GL's is not, so
// only here is y negated to put the screen's top in row v = 0
// (spec/07_rendering/DESIGN.md's "Clip-space orientation").
#define CLIP_Y(y) (-(y))
#else
#define VARYING(n)
#define SAMPLER(n)
#define UNIFORM_BLOCK layout(std140)
#define CLIP_Y(y) (y)
#endif
