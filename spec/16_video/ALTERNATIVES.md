# 16_video -- investigation: replacing FFmpeg (is Ogg a valid alternative?)

Investigation note, not a design. It answers whether Ogg can replace the
FFmpeg backend described in [DESIGN.md](DESIGN.md), and what to use if not.
If the recommendation is accepted, a new project folder
(`spec/42_<name>/`) gets the design and plan.

## 1. Problems with the current backend

| Problem | Cause |
|---|---|
| Crashes the app | Not investigated: the backend is being replaced. |
| Behind a compile flag | `GENIE_ENABLE_VIDEO` turns itself off when `pkg-config` finds no FFmpeg; `video_manager` and every caller sit behind `#ifdef GENIE_VIDEO_ENABLED`. |
| Dev library outside the submodule flow | FFmpeg has no CMake build, so it is a system package (apt/pacman/vcpkg), unlike miniaudio, box2d, enet and pocketpy. |
| No wasm | No FFmpeg in the Emscripten build (`docs/building.md`, "Not in the browser build"). |
| No hardware decode | `video_manager` decodes on the CPU and converts with `sws_scale`; no hwaccel is set up. |

## 2. Requirements

1. Render one video to a texture, with its audio in sync. No editing, no
   seeking beyond restart and loop, no streaming.
2. Hardware decoding in the native and the wasm binaries.
3. Dependencies are GitHub projects pulled in as git submodules and built
   by genie's CMake, like `extern/miniaudio` and `extern/box2d`.
4. Always built: no opt-in flag, no system dev packages.

## 3. Is Ogg a valid alternative?

**No, not for these requirements.** Ogg is only a container. The video
codec that goes in Ogg is **Theora** (audio is Vorbis or Opus), and Theora
fails the central requirement:

- **No hardware decoder exists for Theora.** No GPU decode block (NVDEC,
  AMD VCN, Intel Quick Sync/VA-API, DXVA, Apple VideoToolbox) supports it.
  Decoding is always software; at best the YUV-to-RGB step moves to a
  shader.
- **Browsers removed it.** Chrome deprecated Theora in 120 and removed it in
  123; Firefox removed it in 126; Safari never had it. It is not in the
  WebCodecs codec registry. On wasm, Theora means compiling libtheora to
  wasm and decoding in software (what the ogv.js polyfill does).
- **Weak compression.** Theora (VP3-era) needs far larger files than
  VP9/AV1/H.264 for the same quality; a minor issue for short clips.
- **Build.** `xiph/ogg`, `xiph/vorbis` and `xiph/opus` have CMake builds;
  `xiph/theora` is autotools-only, so genie would need its own CMake list
  for it.

What Ogg/Theora *would* solve: always-on build, submodules, wasm, no
FFmpeg. If hardware decoding is dropped as a requirement,
Theora is still not the best software choice (section 5, option C).

| Requirement | Ogg/Theora + Vorbis |
|---|---|
| Video to texture + synced audio | Yes (software) |
| HW decode, native | **No** |
| HW decode, wasm | **No** (browsers dropped Theora; no WebCodecs) |
| GitHub submodules | Yes (theora needs a hand-written CMake list) |
| wasm | Yes, software only |

## 4. What hardware decoding actually means

