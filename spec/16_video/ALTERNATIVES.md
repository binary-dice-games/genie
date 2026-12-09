# 16_video -- replacing FFmpeg with Ogg Theora

Decision note for the video backend described in [DESIGN.md](DESIGN.md).
**Decision: replace FFmpeg with Ogg Theora + Vorbis, decoded in software
by Xiph's reference libraries vendored as submodules -- the approach Godot
uses for its built-in `VideoStreamPlayer`.** This note records why, what
changes, and a suggested order of work. Once implemented, DESIGN.md is
updated and this note is folded into it.

## 1. Problems with the FFmpeg backend

| Problem | Cause |
|---|---|
| Crashes the app | Not investigated: the backend is being replaced. |
| Behind a compile flag | `GENIE_ENABLE_VIDEO` turns itself off when `pkg-config` finds no FFmpeg; `video_manager` and its callers sit behind `#ifdef GENIE_VIDEO_ENABLED`. |
| Dev library outside the submodule flow | FFmpeg has no CMake build, so it is a system package (apt/pacman/vcpkg), unlike miniaudio, box2d, enet and pocketpy. |
| No wasm | FFmpeg is not in the Emscripten build (`docs/building.md`, "Not in the browser build"). |

## 2. Why Ogg Theora

The feature is small: play a short clip onto a mesh with its audio in sync,
loop or stop at the end. Godot, the reference open-source engine, serves
exactly this need with Ogg Theora only: libogg, libtheora and libvorbis
built into the engine, decoded on the CPU, the same code on desktop and on
the web.

- **Always built, everywhere.** Plain C libraries with no dependencies
  beyond each other; they compile unchanged with Emscripten, so video works
  in the browser build.
- **Submodules.** All three are Xiph projects mirrored on GitHub.
- **License.** BSD-3, statically linkable into the MIT engine (FFmpeg's
  LGPL needed dynamic linking). Theora's VP3 patents were licensed
  royalty-free by On2.
- **Small API surface.** One demux loop over Ogg pages and two decoders,
  far less than FFmpeg's.

