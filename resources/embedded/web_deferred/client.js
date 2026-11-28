// MIT License © 2026 Binary Dice Games
//
// genie web_deferred_renderer browser client (spec/07_rendering/DESIGN.md's
// "`web_deferred_renderer`" section).
//
// A fork of wish's resources/embedded/web/client.js, decoding the same
// bdg::wish::draw_protocol wire format for ordinary widgets, PLUS
// bdg::genie::web_gbuffer_protocol (src/render/web_gbuffer_protocol.hpp) for
// deferred Viewport G-buffer geometry/lighting passes -- see that header's
// doc comment for the wire format both this file and
// web_deferred_renderer.cpp must agree on.
//
// Deliberately dropped relative to wish's client.js (see
// web_deferred_renderer.hpp's doc comment on scope cuts): OS clipboard
// bridging (CLIPBOARD_TEXT/CLIPBOARD_WRITE) and the persistent browser
// resource cache (TEX_CHECK/CACHE_RESPONSE) -- web_deferred_renderer.cpp
// never sends those message types, so decoding them here would be dead code.
//
// The three fragment/vertex shader pairs below (geometryProgram,
// lightingProgram, particleProgram) MUST stay byte-identical in behavior to
// src/render/web_gbuffer_shaders.hpp's kGeometryVertSrc/kGeometryFragSrc/
// kLightingVertSrc/kLightingFragSrc/kParticleVertSrc/kParticleFragSrc -- see
// that header's doc comment on why there is no automated cross-check.