Hardware decoding is never a library you vendor: it is an OS/driver API.
No GitHub project provides cross-platform hardware decode as a submodule
(FFmpeg's hwaccels are themselves wrappers over the APIs below). So
requirement 2 and requirement 3 apply to different layers:

| Platform | HW decode API | Ships with |
|---|---|---|
| Browser (wasm) | **WebCodecs** `VideoDecoder` (HW when the GPU supports the codec, software otherwise -- the browser chooses) | the browser |
| Windows | **Media Foundation** (`IMFSourceReader`/MFT with a D3D11 device manager -> DXVA) | the OS |
| Linux | **VA-API** (`libva`, loaded with `dlopen` so it is no build dependency) | the GPU driver |
| (Vulkan) | Vulkan Video (`VK_KHR_video_decode_*`) | not reachable through SDL_GPU; out of scope |

The submodules are what genie needs *around* the platform decoder: the
demuxer (identical on every platform), the audio decoder (audio is cheap,
software everywhere keeps the existing push-PCM path), and a software video
decoder as fallback where the platform has no HW decoder for the codec.

## 5. Options

### A. WebM (VP9 or AV1) + Opus, platform HW decode, software fallback -- recommended

- **Container: WebM** via [webmproject/libwebm](https://github.com/webmproject/libwebm)
  (BSD-3, CMake, parser only). WebM is the royalty-free container all
  browsers and WebCodecs examples target.
- **Audio: Opus** via [xiph/opus](https://github.com/xiph/opus) (BSD-3, CMake),
  decoded in software on every platform including wasm (no reliance on
  WebCodecs `AudioDecoder`, missing in Safari before 26). PCM goes into
  `audio_manager`'s existing push-PCM track, so the AV-sync design in
  DESIGN.md (audio cursor as master clock) is unchanged.
- **Video codec: VP9** by default (royalty-free; HW decode on Intel since
  Kaby Lake, NVIDIA since Pascal, AMD since Vega; WebCodecs in Chrome,
  Firefox and Safari). **AV1** optional (better compression, HW only on
  recent GPUs and Apple M3/A17+; Chrome/Firefox fall back to software
  dav1d).
- **Decoders behind one interface** (`video_decoder`: feed an encoded
  packet, receive a frame):
  - wasm: WebCodecs `VideoDecoder` through `EM_JS`; the decoded
    `VideoFrame` is uploaded straight into the dynamic texture with
    `gl.texImage2D(..., videoFrame)` (no CPU copy, no `sws_scale`).
  - Windows: Media Foundation MFT, D3D11/DXVA.
  - Linux: VA-API through `dlopen`.
  - Fallback everywhere: software decode -- [webmproject/libvpx](https://github.com/webmproject/libvpx)
    for VP9 or [videolan/dav1d](https://github.com/videolan/dav1d) for AV1
    (both BSD). Neither has a CMake build (libvpx: configure/make, dav1d:
    meson), so genie writes a CMake list for the C sources (assembly off
    at first), the same treatment theora would need.
- **YUV in, RGB in a shader.** Decoders hand out NV12/I420 planes; the
  conversion (and the packed-channel split of DESIGN.md's `channel_layout`)
  moves from the decode thread to a fragment shader. This also removes the
  biggest CPU cost of the current backend.
- **Asset baking.** A video toolchain (or the copy toolchain plus a format
  check) accepts `.webm` (VP9/AV1 + Opus). Converting other formats needs an
  encoder at bake time (the `ffmpeg` CLI as an external tool prerequisite,
  like `glslc`), never at runtime. The demo's `portal.mp4` (H.264 + AAC) is
  re-encoded once.

Pros: meets every requirement; one demuxer and audio path on all platforms;
royalty-free. Cons: most work -- three decoder backends plus a software
fallback, a YUV shader path on both renderers, and the WebCodecs bridge
(WebCodecs objects live on the browser thread that created them, so the
wasm decoder must be driven from the thread that owns the GL context).

### B. MP4 (H.264) + AAC/Opus, platform HW decode

H.264 has the widest HW and browser coverage (every GPU, every browser,
Safari included). Demux with [lieff/minimp4](https://github.com/lieff/minimp4)
(CC0, single header). But H.264 is patent-encumbered: OS and browser
decoders are licensed by their vendors, a vendored software fallback
([cisco/openh264](https://github.com/cisco/openh264)) is only covered when
Cisco's prebuilt binary is downloaded at runtime, not when compiled from
source. Not recommended for an MIT engine that ships its own fallback.

### C. Software only: pl_mpeg (if HW decode is dropped)

[phoboslab/pl_mpeg](https://github.com/phoboslab/pl_mpeg) (MIT): one
header, MPEG-1 video + MP2 audio, no dependencies, built for wasm (it is
the decoder behind jsmpeg). Patents expired. Days of work instead of
weeks, and it would remove FFmpeg and fix the flag, the submodule and the wasm
problems at once. Costs: no HW decode, MPEG-1 quality/size (fine for short
pixel-art clips, poor for long HD cutscenes), CPU YUV->RGB unless the
shader path from option A is added. Better than Ogg/Theora as a software
path: one file instead of three libraries and an autotools port.

### D. Keep FFmpeg, add hwaccel

Adds native HW decode (`av_hwdevice_ctx_create`), but keeps every other
problem: system package, opt-in flag, no wasm. Rejected: the goal is to
replace FFmpeg.

## 6. Recommendation

1. Do not adopt Ogg/Theora: it cannot be hardware decoded anywhere, and
   browsers have removed it.
2. Replace FFmpeg with option A: WebM (libwebm) + Opus (libopus) as submodules, a
   `video_decoder` interface with WebCodecs (wasm), Media Foundation
   (Windows) and VA-API (Linux) backends, and a software VP9/AV1 fallback;
   YUV converted in the shader. `video_asset`/`video_component` and the
   AV-sync algorithm stay as they are; `GENIE_ENABLE_VIDEO` and the
   `#ifdef`s go away.
3. Suggested order, each step shippable: (a) libwebm + libopus + software
   VP9 decoder replace FFmpeg on native, always built; (b) YUV shader path;
   (c) WebCodecs backend -- video in the browser; (d) Media Foundation and
   VA-API backends.
   If hardware decoding can wait, option C removes FFmpeg in days and can
   later sit behind the same `video_decoder` interface or be retired.

## Sources

- Chrome Theora removal: [blink-dev intent](https://groups.google.com/a/chromium.org/g/blink-dev/c/qqDdLkeyk7Y),
  [Phoronix](https://phoronix.com/news/Google-Chrome-120);
  Firefox: [bug 1860492](https://bugzilla.mozilla.org/show_bug.cgi?id=1860492);
  [caniuse ogv](https://caniuse.com/ogv).
- No Theora HW decode: [Xiph Theora hardware](https://wiki.xiph.org/TheoraHardware),
  [NVDEC codec list](https://docs.nvidia.com/video-technologies/video-codec-sdk/13.0/nvdec-application-note/index.html).
- WebCodecs: [MDN codec selection](https://developer.mozilla.org/en-US/docs/Web/API/WebCodecs_API/Codec_selection),
  [caniuse AudioDecoder](https://caniuse.com/mdn-api_audiodecoder),
  [caniuse VideoDecoder](https://caniuse.com/mdn-api_videodecoder).