Accepted limitations (the same as Godot's):

- **No hardware decoding.** No GPU decodes Theora; decoding runs on each
  video's decode thread. Godot recommends at most 720p (30 fps or less) on
  web and mobile; genie's documentation gives the same guidance.
- **Larger files** than VP9/AV1/H.264 at equal quality. Fine for the short
  clips this feature targets.
- **Ogg Theora only.** `.mp4`/`.webm`/`.mkv`/`.avi` stop being video
  assets; content is converted to `.ogv` once, at authoring time (e.g.
  `ffmpeg -i in.mp4 -c:v libtheora -q:v 7 -c:a libvorbis -q:a 4 out.ogv`).
  genie itself never runs FFmpeg.
- Browsers no longer decode Theora themselves (Chrome 123, Firefox 126).
  Irrelevant here: genie decodes it in wasm, as Godot's web export does.

## 3. Dependencies

| Submodule | Upstream | Build |
|---|---|---|
| `extern/ogg` | [xiph/ogg](https://github.com/xiph/ogg) | upstream CMake |
| `extern/vorbis` | [xiph/vorbis](https://github.com/xiph/vorbis) | upstream CMake (uses `Ogg::ogg` from `extern/ogg`) |
| `extern/theora` | [xiph/theora](https://github.com/xiph/theora) (1.2.0) | no upstream CMake (autotools, MSVC projects): genie lists the `lib/` decoder sources in its own `cmake/Theora.cmake`, C only at first; the x86 SIMD sources can be enabled later for non-MSVC x86 builds |

Only the decoders (`libtheoradec`, `libvorbis`) link into `genie_core`.
The encoders (`libtheoraenc`, `libvorbisenc`) are built for the tests only,
to generate clips (section 6).

Side benefit: with libvorbis present, miniaudio's
`extras/decoders/libvorbis` backend can later give `sound_asset` Ogg Vorbis
support too. Out of scope here.

## 4. What changes

### Unchanged

- `video_asset`, `video_component` and their fields, including
  `"channel_layout"` packing (DESIGN.md, "Packed-channel compositing").
- The AV-sync design: one decode thread per track, a bounded frame queue,
  audio pushed into `audio_manager`'s push-PCM track, the audio cursor as
  master clock with the wall-clock fallback, monotonic timestamps across
  loops, holding the last frame at end of stream.
- Renderer integration: `create_dynamic_texture()`/
  `update_dynamic_texture()` with RGBA buffers, the orphaned-texture queue.
- Reading through `genie::vfs`, so videos in packages keep working
  (`.ogv` is already stored uncompressed in packages).

### Replaced inside `video_manager.cpp`

| FFmpeg | Ogg Theora |
|---|---|
| `avformat_open_input()` with a custom `AVIOContext` over `vfs` | read the `vfs::file_reader` in chunks into an `ogg_sync_state`; pages go to one `ogg_stream_state` per logical stream |
| `av_find_best_stream()` | the first stream whose header packets `th_decode_headerin()` accepts is video; the first stream `vorbis_synthesis_idheader()` accepts is audio; others are skipped |
| `avcodec_send_packet()`/`receive_frame()` | `th_decode_packetin()` + `th_decode_ycbcr_out()`; `vorbis_synthesis()` + `vorbis_synthesis_blockin()` + `vorbis_synthesis_pcmout()` |
| `sws_scale()` to RGBA | Y'CbCr (4:2:0, 4:2:2 or 4:4:4 planes, cropped to the picture region inside the coded frame) to RGBA, on the decode thread |
| `swr_convert()` to interleaved f32 | interleave Vorbis' planar float output |
| frame `pts` | `th_granule_time()` of the frame's granule position |
| `av_seek_frame(0)` to loop | rewind the reader to offset 0, reset sync/stream state and both decoders, skip the header packets; bump `loop_pts_offset` by the end time of the last frame (last pts + one frame duration) |
| decoder flush at EOF | not needed: Theora has no B-frames, so frames come out in order with no hold-back |

`decode_video_thumbnail()` decodes the first Theora frame the same way.
The YUV-to-RGB conversion uses BT.601, which is what Theora's color spaces
(`th_info.colorspace`) specify.

### Removed

- `GENIE_ENABLE_VIDEO`, the `pkg-config` lookup and every
  `#ifdef GENIE_VIDEO_ENABLED` (`genie_context`, `genie_registry`,
  `asset_window`); `video_manager` is always built, wasm included.
- The FFmpeg section of `docs/building.md`, and video from its list of
  what the browser build lacks.

### Content and editor

- The Assets panel treats `.ogv` as `VideoAsset` (replacing `mp4`, `webm`,
  `mkv`, `avi`) and always requests video thumbnails for it.
- `video_asset::load_contents()` accepts only the Ogg `"OggS"` magic.
- The demo's `video/portal.mp4` (H.264 + AAC, Grid2x2 layout) is converted
  to `portal.ogv`, and `scenes/video.scene` and `portal.meta` point at it.

## 5. Later optimization: YUV to RGB on the GPU

The first version converts on the CPU, like the FFmpeg backend's
`sws_scale`, keeping the renderer interface unchanged. If profiling (mainly
on wasm) shows the conversion matters, upload the three planes as R8
dynamic textures and convert, and split the `channel_layout` cells, in the
geometry-pass shader. Not part of the replacement.

## 6. Tests

- `test_theora_smoke.cpp` replaces `test_ffmpeg_smoke.cpp`: encodes a tiny
  synthetic clip with `libtheoraenc` + `libvorbisenc` into an in-memory Ogg
  file and decodes it back (frame count, size, a pixel's color within
  tolerance, audio sample count).
- `test_video_manager.cpp` keeps its cases, now on a generated `.ogv` in a
  temp dir: autoplay, play/pause/stop, eviction, looping past the clip's
  duration, non-looping hold of the last frame, Grid2x2. New: a clip
  **with an audio track**, checking that the push-PCM track is created and
  its cursor advances (the FFmpeg tests only used silent MJPEG clips).
- `test_video_classes.cpp`: magic-bytes validation updated to Ogg only.
- The wasm test preset runs the video tests too.

## 7. Suggested order

1. Add the `ogg`, `vorbis` and `theora` submodules and their CMake
   (including the wasm preset); smoke test.
2. Port `video_manager.cpp` and `decode_video_thumbnail()` to Ogg Theora;
   port the tests.
3. Remove `GENIE_ENABLE_VIDEO`, FFmpeg and the `#ifdef`s; update
   `docs/building.md`, the Assets panel and `video_asset`.
4. Convert the demo's portal video; run the video demo scene on
   `sdl3_gpu`, `sdl3_gl` and in the browser (screenshot check).
5. Update DESIGN.md ("Why FFmpeg" becomes "Why Ogg Theora", decode-thread
   details, testing) and its `spec/INDEX.md` row; fold this note into it.

## Sources

- Godot video playback: [Playing videos (4.5)](https://docs.godotengine.org/en/4.5/tutorials/animation/playing_videos.html),
  [Playing videos (4.4)](https://docs.godotengine.org/en/4.4/tutorials/animation/playing_videos.html).
- libtheora 1.2.0: [release announcement](https://lists.xiph.org/pipermail/theora-dev/2025-March/004396.html),
  [GitHub mirror](https://github.com/xiph/theora).
- No Theora hardware decode: [Xiph Theora hardware](https://wiki.xiph.org/TheoraHardware).
- Browser removal: [blink-dev intent](https://groups.google.com/a/chromium.org/g/blink-dev/c/qqDdLkeyk7Y),
  [Firefox bug 1860492](https://bugzilla.mozilla.org/show_bug.cgi?id=1860492).