(function () {
  "use strict";

  // ── wire format constants (must match draw_protocol.hpp / web_gbuffer_protocol.hpp) ──

  const MSG = {
    FRAME: 0x01,
    TEX_CREATE: 0x02,
    TEX_UPDATE: 0x03,
    TEX_DESTROY: 0x04,
    INPUT: 0x10,
    RESIZE: 0x11,
    // Only meaningful when the server was built with -DWISH_ENABLE_AUTOMATION=ON.
    QUERY_TREE: 0x20,
    TREE_SNAPSHOT: 0x21,
    LOG_EVENT: 0x22,
    // genie's own G-buffer pass extension (web_gbuffer_protocol.hpp).
    GEOMETRY_DRAW: 0x30,
    LIGHTING_DRAW: 0x31,
    PARTICLE_DRAW: 0x32,
  };

  const INPUT_KIND = {
    MOUSE_MOVE: 0,
    MOUSE_BUTTON: 1,
    MOUSE_WHEEL: 2,
    KEY: 3,
    CHAR: 4,
    TOUCH_DOWN: 5,
    TOUCH_MOVE: 6,
    TOUCH_UP: 7,
    TOUCH_CANCEL: 8,
    MOTION: 9,
  };

  const TEX_FORMAT = {
    RGBA32: 0,
    ALPHA8: 1,
  };

  // High bit tags a texture id as "G-buffer group color attachment" (see
  // web_deferred_renderer.cpp's gpu_target_texture()) rather than an
  // ordinary uploaded texture id (always small, from next_texture_id_).
  const GBUFFER_TEXTURE_ID_FLAG = 0x80000000;
  // Bit 30 on a GEOMETRY_DRAW/PARTICLE_DRAW texture id requests point
  // sampling (web_gbuffer_protocol.hpp's kNearestTextureIdFlag).
  const NEAREST_TEXTURE_ID_FLAG = 0x40000000;

  // ImGuiKey enum values (see imgui.h) for the subset of keys this client
  // maps from DOM KeyboardEvent.code. Named keys start at 512
  // (ImGuiKey_NamedKey_BEGIN); gamepad/rare keys are not mapped.
  const IMGUI_KEY = (() => {
    const names = [
      "Tab", "LeftArrow", "RightArrow", "UpArrow", "DownArrow", "PageUp", "PageDown",
      "Home", "End", "Insert", "Delete", "Backspace", "Space", "Enter", "Escape",
      "LeftCtrl", "LeftShift", "LeftAlt", "LeftSuper",
      "RightCtrl", "RightShift", "RightAlt", "RightSuper", "Menu",
      "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
      "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
      "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
      "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
      "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24",
      "Apostrophe", "Comma", "Minus", "Period", "Slash", "Semicolon", "Equal",
      "LeftBracket", "Backslash", "RightBracket", "GraveAccent",
    ];
    const table = {};
    names.forEach((name, i) => (table[name] = 512 + i));
    return table;
  })();

  const DOM_CODE_TO_KEY_NAME = (() => {
    const map = {
      ArrowLeft: "LeftArrow", ArrowRight: "RightArrow", ArrowUp: "UpArrow", ArrowDown: "DownArrow",
      ControlLeft: "LeftCtrl", ControlRight: "RightCtrl",
      ShiftLeft: "LeftShift", ShiftRight: "RightShift",
      AltLeft: "LeftAlt", AltRight: "RightAlt",
      MetaLeft: "LeftSuper", MetaRight: "RightSuper",
      Quote: "Apostrophe", BracketLeft: "LeftBracket", BracketRight: "RightBracket",
      Backquote: "GraveAccent",
    };
    for (let d = 0; d <= 9; ++d) map["Digit" + d] = String(d);
    for (const c of "ABCDEFGHIJKLMNOPQRSTUVWXYZ") map["Key" + c] = c;
    for (let f = 1; f <= 24; ++f) map["F" + f] = "F" + f;
    ["Tab", "Home", "End", "PageUp", "PageDown", "Insert", "Delete", "Backspace",
      "Space", "Enter", "Escape", "Menu"].forEach((n) => (map[n] = n));
    return map;
  })();

  function domCodeToImGuiKey(code) {
    const name = DOM_CODE_TO_KEY_NAME[code];
    return name !== undefined ? IMGUI_KEY[name] : undefined;
  }

  // ── byte-buffer writer (input/resize/query_tree messages back to the server) ──

  function encodeEnvelope(type, payloadBytes) {
    const out = new Uint8Array(8 + payloadBytes.length);
    const view = new DataView(out.buffer);
    view.setUint8(0, type);
    view.setUint32(4, payloadBytes.length, true);
    out.set(payloadBytes, 8);
    return out;
  }

  function encodeMouseMove(x, y) {
    const buf = new ArrayBuffer(9);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.MOUSE_MOVE);
    v.setFloat32(1, x, true);
    v.setFloat32(5, y, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeMouseButton(button, down, x, y) {
    const buf = new ArrayBuffer(11);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.MOUSE_BUTTON);
    v.setUint8(1, button);
    v.setUint8(2, down ? 1 : 0);
    v.setFloat32(3, x, true);
    v.setFloat32(7, y, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeMouseWheel(dx, dy) {
    const buf = new ArrayBuffer(9);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.MOUSE_WHEEL);
    v.setFloat32(1, dx, true);
    v.setFloat32(5, dy, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeKey(keyCode, down) {
    const buf = new ArrayBuffer(6);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.KEY);
    v.setUint32(1, keyCode, true);
    v.setUint8(5, down ? 1 : 0);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeChar(codepoint) {
    const buf = new ArrayBuffer(5);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.CHAR);
    v.setUint32(1, codepoint, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  // @param x, y  Canvas-relative, normalized [0, 1] -- matches SDL3's own
  //              SDL_Finger convention server-side (see input_manager.hpp's
  //              web_touch_event doc comment), computed here from the
  //              canvas's own bounding rect so input_manager never needs
  //              pixel dimensions.
  function encodeTouch(kind, id, x, y) {
    const buf = new ArrayBuffer(13);
    const v = new DataView(buf);
    v.setUint8(0, kind);
    v.setUint32(1, id, true);
    v.setFloat32(5, x, true);
    v.setFloat32(9, y, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeMotion(ax, ay, az) {
    const buf = new ArrayBuffer(13);
    const v = new DataView(buf);
    v.setUint8(0, INPUT_KIND.MOTION);
    v.setFloat32(1, ax, true);
    v.setFloat32(5, ay, true);
    v.setFloat32(9, az, true);
    return encodeEnvelope(MSG.INPUT, new Uint8Array(buf));
  }

  function encodeResize(width, height, dpr) {
    const buf = new ArrayBuffer(12);
    const v = new DataView(buf);
    v.setFloat32(0, width, true);
    v.setFloat32(4, height, true);
    v.setFloat32(8, dpr, true);
    return encodeEnvelope(MSG.RESIZE, new Uint8Array(buf));
  }

  function encodeQueryTree(requestId, root) {
    const json = JSON.stringify({ request_id: requestId, root: root });
    return encodeEnvelope(MSG.QUERY_TREE, new TextEncoder().encode(json));
  }

  // ── WebGL2 renderer ────────────────────────────────────────────────────────

  const VERTEX_SHADER_SRC = `#version 300 es
    precision highp float;
    uniform mat4 uProjMtx;
    in vec2 aPos;
    in vec2 aUV;
    in vec4 aColor;
    out vec2 vUV;
    out vec4 vColor;
    void main() {
      vUV = aUV;
      vColor = aColor;
      gl_Position = uProjMtx * vec4(aPos, 0.0, 1.0);
    }`;

  const FRAGMENT_SHADER_SRC = `#version 300 es
    precision mediump float;
    uniform sampler2D uTexture;
    uniform bool uIsAlpha;
    in vec2 vUV;
    in vec4 vColor;
    out vec4 outColor;
    void main() {
      vec4 t = texture(uTexture, vUV);
      vec4 texColor = uIsAlpha ? vec4(t.r, t.r, t.r, t.r) : t;
      outColor = vColor * texColor;
    }`;

  // Mirrors web_gbuffer_shaders.hpp's kGeometryVertSrc/kGeometryFragSrc.
  // aPos is used as-is: WebGL2 shares desktop GL's clip-space/texture
  // conventions, so to_clip()'s NDC needs no flip (see
  // web_gbuffer_shaders.hpp's kGeometryVertSrc).
  const GEOMETRY_VERTEX_SHADER_SRC = `#version 300 es
    precision highp float;
    in vec2 aPos;
    in vec4 aUVDepth;
    in vec2 aDepthMap;
    out vec2 vUV;
    out float vBaseDepth;
    out float vEmissive;
    out float vDepthBias;
    out float vDepthScale;
    void main() {
      vUV = aUVDepth.xy;
      vBaseDepth = aUVDepth.z;
      vEmissive = aUVDepth.w;
      vDepthBias = aDepthMap.x;
      vDepthScale = aDepthMap.y;
      gl_Position = vec4(aPos, 0.0, 1.0);
    }`;

  const GEOMETRY_FRAGMENT_SHADER_SRC = `#version 300 es
    precision highp float;
    in vec2 vUV;
    in float vBaseDepth;
    in float vEmissive;
    in float vDepthBias;
    in float vDepthScale;
    uniform sampler2D uAlbedo;
    uniform sampler2D uNormal;
    uniform sampler2D uDepth;
    layout(location = 0) out vec4 outAlbedo;
    layout(location = 1) out vec4 outNormal;
    layout(location = 2) out vec4 outDepth;
    void main() {
      vec4 albedo = texture(uAlbedo, vUV);
      if (albedo.a < 0.001) discard;
      vec3 normal = texture(uNormal, vUV).xyz;
      float depthOffset = texture(uDepth, vUV).r;
      float finalDepth = vBaseDepth + depthOffset;
      outAlbedo = albedo;
      outNormal = vec4(normal, 1.0 - vEmissive);
      outDepth = vec4(finalDepth, finalDepth, finalDepth, 1.0);
      gl_FragDepth = vDepthBias + vDepthScale * clamp(finalDepth, 0.0, 1.0);
    }`;

  // Mirrors web_gbuffer_shaders.hpp's kLightingVertSrc/kLightingFragSrc.
  // aPos used as-is, for the same reason as GEOMETRY_VERTEX_SHADER_SRC above.
  const LIGHTING_VERTEX_SHADER_SRC = `#version 300 es
    precision highp float;
    in vec2 aPos;
    in vec2 aUV;
    out vec2 vUV;
    void main() {
      vUV = aUV;
      gl_Position = vec4(aPos, 0.0, 1.0);
    }`;

  const LIGHTING_FRAGMENT_SHADER_SRC = `#version 300 es
    precision highp float;
    #define MAX_LIGHTS 16
    #define LIGHT_TYPE_DIRECTIONAL 1
    #define LIGHT_TYPE_AMBIENT 2
    in vec2 vUV;
    out vec4 outColor;
    uniform sampler2D uAlbedo;
    uniform sampler2D uNormal;
    uniform sampler2D uDepth;
    uniform vec3 uCamera;
    uniform vec2 uViewportSize;
    uniform int uLightCount;
    uniform vec4 uLightPos[MAX_LIGHTS];
    uniform vec4 uLightDir[MAX_LIGHTS];
    uniform vec4 uLightColorIntensity[MAX_LIGHTS];
    uniform vec4 uLightRangeType[MAX_LIGHTS];
    void main() {
      vec4 albedo = texture(uAlbedo, vUV);
      vec4 normalSample = texture(uNormal, vUV);
      vec3 normal = normalize(normalSample.xyz * 2.0 - 1.0);
      float emissive = clamp(1.0 - normalSample.a, 0.0, 1.0);
      float depth = texture(uDepth, vUV).r;
      vec2 screenPx = vUV * uViewportSize;
      vec2 worldXY = uCamera.xy + (screenPx - uViewportSize * 0.5) / uCamera.z;
      vec3 fragPos = vec3(worldXY, depth);
      vec3 lit = vec3(0.0);
      for (int i = 0; i < MAX_LIGHTS; ++i) {
        if (i >= uLightCount) break;
        int lightType = int(uLightRangeType[i].y);
        if (lightType == LIGHT_TYPE_AMBIENT) {
          lit += uLightColorIntensity[i].rgb * uLightColorIntensity[i].a;
          continue;
        }
        vec3 lightDir;
        float attenuation = 1.0;
        if (lightType == LIGHT_TYPE_DIRECTIONAL) {
          lightDir = normalize(vec3(-uLightDir[i].xy, uLightDir[i].z));
        } else {
          vec3 toLight = uLightPos[i].xyz - fragPos;
          float dist = length(toLight);
          lightDir = dist > 0.0001 ? toLight / dist : vec3(0.0, 0.0, 1.0);
          float range = max(uLightRangeType[i].x, 0.0001);
          attenuation = clamp(1.0 - dist / range, 0.0, 1.0);
        }
        float ndotl = max(dot(normal, lightDir), 0.0);
        lit += uLightColorIntensity[i].rgb * uLightColorIntensity[i].a * ndotl * attenuation;
      }
      outColor = vec4(mix(albedo.rgb * lit, albedo.rgb, emissive), albedo.a);
    }`;

  // Mirrors web_gbuffer_shaders.hpp's kParticleVertSrc/kParticleFragSrc.
  // aPos used as-is, for the same reason as GEOMETRY_VERTEX_SHADER_SRC above.
  const PARTICLE_VERTEX_SHADER_SRC = `#version 300 es
    precision highp float;
    in vec2 aPos;
    in vec3 aUVDepth;
    in vec4 aColor;
    out vec2 vUV;
    out vec4 vColor;
    out float vDepth;
    void main() {
      vUV = aUVDepth.xy;
      vColor = aColor;
      vDepth = aUVDepth.z;
      gl_Position = vec4(aPos, 0.0, 1.0);
    }`;

  const PARTICLE_FRAGMENT_SHADER_SRC = `#version 300 es
    precision mediump float;
    in vec2 vUV;
    in vec4 vColor;
    in highp float vDepth;
    uniform sampler2D uAlbedo;
    out vec4 outColor;
    void main() {
      outColor = vColor * texture(uAlbedo, vUV);
      gl_FragDepth = vDepth;
    }`;

  function compileShader(gl, type, src) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, src);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      const log = gl.getShaderInfoLog(shader);
      gl.deleteShader(shader);
      throw new Error("shader compile failed: " + log);
    }
    return shader;
  }

  function createProgram(gl, vertSrc, fragSrc) {
    const vs = compileShader(gl, gl.VERTEX_SHADER, vertSrc);
    const fs = compileShader(gl, gl.FRAGMENT_SHADER, fragSrc);
    const program = gl.createProgram();
    gl.attachShader(program, vs);
    gl.attachShader(program, fs);
    gl.linkProgram(program);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
      const log = gl.getProgramInfoLog(program);
      gl.deleteProgram(program);
      throw new Error("program link failed: " + log);
    }
    return program;
  }

  class Renderer {
    constructor(canvas) {
      this.canvas = canvas;
      const gl = canvas.getContext("webgl2");
      if (!gl)
        throw new Error("WebGL2 is not available in this browser");
      this.gl = gl;

      this.program = createProgram(gl, VERTEX_SHADER_SRC, FRAGMENT_SHADER_SRC);
      this.locProjMtx = gl.getUniformLocation(this.program, "uProjMtx");
      this.locTexture = gl.getUniformLocation(this.program, "uTexture");
      this.locIsAlpha = gl.getUniformLocation(this.program, "uIsAlpha");
      this.locPos = gl.getAttribLocation(this.program, "aPos");
      this.locUV = gl.getAttribLocation(this.program, "aUV");
      this.locColor = gl.getAttribLocation(this.program, "aColor");

      this.vao = gl.createVertexArray();
      this.vbo = gl.createBuffer();
      this.ebo = gl.createBuffer();
      gl.bindVertexArray(this.vao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.vbo);
      const STRIDE = 20; // ImDrawVert: pos(f32,f32) uv(f32,f32) col(u32) = 20 bytes
      gl.enableVertexAttribArray(this.locPos);
      gl.vertexAttribPointer(this.locPos, 2, gl.FLOAT, false, STRIDE, 0);
      gl.enableVertexAttribArray(this.locUV);
      gl.vertexAttribPointer(this.locUV, 2, gl.FLOAT, false, STRIDE, 8);
      gl.enableVertexAttribArray(this.locColor);
      gl.vertexAttribPointer(this.locColor, 4, gl.UNSIGNED_BYTE, true, STRIDE, 16);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.ebo);
      gl.bindVertexArray(null);

      // textureId -> { tex: WebGLTexture, isAlpha: bool, width, height }
      this.textures = new Map();
      this.whiteTexture = this._createSolidTexture(255, 255, 255, 255);

      this.renderTargets = new Map();

      // ── deferred G-buffer pass state (spec/07_rendering/DESIGN.md) ────────
      this._initGeometryPipeline(gl);
      this._initLightingPipeline(gl);
      this._initParticlePipeline(gl);
      // groupId -> { fbo, colorTextures: WebGLTexture[], depthRenderbuffer,
      //              width, height, colorCount, clearedThisPass }
      this.gbufferGroups = new Map();
    }

    _initGeometryPipeline(gl) {
      this.geometryProgram = createProgram(gl, GEOMETRY_VERTEX_SHADER_SRC, GEOMETRY_FRAGMENT_SHADER_SRC);
      this.geomLocPos = gl.getAttribLocation(this.geometryProgram, "aPos");
      this.geomLocUVDepth = gl.getAttribLocation(this.geometryProgram, "aUVDepth");
      this.geomLocDepthMap = gl.getAttribLocation(this.geometryProgram, "aDepthMap");
      this.geomLocAlbedo = gl.getUniformLocation(this.geometryProgram, "uAlbedo");
      this.geomLocNormal = gl.getUniformLocation(this.geometryProgram, "uNormal");
      this.geomLocDepth = gl.getUniformLocation(this.geometryProgram, "uDepth");

      this.geomVao = gl.createVertexArray();
      this.geomVbo = gl.createBuffer();
      this.geomEbo = gl.createBuffer();
      gl.bindVertexArray(this.geomVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.geomVbo);
      // gbuffer_geometry_vertex: x,y,u,v,depth,emissive,depth_bias,depth_scale
      const STRIDE = 32; // 8 floats
      gl.enableVertexAttribArray(this.geomLocPos);
      gl.vertexAttribPointer(this.geomLocPos, 2, gl.FLOAT, false, STRIDE, 0);
      gl.enableVertexAttribArray(this.geomLocUVDepth);
      gl.vertexAttribPointer(this.geomLocUVDepth, 4, gl.FLOAT, false, STRIDE, 8);
      gl.enableVertexAttribArray(this.geomLocDepthMap);
      gl.vertexAttribPointer(this.geomLocDepthMap, 2, gl.FLOAT, false, STRIDE, 24);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.geomEbo);
      gl.bindVertexArray(null);
    }

    _initLightingPipeline(gl) {
      this.lightingProgram = createProgram(gl, LIGHTING_VERTEX_SHADER_SRC, LIGHTING_FRAGMENT_SHADER_SRC);
      this.litLocPos = gl.getAttribLocation(this.lightingProgram, "aPos");
      this.litLocUV = gl.getAttribLocation(this.lightingProgram, "aUV");
      this.litLocAlbedo = gl.getUniformLocation(this.lightingProgram, "uAlbedo");
      this.litLocNormal = gl.getUniformLocation(this.lightingProgram, "uNormal");
      this.litLocDepth = gl.getUniformLocation(this.lightingProgram, "uDepth");
      this.litLocCamera = gl.getUniformLocation(this.lightingProgram, "uCamera");
      this.litLocViewportSize = gl.getUniformLocation(this.lightingProgram, "uViewportSize");
      this.litLocLightCount = gl.getUniformLocation(this.lightingProgram, "uLightCount");
      this.litLocLightPos = gl.getUniformLocation(this.lightingProgram, "uLightPos");
      this.litLocLightDir = gl.getUniformLocation(this.lightingProgram, "uLightDir");
      this.litLocLightColorIntensity = gl.getUniformLocation(this.lightingProgram, "uLightColorIntensity");
      this.litLocLightRangeType = gl.getUniformLocation(this.lightingProgram, "uLightRangeType");

      this.litVao = gl.createVertexArray();
      this.litVbo = gl.createBuffer();
      this.litEbo = gl.createBuffer();
      gl.bindVertexArray(this.litVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.litVbo);
      const STRIDE = 16; // gbuffer_lighting_vertex: x,y,u,v (4 floats)
      gl.enableVertexAttribArray(this.litLocPos);
      gl.vertexAttribPointer(this.litLocPos, 2, gl.FLOAT, false, STRIDE, 0);
      gl.enableVertexAttribArray(this.litLocUV);
      gl.vertexAttribPointer(this.litLocUV, 2, gl.FLOAT, false, STRIDE, 8);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.litEbo);
      gl.bindVertexArray(null);
    }

    _initParticlePipeline(gl) {
      this.particleProgram = createProgram(gl, PARTICLE_VERTEX_SHADER_SRC, PARTICLE_FRAGMENT_SHADER_SRC);
      this.particleLocPos = gl.getAttribLocation(this.particleProgram, "aPos");
      this.particleLocUVDepth = gl.getAttribLocation(this.particleProgram, "aUVDepth");
      this.particleLocColor = gl.getAttribLocation(this.particleProgram, "aColor");
      this.particleLocAlbedo = gl.getUniformLocation(this.particleProgram, "uAlbedo");

      this.particleVao = gl.createVertexArray();
      this.particleVbo = gl.createBuffer();
      this.particleEbo = gl.createBuffer();
      gl.bindVertexArray(this.particleVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.particleVbo);
      const STRIDE = 36; // gbuffer_particle_vertex: x,y,u,v,depth,r,g,b,a (9 floats)
      gl.enableVertexAttribArray(this.particleLocPos);
      gl.vertexAttribPointer(this.particleLocPos, 2, gl.FLOAT, false, STRIDE, 0);
      gl.enableVertexAttribArray(this.particleLocUVDepth);
      gl.vertexAttribPointer(this.particleLocUVDepth, 3, gl.FLOAT, false, STRIDE, 8);
      gl.enableVertexAttribArray(this.particleLocColor);
      gl.vertexAttribPointer(this.particleLocColor, 4, gl.FLOAT, false, STRIDE, 20);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.particleEbo);
      gl.bindVertexArray(null);
    }

    _createSolidTexture(r, g, b, a) {
      const gl = this.gl;
      const tex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([r, g, b, a]));
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      return { tex, isAlpha: false, width: 1, height: 1 };
    }

    uploadTexture(textureId, format, width, height, rects) {
      const gl = this.gl;
      const isAlpha = format === TEX_FORMAT.ALPHA8;
      let entry = this.textures.get(textureId);
      const wholeTextureRect = rects.length === 1 && rects[0].x === 0 && rects[0].y === 0 &&
          rects[0].w === width && rects[0].h === height;

      if (!entry || entry.width !== width || entry.height !== height || wholeTextureRect) {
        const tex = entry ? entry.tex : gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, tex);
        const internalFormat = isAlpha ? gl.R8 : gl.RGBA8;
        const glFormat = isAlpha ? gl.RED : gl.RGBA;
        gl.texImage2D(gl.TEXTURE_2D, 0, internalFormat, width, height, 0, glFormat, gl.UNSIGNED_BYTE, null);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        entry = { tex, isAlpha, width, height };
        this.textures.set(textureId, entry);
      } else {
        gl.bindTexture(gl.TEXTURE_2D, entry.tex);
      }

      const glFormat = isAlpha ? gl.RED : gl.RGBA;
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      for (const rect of rects)
        gl.texSubImage2D(gl.TEXTURE_2D, 0, rect.x, rect.y, rect.w, rect.h, glFormat, gl.UNSIGNED_BYTE, rect.pixels);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
    }

    destroyTexture(textureId) {
      const entry = this.textures.get(textureId);
      if (entry) {
        this.gl.deleteTexture(entry.tex);
        this.textures.delete(textureId);
      }
      const rt = this.renderTargets.get(textureId);
      if (rt) {
        this.gl.deleteFramebuffer(rt.fbo);
        this.renderTargets.delete(textureId);
      }
    }

    _drawCmdLists(frame, fbWidth, fbHeight, flipY) {
      const gl = this.gl;

      gl.viewport(0, 0, fbWidth, fbHeight);
      gl.enable(gl.BLEND);
      gl.blendEquation(gl.FUNC_ADD);
      gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.disable(gl.DEPTH_TEST);
      gl.disable(gl.CULL_FACE);
      gl.enable(gl.SCISSOR_TEST);

      gl.useProgram(this.program);
      const L = frame.displayPos.x, R = frame.displayPos.x + frame.displaySize.x;
      const top = frame.displayPos.y, bottom = frame.displayPos.y + frame.displaySize.y;
      const T = flipY ? bottom : top, B = flipY ? top : bottom;
      const proj = new Float32Array([
        2 / (R - L), 0, 0, 0,
        0, 2 / (T - B), 0, 0,
        0, 0, -1, 0,
        (R + L) / (L - R), (T + B) / (B - T), 0, 1,
      ]);
      gl.uniformMatrix4fv(this.locProjMtx, false, proj);
      gl.uniform1i(this.locTexture, 0);
      gl.activeTexture(gl.TEXTURE0);

      gl.bindVertexArray(this.vao);
      for (const list of frame.cmdLists) {
        gl.bindBuffer(gl.ARRAY_BUFFER, this.vbo);
        gl.bufferData(gl.ARRAY_BUFFER, list.vtx, gl.DYNAMIC_DRAW);
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.ebo);
        gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, list.idx, gl.DYNAMIC_DRAW);

        for (const cmd of list.cmds) {
          if (cmd.vtxOffset !== 0) {
            console.warn("[genie] dropping draw command with nonzero vtxOffset:", cmd.vtxOffset);
            continue;
          }

          const clipX0 = (cmd.clipRect.x0 - frame.displayPos.x) * frame.fbScale.x;
          const clipY0 = (cmd.clipRect.y0 - frame.displayPos.y) * frame.fbScale.y;
          const clipX1 = (cmd.clipRect.x1 - frame.displayPos.x) * frame.fbScale.x;
          const clipY1 = (cmd.clipRect.y1 - frame.displayPos.y) * frame.fbScale.y;
          if (clipX1 <= clipX0 || clipY1 <= clipY0)
            continue;
          gl.scissor(Math.round(clipX0), Math.round(fbHeight - clipY1), Math.round(clipX1 - clipX0),
              Math.round(clipY1 - clipY0));

          const entry = this.textures.get(cmd.textureId) || this.whiteTexture;
          gl.bindTexture(gl.TEXTURE_2D, entry.tex);
          gl.uniform1i(this.locIsAlpha, entry.isAlpha ? 1 : 0);

          gl.drawElements(gl.TRIANGLES, cmd.elemCount, gl.UNSIGNED_SHORT, cmd.idxOffset * 2);
        }
      }
      gl.bindVertexArray(null);
    }

    render(frame) {
      const gl = this.gl;
      const fbWidth = Math.max(1, Math.round(frame.displaySize.x * frame.fbScale.x));
      const fbHeight = Math.max(1, Math.round(frame.displaySize.y * frame.fbScale.y));
      if (this.canvas.width !== fbWidth) this.canvas.width = fbWidth;
      if (this.canvas.height !== fbHeight) this.canvas.height = fbHeight;

      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.clearColor(0.117, 0.117, 0.117, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT);

      this._drawCmdLists(frame, fbWidth, fbHeight, /*flipY=*/false);

      // A new server frame's ordinary FRAME message always arrives after
      // this frame's GEOMETRY_DRAW/LIGHTING_DRAW messages (render_viewport_
      // deferred() runs during render_node(), strictly before end_frame()'s
      // own broadcast -- see web_deferred_renderer.cpp) -- so seeing this
      // message is the signal that the next GEOMETRY_DRAW for any group
      // starts a fresh pass and should clear rather than accumulate.
      for (const group of this.gbufferGroups.values())
        group.clearedThisPass = false;
    }

    renderToTarget(frame) {
      const gl = this.gl;
      const id = frame.targetId;
      const w = Math.max(1, Math.round(frame.displaySize.x));
      const h = Math.max(1, Math.round(frame.displaySize.y));

      let rt = this.renderTargets.get(id);
      if (!rt || rt.width !== w || rt.height !== h) {
        const tex = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, tex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);

        const fbo = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);

        rt = { fbo, width: w, height: h };
        this.renderTargets.set(id, rt);
        this.textures.set(id, { tex, isAlpha: false, width: w, height: h });
      }

      gl.bindFramebuffer(gl.FRAMEBUFFER, rt.fbo);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);
      this._drawCmdLists(frame, w, h, /*flipY=*/true);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }

    // ── deferred G-buffer passes (spec/07_rendering/DESIGN.md) ──────────────

    // Lazily creates (or resizes) `groupId`'s framebuffer -- `colorCount`
    // color attachments (bound via gl.drawBuffers for MRT) plus an optional
    // depth-stencil renderbuffer. Each color attachment is also registered
    // into `this.textures` under gpuTargetTextureId(groupId, index), the
    // same "register the render target under the id an ordinary draw command
    // already samples it by" idea renderToTarget() uses for a single-target
    // offscreen render target (see that method's own comment) -- generalized
    // to N attachments so genie_ui_renderer.cpp's final
    // ImGui::ImageWithBg(lit_tex, ...) composite (an ORDINARY FRAME draw
    // command, not a GEOMETRY_DRAW/LIGHTING_DRAW) resolves the lit result
    // through the exact same `this.textures.get(cmd.textureId)` lookup
    // _drawCmdLists() already uses for everything else.
    _getOrCreateGroup(groupId, width, height, colorCount, depthStencil) {
      const gl = this.gl;
      let group = this.gbufferGroups.get(groupId);
      if (group && group.width === width && group.height === height && group.colorCount === colorCount)
        return group;

      if (group) {
        gl.deleteFramebuffer(group.fbo);
        for (const tex of group.colorTextures) gl.deleteTexture(tex);
        if (group.depthRenderbuffer) gl.deleteRenderbuffer(group.depthRenderbuffer);
      }

      const fbo = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);

      const colorTextures = [];
      const drawBuffers = [];
      for (let i = 0; i < colorCount; ++i) {
        const tex = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, tex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0 + i, gl.TEXTURE_2D, tex, 0);
        colorTextures.push(tex);
        drawBuffers.push(gl.COLOR_ATTACHMENT0 + i);

        const synthId = gpuTargetTextureId(groupId, i);
        this.textures.set(synthId, { tex, isAlpha: false, width, height });
      }
      gl.drawBuffers(drawBuffers);

      let depthRenderbuffer = null;
      if (depthStencil) {
        depthRenderbuffer = gl.createRenderbuffer();
        gl.bindRenderbuffer(gl.RENDERBUFFER, depthRenderbuffer);
        gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH24_STENCIL8, width, height);
        gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, depthRenderbuffer);
      }

      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      group = { fbo, colorTextures, depthRenderbuffer, width, height, colorCount, clearedThisPass: false };
      this.gbufferGroups.set(groupId, group);
      return group;
    }

    // One GEOMETRY_DRAW: draw one textured quad into `draw.groupId`'s 3-color
    // + depth-stencil G-buffer, real depth-tested (not draw-order) overlap.
    renderGeometryDraw(draw) {
      const gl = this.gl;
      const group = this._getOrCreateGroup(draw.groupId, draw.width, draw.height, /*colorCount=*/3, /*depthStencil=*/true);

      gl.bindFramebuffer(gl.FRAMEBUFFER, group.fbo);
      gl.viewport(0, 0, draw.width, draw.height);
      gl.disable(gl.SCISSOR_TEST);
      gl.disable(gl.BLEND);
      gl.enable(gl.DEPTH_TEST);
      gl.depthFunc(gl.LESS);
      gl.depthMask(true);

      // Multiple GEOMETRY_DRAWs make up one logical geometry pass (one per
      // visible mesh cell) -- clear once at the start of the pass, not on
      // every draw within it (render() resets clearedThisPass once the next
      // server frame's ordinary FRAME message arrives -- see that method).
      if (!group.clearedThisPass) {
        gl.clearColor(0, 0, 0, 0);
        gl.clearDepth(1.0);
        gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
        group.clearedThisPass = true;
      }

      gl.useProgram(this.geometryProgram);
      gl.uniform1i(this.geomLocAlbedo, 0);
      gl.uniform1i(this.geomLocNormal, 1);
      gl.uniform1i(this.geomLocDepth, 2);
      const samplerLocs = [gl.TEXTURE0, gl.TEXTURE1, gl.TEXTURE2];
      for (let i = 0; i < 3 && i < draw.textureIds.length; ++i) {
        gl.activeTexture(samplerLocs[i]);
        this._bindFilteredTexture(i, draw.textureIds[i]);
      }

      gl.bindVertexArray(this.geomVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.geomVbo);
      gl.bufferData(gl.ARRAY_BUFFER, draw.vtx, gl.DYNAMIC_DRAW);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.geomEbo);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, draw.idx, gl.DYNAMIC_DRAW);
      gl.drawElements(gl.TRIANGLES, draw.idxCount, gl.UNSIGNED_SHORT, 0);
      gl.bindVertexArray(null);
      for (let i = 0; i < 3; ++i)
        gl.bindSampler(i, null);

      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }

    // Binds texture `id` (possibly tagged NEAREST_TEXTURE_ID_FLAG) on the
    // active unit `unit`, with a point-sampling sampler object when tagged
    // and none (the texture's own linear parameters) otherwise.
    _bindFilteredTexture(unit, id) {
      const gl = this.gl;
      const nearest = (id & NEAREST_TEXTURE_ID_FLAG) !== 0 && (id & GBUFFER_TEXTURE_ID_FLAG) === 0;
      const key = nearest ? (id & ~NEAREST_TEXTURE_ID_FLAG) >>> 0 : id;
      const entry = this.textures.get(key) || this.whiteTexture;
      gl.bindTexture(gl.TEXTURE_2D, entry.tex);
      if (nearest && !this.nearestSampler) {
        this.nearestSampler = gl.createSampler();
        gl.samplerParameteri(this.nearestSampler, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
        gl.samplerParameteri(this.nearestSampler, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
        gl.samplerParameteri(this.nearestSampler, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.samplerParameteri(this.nearestSampler, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      }
      gl.bindSampler(unit, nearest ? this.nearestSampler : null);
    }

    // One LIGHTING_DRAW: the full-screen lighting pass, sampling the
    // geometry pass's G-buffer and combining it with the scene's lights
    // (decoded from the raw gpu_lighting_uniforms bytes -- see
    // decodeLightingUniforms()), writing into `draw.groupId`'s 1-color
    // (no depth) lit-result target.
    renderLightingDraw(draw) {
      const gl = this.gl;
      const group = this._getOrCreateGroup(draw.groupId, draw.width, draw.height, /*colorCount=*/1, /*depthStencil=*/false);

      gl.bindFramebuffer(gl.FRAMEBUFFER, group.fbo);
      gl.viewport(0, 0, draw.width, draw.height);
      gl.disable(gl.SCISSOR_TEST);
      gl.disable(gl.BLEND);
      gl.disable(gl.DEPTH_TEST);
      gl.clearColor(0, 0, 0, 0);
      gl.clear(gl.COLOR_BUFFER_BIT);

      gl.useProgram(this.lightingProgram);
      gl.uniform1i(this.litLocAlbedo, 0);
      gl.uniform1i(this.litLocNormal, 1);
      gl.uniform1i(this.litLocDepth, 2);
      const samplerLocs = [gl.TEXTURE0, gl.TEXTURE1, gl.TEXTURE2];
      for (let i = 0; i < 3 && i < draw.textureIds.length; ++i) {
        gl.activeTexture(samplerLocs[i]);
        const entry = this.textures.get(draw.textureIds[i]) || this.whiteTexture;
        gl.bindTexture(gl.TEXTURE_2D, entry.tex);
      }

      const u = decodeLightingUniforms(draw.uniformView);
      gl.uniform3f(this.litLocCamera, u.cameraX, u.cameraY, u.cameraZoom);
      gl.uniform2f(this.litLocViewportSize, u.viewportWidth, u.viewportHeight);
      gl.uniform1i(this.litLocLightCount, u.lightCount);
      gl.uniform4fv(this.litLocLightPos, u.pos);
      gl.uniform4fv(this.litLocLightDir, u.dir);
      gl.uniform4fv(this.litLocLightColorIntensity, u.colorIntensity);
      gl.uniform4fv(this.litLocLightRangeType, u.rangeType);

      gl.bindVertexArray(this.litVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.litVbo);
      gl.bufferData(gl.ARRAY_BUFFER, draw.vtx, gl.DYNAMIC_DRAW);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.litEbo);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, draw.idx, gl.DYNAMIC_DRAW);
      gl.drawElements(gl.TRIANGLES, draw.idxCount, gl.UNSIGNED_SHORT, 0);
      gl.bindVertexArray(null);

      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }

    // One PARTICLE_DRAW (milestone (f)): draw one alpha-blended,
    // depth-tested-but-not-depth-written particle batch into
    // `draw.groupId`'s target -- the *same* already-populated 1-color group
    // renderLightingDraw() just wrote into (same shape, so
    // _getOrCreateGroup() returns it unchanged, no clear), composited on
    // top. Depth-tests against `draw.depthSourceGroupId`'s (the geometry
    // pass's) depth-stencil renderbuffer, temporarily reattached here since
    // a renderbuffer object can be bound to more than one FBO -- detached
    // again afterward so a later, unrelated draw into this FBO (e.g. next
    // frame's renderLightingDraw(), which expects no depth attachment and
    // unconditionally clears) isn't surprised by a dangling one.
    renderParticleDraw(draw) {
      const gl = this.gl;
      const group = this._getOrCreateGroup(draw.groupId, draw.width, draw.height, /*colorCount=*/1, /*depthStencil=*/false);
      const depthGroup = this.gbufferGroups.get(draw.depthSourceGroupId);

      gl.bindFramebuffer(gl.FRAMEBUFFER, group.fbo);
      if (depthGroup && depthGroup.depthRenderbuffer) {
        gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, depthGroup.depthRenderbuffer);
      }
      gl.viewport(0, 0, draw.width, draw.height);
      gl.disable(gl.SCISSOR_TEST);
      gl.enable(gl.BLEND);
      gl.blendEquation(gl.FUNC_ADD);
      gl.blendFuncSeparate(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
      gl.enable(gl.DEPTH_TEST);
      gl.depthFunc(gl.LESS);
      gl.depthMask(false);

      gl.useProgram(this.particleProgram);
      gl.uniform1i(this.particleLocAlbedo, 0);
      gl.activeTexture(gl.TEXTURE0);
      this._bindFilteredTexture(0, draw.textureIds[0]);

      gl.bindVertexArray(this.particleVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.particleVbo);
      gl.bufferData(gl.ARRAY_BUFFER, draw.vtx, gl.DYNAMIC_DRAW);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.particleEbo);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, draw.idx, gl.DYNAMIC_DRAW);
      gl.drawElements(gl.TRIANGLES, draw.idxCount, gl.UNSIGNED_SHORT, 0);
      gl.bindVertexArray(null);

      gl.bindSampler(0, null);
      gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_STENCIL_ATTACHMENT, gl.RENDERBUFFER, null);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }
  }

  // Mirrors web_deferred_renderer.cpp's gpu_target_texture(): top bit tags a
  // texture id as "G-buffer group color attachment" rather than an ordinary
  // uploaded texture id.
  function gpuTargetTextureId(groupId, colorIndex) {
    return (GBUFFER_TEXTURE_ID_FLAG | (groupId << 8) | colorIndex) >>> 0;
  }

  // Decodes a raw gpu_lighting_uniforms byte blob (genie_ui_renderer.cpp)
  // into per-light Float32Arrays plus camera/viewport/count scalars -- see
  // that struct's field layout comment and web_gbuffer_shaders.hpp's
  // kLightingFragSrc, which this must stay in sync with by hand.
  const MAX_LIGHTS = 16;
  function decodeLightingUniforms(dv) {
    const cameraX = dv.getFloat32(0, true);
    const cameraY = dv.getFloat32(4, true);
    const cameraZoom = dv.getFloat32(8, true);
    const viewportWidth = dv.getFloat32(16, true);
    const viewportHeight = dv.getFloat32(20, true);
    const lightCount = dv.getInt32(32, true);

    const pos = new Float32Array(MAX_LIGHTS * 4);
    const dir = new Float32Array(MAX_LIGHTS * 4);
    const colorIntensity = new Float32Array(MAX_LIGHTS * 4);
    const rangeType = new Float32Array(MAX_LIGHTS * 4);
    const count = Math.min(lightCount, MAX_LIGHTS);
    for (let i = 0; i < count; ++i) {
      const base = 48 + i * 64;
      pos[i * 4 + 0] = dv.getFloat32(base + 0, true);
      pos[i * 4 + 1] = dv.getFloat32(base + 4, true);
      pos[i * 4 + 2] = dv.getFloat32(base + 8, true);
      dir[i * 4 + 0] = dv.getFloat32(base + 16, true);
      dir[i * 4 + 1] = dv.getFloat32(base + 20, true);
      dir[i * 4 + 2] = dv.getFloat32(base + 24, true); // sin(elevation), Directional
      colorIntensity[i * 4 + 0] = dv.getFloat32(base + 32, true);
      colorIntensity[i * 4 + 1] = dv.getFloat32(base + 36, true);
      colorIntensity[i * 4 + 2] = dv.getFloat32(base + 40, true);
      colorIntensity[i * 4 + 3] = dv.getFloat32(base + 44, true);
      rangeType[i * 4 + 0] = dv.getFloat32(base + 48, true);
      rangeType[i * 4 + 1] = dv.getInt32(base + 52, true);
    }
    return { cameraX, cameraY, cameraZoom, viewportWidth, viewportHeight, lightCount, pos, dir, colorIntensity, rangeType };
  }

  // ── frame / texture decoding (mirrors wish's client.js) ──────────────────

  function decodeFrame(view, offset) {
    const targetId = view.getUint32(offset, true);
    offset += 4;
    const displayPos = { x: view.getFloat32(offset, true), y: view.getFloat32(offset + 4, true) };
    const displaySize = { x: view.getFloat32(offset + 8, true), y: view.getFloat32(offset + 12, true) };
    const fbScale = { x: view.getFloat32(offset + 16, true), y: view.getFloat32(offset + 20, true) };
    offset += 24;
    offset += 8; // total_vtx_count, total_idx_count (informational only)
    const cmdListCount = view.getUint32(offset, true);
    offset += 4;

    const cmdLists = [];
    for (let i = 0; i < cmdListCount; ++i) {
      const vtxCount = view.getUint32(offset, true);
      const idxCount = view.getUint32(offset + 4, true);
      offset += 8;
      const vtxBytes = vtxCount * 20;
      const vtx = new Uint8Array(view.buffer, view.byteOffset + offset, vtxBytes);
      offset += vtxBytes;
      const idxBytes = idxCount * 2;
      const idx = new Uint16Array(view.buffer, view.byteOffset + offset, idxCount);
      offset += idxBytes;

      const drawCmdCount = view.getUint32(offset, true);
      offset += 4;
      const cmds = [];
      for (let c = 0; c < drawCmdCount; ++c) {
        cmds.push({
          clipRect: {
            x0: view.getFloat32(offset, true), y0: view.getFloat32(offset + 4, true),
            x1: view.getFloat32(offset + 8, true), y1: view.getFloat32(offset + 12, true),
          },
          textureId: view.getUint32(offset + 16, true),
          vtxOffset: view.getUint32(offset + 20, true),
          idxOffset: view.getUint32(offset + 24, true),
          elemCount: view.getUint32(offset + 28, true),
        });
        offset += 32;
      }
      cmdLists.push({ vtx, idx, cmds });
    }
    return { targetId, displayPos, displaySize, fbScale, cmdLists };
  }

  function decodeTextureMessage(view, offset) {
    const textureId = view.getUint32(offset, true);
    const format = view.getUint8(offset + 4);
    const width = view.getUint32(offset + 5, true);
    const height = view.getUint32(offset + 9, true);
    let o = offset + 13;
    const rectCount = view.getUint32(o, true);
    o += 4;
    const bpp = format === TEX_FORMAT.ALPHA8 ? 1 : 4;
    const rects = [];
    for (let i = 0; i < rectCount; ++i) {
      const x = view.getUint32(o, true), y = view.getUint32(o + 4, true);
      const w = view.getUint32(o + 8, true), h = view.getUint32(o + 12, true);
      o += 16;
      const n = w * h * bpp;
      const pixels = new Uint8Array(view.buffer, view.byteOffset + o, n);
      o += n;
      rects.push({ x, y, w, h, pixels });
    }
    return { textureId, format, width, height, rects };
  }

  // Mirrors web_gbuffer_protocol.hpp's GEOMETRY_DRAW/LIGHTING_DRAW payload
  // layout: group id/shape, texture id list, vertex data, indices, and (for
  // lighting) a trailing raw uniform byte blob.
  function decodeGeometryDraw(view, offset) {
    let o = offset;
    const groupId = view.getUint32(o, true); o += 4;
    const width = view.getUint32(o, true); o += 4;
    const height = view.getUint32(o, true); o += 4;
    const texCount = view.getUint32(o, true); o += 4;
    const textureIds = [];
    for (let i = 0; i < texCount; ++i) { textureIds.push(view.getUint32(o, true)); o += 4; }
    const vtxCount = view.getUint32(o, true); o += 4;
    const vtx = new Float32Array(view.buffer, view.byteOffset + o, vtxCount * 8);
    o += vtxCount * 8 * 4;
    const idxCount = view.getUint32(o, true); o += 4;
    const idx = new Uint16Array(view.buffer, view.byteOffset + o, idxCount);
    return { groupId, width, height, textureIds, vtxCount, vtx, idxCount, idx };
  }

  function decodeLightingDraw(view, offset) {
    let o = offset;
    const groupId = view.getUint32(o, true); o += 4;
    const width = view.getUint32(o, true); o += 4;
    const height = view.getUint32(o, true); o += 4;
    const texCount = view.getUint32(o, true); o += 4;
    const textureIds = [];
    for (let i = 0; i < texCount; ++i) { textureIds.push(view.getUint32(o, true)); o += 4; }
    const vtxCount = view.getUint32(o, true); o += 4;
    const vtx = new Float32Array(view.buffer, view.byteOffset + o, vtxCount * 4);
    o += vtxCount * 4 * 4;
    const idxCount = view.getUint32(o, true); o += 4;
    const idx = new Uint16Array(view.buffer, view.byteOffset + o, idxCount);
    o += idxCount * 2;
    const uniformBytes = view.getUint32(o, true); o += 4;
    const uniformView = new DataView(view.buffer, view.byteOffset + o, uniformBytes);
    return { groupId, width, height, textureIds, vtxCount, vtx, idxCount, idx, uniformView };
  }

  // Mirrors web_gbuffer_protocol.hpp's PARTICLE_DRAW payload layout: group
  // header, an extra depthSourceGroupId (unlike GEOMETRY_DRAW/LIGHTING_DRAW),
  // then vertex data (9 floats/vertex: x,y,u,v,depth,r,g,b,a) and indices.
  function decodeParticleDraw(view, offset) {
    let o = offset;
    const groupId = view.getUint32(o, true); o += 4;
    const width = view.getUint32(o, true); o += 4;
    const height = view.getUint32(o, true); o += 4;
    const texCount = view.getUint32(o, true); o += 4;
    const textureIds = [];
    for (let i = 0; i < texCount; ++i) { textureIds.push(view.getUint32(o, true)); o += 4; }
    const depthSourceGroupId = view.getUint32(o, true); o += 4;
    const vtxCount = view.getUint32(o, true); o += 4;
    const vtx = new Float32Array(view.buffer, view.byteOffset + o, vtxCount * 9);
    o += vtxCount * 9 * 4;
    const idxCount = view.getUint32(o, true); o += 4;
    const idx = new Uint16Array(view.buffer, view.byteOffset + o, idxCount);
    return { groupId, width, height, textureIds, depthSourceGroupId, vtxCount, vtx, idxCount, idx };
  }

  // ── wiring: WebSocket + input capture ────────────────────────────────────

  const canvas = document.getElementById("wish-canvas");
  const renderer = new Renderer(canvas);

  let pendingFrame = null;
  let frameRafScheduled = false;
  function scheduleFrameRender() {
    if (frameRafScheduled) return;
    frameRafScheduled = true;
    requestAnimationFrame(() => {
      frameRafScheduled = false;
      if (pendingFrame) {
        renderer.render(pendingFrame);
        pendingFrame = null;
        window.wish.ready = true;
      }
    });
  }

  const proto = window.location.protocol === "https:" ? "wss:" : "ws:";
  const ws = new WebSocket(proto + "//" + window.location.host + "/ws");
  ws.binaryType = "arraybuffer";

  function send(bytes) {
    if (ws.readyState === WebSocket.OPEN)
      ws.send(bytes);
  }

  function sendResize() {
    const dpr = window.devicePixelRatio || 1;
    send(encodeResize(canvas.clientWidth, canvas.clientHeight, dpr));
  }

  // ── automation: window.wish tree-query + live-log shim (see wish's client.js) ──
  window.wish = {
    ready: false,
    _pending: new Map(),
    logs: [],
    _nextId: 1,

    getTree(root = "") {
      const id = this._nextId++;
      return new Promise((resolve, reject) => {
        this._pending.set(id, { resolve, reject });
        send(encodeQueryTree(id, root));
      });
    },

    async getWidget(path) {
      const snap = await this.getTree(path);
      return snap.widgets.find((w) => w.path === path) ?? null;
    },

    getLogs() {
      return this.logs.slice();
    },
  };

  const disconnectedBanner = document.getElementById("wish-disconnected-banner");

  function showDisconnectedBanner() {
    if (disconnectedBanner) disconnectedBanner.classList.remove("hidden");
  }

  ws.addEventListener("open", () => {
    console.log("[genie] connected");
    sendResize();
  });
  ws.addEventListener("close", () => {
    console.log("[genie] disconnected");
    showDisconnectedBanner();
  });
  ws.addEventListener("error", (err) => {
    console.error("[genie] socket error", err);
    showDisconnectedBanner();
  });

  ws.addEventListener("message", (event) => {
    const buf = event.data;
    const view = new DataView(buf);
    const type = view.getUint8(0);
    const payloadLen = view.getUint32(4, true);
    if (8 + payloadLen !== buf.byteLength) {
      console.error("[genie] malformed message: length mismatch");
      return;
    }
    const offset = 8;
    switch (type) {
      case MSG.FRAME: {
        const frame = decodeFrame(view, offset);
        if (frame.targetId !== 0) {
          renderer.renderToTarget(frame);
        } else {
          pendingFrame = frame;
          scheduleFrameRender();
        }
        break;
      }
      case MSG.TEX_CREATE:
      case MSG.TEX_UPDATE: {
        const t = decodeTextureMessage(view, offset);
        renderer.uploadTexture(t.textureId, t.format, t.width, t.height, t.rects);
        break;
      }
      case MSG.TEX_DESTROY:
        renderer.destroyTexture(view.getUint32(offset, true));
        break;
      // Rendered synchronously (not through the rAF-deferred "latest frame
      // wins" path) -- a later canvas-frame draw command in the SAME logical
      // server frame (the composite ImGui::ImageWithBg(lit_tex, ...) call,
      // or a later mesh cell's geometry draw sharing the same G-buffer) may
      // depend on this having already landed, mirroring renderToTarget()'s
      // identical synchronous-dispatch rationale.
      case MSG.GEOMETRY_DRAW:
        renderer.renderGeometryDraw(decodeGeometryDraw(view, offset));
        break;
      case MSG.LIGHTING_DRAW:
        renderer.renderLightingDraw(decodeLightingDraw(view, offset));
        break;
      case MSG.PARTICLE_DRAW:
        renderer.renderParticleDraw(decodeParticleDraw(view, offset));
        break;
      case MSG.TREE_SNAPSHOT: {
        const jsonBytes = new Uint8Array(view.buffer, view.byteOffset + offset, payloadLen);
        const snapshot = JSON.parse(new TextDecoder().decode(jsonBytes));
        const pending = window.wish._pending.get(snapshot.request_id);
        if (pending) {
          window.wish._pending.delete(snapshot.request_id);
          pending.resolve(snapshot);
        }
        break;
      }
      case MSG.LOG_EVENT: {
        const jsonBytes = new Uint8Array(view.buffer, view.byteOffset + offset, payloadLen);
        const event = JSON.parse(new TextDecoder().decode(jsonBytes));
        window.wish.logs.push(...event.logs);
        break;
      }
      default:
        console.warn("[genie] unknown message type", type);
    }
  });

  window.addEventListener("resize", sendResize);

  const DOM_BUTTON_TO_IMGUI = { 0: 0, 1: 2, 2: 1 };

  function canvasPos(e) {
    const rect = canvas.getBoundingClientRect();
    return { x: e.clientX - rect.left, y: e.clientY - rect.top };
  }

  window.addEventListener("mousemove", (e) => {
    const p = canvasPos(e);
    send(encodeMouseMove(p.x, p.y));
  });
  canvas.addEventListener("mousedown", (e) => {
    e.preventDefault();
    canvas.focus();
    const p = canvasPos(e);
    const btn = DOM_BUTTON_TO_IMGUI[e.button];
    if (btn !== undefined)
      send(encodeMouseButton(btn, true, p.x, p.y));
  });
  window.addEventListener("mouseup", (e) => {
    const btn = DOM_BUTTON_TO_IMGUI[e.button];
    if (btn !== undefined) {
      const p = canvasPos(e);
      send(encodeMouseButton(btn, false, p.x, p.y));
    }
  });
  canvas.addEventListener("wheel", (e) => {
    e.preventDefault();
    send(encodeMouseWheel(-e.deltaX / 100, -e.deltaY / 100));
  }, { passive: false });
  canvas.addEventListener("contextmenu", (e) => e.preventDefault());

  canvas.tabIndex = 0; // make the canvas focusable so it receives key events
  window.addEventListener("keydown", (e) => {
    const key = domCodeToImGuiKey(e.code);
    if (key !== undefined) {
      send(encodeKey(key, true));
      e.preventDefault();
    }
    if (e.key.length === 1 && !e.ctrlKey && !e.metaKey)
      send(encodeChar(e.key.codePointAt(0)));
  });
  window.addEventListener("keyup", (e) => {
    const key = domCodeToImGuiKey(e.code);
    if (key !== undefined) {
      send(encodeKey(key, false));
      e.preventDefault();
    }
  });

  // ── multitouch (genie's input_manager: raw touch0..touch3 controls + the
  // gesture recognizer -- see spec/12_input/DESIGN.md) ──────────────────────────

  function touchNormalizedPos(touch) {
    const rect = canvas.getBoundingClientRect();
    return {
      x: (touch.clientX - rect.left) / rect.width,
      y: (touch.clientY - rect.top) / rect.height,
    };
  }

  function sendTouches(kind, touchList) {
    for (const t of touchList) {
      const p = touchNormalizedPos(t);
      send(encodeTouch(kind, t.identifier, p.x, p.y));
    }
  }

  canvas.addEventListener("touchstart", (e) => {
    e.preventDefault();
    canvas.focus();
    sendTouches(INPUT_KIND.TOUCH_DOWN, e.changedTouches);
  }, { passive: false });
  canvas.addEventListener("touchmove", (e) => {
    e.preventDefault();
    sendTouches(INPUT_KIND.TOUCH_MOVE, e.changedTouches);
  }, { passive: false });
  canvas.addEventListener("touchend", (e) => {
    e.preventDefault();
    sendTouches(INPUT_KIND.TOUCH_UP, e.changedTouches);
  }, { passive: false });
  canvas.addEventListener("touchcancel", (e) => {
    e.preventDefault();
    sendTouches(INPUT_KIND.TOUCH_CANCEL, e.changedTouches);
  }, { passive: false });

  // ── accelerometer (genie's input_manager: accel_x/accel_y/accel_z
  // controls) ────────────────────────────────────────────────────────────────
  //
  // iOS Safari requires DeviceMotionEvent.requestPermission(), which must be
  // called from a user-gesture handler -- best-effort: request it on the
  // first touch/click after load, then attach the real listener once
  // granted (or immediately on platforms with no such API, e.g. desktop/
  // Android Chrome). See spec/12_input/DESIGN.md's "iOS motion permission" note.
  let motionListenerAttached = false;
  function attachMotionListener() {
    if (motionListenerAttached)
      return;
    motionListenerAttached = true;
    window.addEventListener("devicemotion", (e) => {
      const a = e.acceleration;
      if (a && (a.x !== null || a.y !== null || a.z !== null))
        send(encodeMotion(a.x || 0, a.y || 0, a.z || 0));
    });
  }

  function requestMotionPermissionThenAttach() {
    if (typeof DeviceMotionEvent !== "undefined" && typeof DeviceMotionEvent.requestPermission === "function") {
      DeviceMotionEvent.requestPermission().then((state) => {
        if (state === "granted")
          attachMotionListener();
      }).catch(() => {
        // Permission denied or the call itself failed (e.g. not actually
        // iOS Safari despite feature-detecting the API) -- silently no-op,
        // same as client.js's existing clipboard-write failure handling.
      });
    } else {
      attachMotionListener();
    }
  }

  window.addEventListener("touchstart", requestMotionPermissionThenAttach, { once: true, passive: true });
  window.addEventListener("pointerdown", requestMotionPermissionThenAttach, { once: true, passive: true });
})();
