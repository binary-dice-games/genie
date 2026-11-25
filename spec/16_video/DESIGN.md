# 16_video — video playback (`src/video`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

`video_component` decodes a video file frame-by-frame onto its owning
object's mesh, with its audio track played back spatialized -- like an
`audio_source` -- in sync with the decoded frames, for playing pre-rendered
animations inside the rendered scene. Supports play/pause/stop, looping or
holding the last frame at end-of-stream, and transparency via a packed
color+mask video convention.

## Why FFmpeg, and why it's optional

Decoding uses **FFmpeg** (libavformat/avcodec/avutil/swscale/swresample)
directly, not libmpv or libvlc: libvlc is GPL-licensed, incompatible with
linking into this MIT-licensed engine; libmpv's LGPL build is overly
restrictive on available codecs, and its full build is GPLv2+. FFmpeg's own
LGPL build (no `--enable-gpl`, no nonfree codecs) is compatible via dynamic
linking, and both libmpv/libvlc are themselves built on FFmpeg -- using it
directly avoids a whole player/OSD/scripting layer this feature doesn't
need.

Unlike miniaudio/box2d, FFmpeg ships no CMake build of its own, so it isn't
vendored as an `extern/` submodule the same way. `GENIE_ENABLE_VIDEO`
(`src/CMakeLists.txt`) finds it as a system-installed dependency via
`pkg-config` instead, mirroring the Vulkan/`glslc` external-tool-prerequisite
precedent in `docs/building.md`, and **gracefully downgrades to `OFF`** (a
`message(STATUS ...)`, not a configure error) when the dev packages aren't
found -- unlike a missing renderer backend, the rest of the engine builds
and runs fine without video support. `video_asset`/`video_component`
register unconditionally (neither has an FFmpeg dependency of its own);
only `video_manager` itself is gated behind `GENIE_ENABLE_VIDEO`. Platform
scope stays whatever genie already supports (Linux, MSYS2, native Windows)
-- no macOS/mobile.

## `video_asset` + `video_component`

`video_asset` (`src/assets/video_asset.hpp/.cpp`) is a thin `asset`
subclass with one `"path"` field, mirroring `sound_asset` exactly -- see
[../03_assets/DESIGN.md](../03_assets/DESIGN.md) for the generic asset/
`asset_manager` loading contract. `load_contents()` is cheap magic-bytes
validation only (MP4/MOV `"ftyp"` box, WebM/MKV EBML header, Ogg `"OggS"`,
AVI's RIFF/`"AVI "` header), never a real demux -- the actual
`AVFormatContext`/`AVCodecContext` are opened later, lazily, by whichever
decode thread actually plays the video (`video_manager`), never on
`asset_manager`'s background worker.

`video_component` (`src/scene/video_component.hpp/.cpp`) follows the
standard `component` pattern described in
[../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md); it attaches alongside a plain
`mesh_component` (which still supplies the quad/grid geometry) the same way
`animated_mesh_component` does, and does *not* need a `material_component`
since its texture is generated at runtime from decoded frames, never
resolved through a baked atlas. Fields:

- `"video_name"` (lookup name, `audio_source::"sound_name"`'s convention,
  resolved via `asset_manager` against `"VideoAsset"_key`).
- `"loop"` / `"autoplay"`.
- `"volume"` / `"muted"` / `"attenuation_model"` / `"min_distance"` /
  `"max_distance"` -- audio track spatialization, identical enum/defaults to
  `audio_source`'s own.
- `"channel_layout"` (`"None"` / `"SideBySideRightIsMask"` /
  `"StackedBottomIsMask"` / `"Grid2x2"`, see "Packed-channel compositing"
  below).
- `"play_state"` / `"play_request_id"` -- identical stopped/playing/paused
  state machine and bump-to-restart pattern as `audio_source`. `play()`/
  `pause()`/`stop()` are line-for-line `audio_source`'s.

**Holds zero engine state** -- no decode handle, frame buffer, or thread --
following `animated_mesh_component`'s/`audio_source`'s own convention;
`video_manager` owns all of it.

## `video_manager` & the AV-sync algorithm

`video_manager` (`src/video/video_manager.hpp/.cpp`, registered as
`"__GenieVideoManager"`, pimpl'd like `audio_manager` -- no libav* type is
ever visible outside `video_manager.cpp`, the sole translation unit that
includes FFmpeg's headers) is a per-session singleton, taking the session's
`asset_manager` and `audio_manager` as constructor dependencies.
`tick(scene&)` walks every `video_component`, starting/stopping a decode
thread per its `"play_state"`/`"play_request_id"` (mirroring
`audio_manager`'s own "create on first playing observation" logic), and is
called once per loaded scene per frame by `update_session()`
(`src/imgui/genie_ui_renderer.cpp`), before any `Viewport` draws that frame
(see [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md)) -- same reasoning as
`animation_manager::tick()`: this tick's chosen frame must be visible this
same frame.

**One decode thread per active track**, produced continuously via demux →
decode → `sws_scale` (video) or decode → `swr_convert` (audio, converted to
interleaved f32, same sample rate/channel count as the source stream -- no
resampling, only a format conversion, since the engine's own mixer handles
arbitrary sound formats). Decoded video frames land in a small bounded
queue the decode thread blocks on once full, naturally throttling itself to
roughly playback rate once steady-state; decoded audio is pushed into
`audio_manager`'s push-PCM ring buffer (below), retrying on backpressure
rather than dropping samples.

**Master clock**: `audio_manager::video_audio_cursor_pcm_frames()` (below)
when an audio track exists, converted to seconds via sample rate; otherwise
a wall-clock accumulator, using the same dt-clamp idiom
`animation_manager::tick()` already uses. Each `tick()`, per active track:
read the master clock's current position `t`; pop every queued frame whose
`pts_seconds <= t` (draining stale ones so the newest due frame always wins,
bounding queue growth if decode briefly lags) into the track's displayed
frame; hold the previous frame if none qualify yet (decode still catching
up). **Both** the master wall-clock and every decoded frame's
`pts_seconds` are monotonically increasing *across loop restarts* -- a
loop-seek bumps a running `loop_pts_offset` by the stream's total duration
rather than resetting to 0 -- so frame selection needs no special-casing at
a loop boundary, since the audio cursor is *also* monotonic (PCM keeps
flowing into the same, never-recreated `ma_sound`/ring buffer across a
loop).

**Decoder flush.** Both decoders are internally allowed to reorder/buffer
frames, so `av_read_frame()` returning `AVERROR_EOF` does *not* mean every
frame has surfaced yet -- the tail frame(s) of any segment only appear
after a null-packet flush (`avcodec_send_packet(ctx, nullptr)` then drain
`avcodec_receive_frame()`). This flush runs on *every* `AVERROR_EOF`, not
just the final non-looping one -- skipping it at a loop boundary would
silently drop the last frame(s) of every single loop iteration, not just
the very end.

**End of stream.** Non-looping: the decode thread exits once
`av_read_frame()` returns `AVERROR_EOF` (and both decoders are flushed);
once its queue drains, `tick()` writes `"play_state" = "stopped"_key`
(mirroring `audio_source`'s own auto-stop write) but -- unlike
`audio_source`, which has nothing left to render once stopped -- **does not
erase the track**: a "stopped" video keeps its last decoded frame
indefinitely (`current_frame()` keeps returning it), matching "stop at the
last frame." A track is only ever fully torn down (decode thread joined,
`audio_manager::stop_video_audio()` called, GPU texture orphaned for the
renderer to release) by scene eviction (object removed) or a
`"play_request_id"` bump (`play()` while already `"stopped"`/`"playing"`
tears down and starts a brand-new decode thread from scratch -- simpler and
more robust than seeking an already-exited FFmpeg context, given `play()`
is a rare, deliberate action rather than a hot path). Looping:
`av_seek_frame(..., 0, AVSEEK_FLAG_BACKWARD)` + `avcodec_flush_buffers()`
on both codecs, then continues decoding uninterrupted.

Errors (missing file, unsupported codec, corrupt stream) are caught
entirely inside the decode thread and surfaced only as "this track never
produces a frame" (`current_frame()` returns a view with a null
`rgba_pixels`) -- never an exception crossing into `tick()`, matching
`audio_manager`'s equivalent contract for a failed
`ma_sound_init_from_file()`.

### `audio_manager`'s push-PCM extension

See [../10_audio/DESIGN.md](../10_audio/DESIGN.md) for `audio_manager`'s primary,
file-based sound lifecycle. It also exposes a second, push-based lifecycle
that video's audio tracks ride on: `start_video_audio(id, format, channels,
sample_rate)` creates a `ma_sound` from a custom `ma_data_source` backed by
miniaudio's own `ma_pcm_rb` (a ring buffer designed for exactly this
single-producer/single-consumer hand-off, so no locking of genie's own is
needed on either side); `push_video_audio_frames()` is safe to call from
the decode thread that owns the returned handle; `video_audio_cursor_pcm_frames()`
exposes the mixer's "frames consumed so far" count as the AV-sync master
clock; `sync_video_audio()` applies this tick's position/volume/
attenuation/play-state (called from `video_manager::tick()`, which reads
`video_component`'s fields itself -- `audio_manager` stays unaware of
`video_component`, preserving the existing "this class owns miniaudio
state, callers own playback decisions" split); `stop_video_audio()` tears
the track down. **Never loops via `ma_data_source`'s own range/loop-point
mechanism** -- looping is entirely `video_manager`'s job, continuing to
push PCM from a re-seeked demuxer into the same, never-recreated track.

## Packed-channel compositing (alpha, normal, depth)

Mainstream video codecs carry no alpha/normal/depth channel, so a video that
needs any of them is authored as a single ordinary video with the extra
channel(s) packed into the same frame as extra grid cells --
`"channel_layout"` names the grid and what each cell feeds, mirroring
`material_asset`'s own albedo/normal/depth atlas-channel trio (see
[../03_assets/DESIGN.md](../03_assets/DESIGN.md)) plus alpha:

- `"None"` (1x1): the whole decoded frame is color, opaque -- no split.
- `"SideBySideRightIsMask"` (1x2, split left/right, doubling width) /
  `"StackedBottomIsMask"` (1x2, split top/bottom, doubling height): one half
  is color, the other a grayscale alpha mask.
- `"Grid2x2"` (2x2, four equal quadrants, doubling both dimensions):
  top-left is color, top-right a grayscale alpha mask, bottom-left a
  tangent-space normal map, bottom-right grayscale depth.

Compositing happens **on the decode thread** (`composite_channels()`),
immediately after `sws_scale()` converts the native decoded frame to RGBA
and before it reaches the render-thread queue -- never on the render
thread, keeping `tick()` cheap. Each grid cell is extracted via one shared
`extract_cell()` helper; the color and mask cells (whenever a mask cell
exists) are then combined via `combine_color_and_mask()` into one real RGBA
albedo buffer -- the mask cell's red channel becomes the output alpha
channel (the mask is grayscale, so any channel works). `"Grid2x2"`'s
normal/depth cells are copied through as their own plain RGBA buffers,
unmodified: no special encoding, since the deferred lighting shader already
treats an unset normal/depth texture's placeholder the same way for every
other component type, and only ever reads normal's `.rgb`/depth's `.r`. No
renderer/shader change was needed for any of this -- every buffer
`video_manager` produces is already real, straight RGBA by the time it
reaches the GPU-upload step below.

## Renderer integration: `deferred_capable_renderer::create_dynamic_texture()`

`video_manager` is entirely **renderer-agnostic** -- it decodes into plain
CPU RGBA buffers (`video_manager::frame_view`, exposed via
`current_frame(object_id)`) and never touches a GPU texture or renderer
type. Uploading those buffers is `genie_ui_renderer.cpp`'s job, via a
primitive added to `deferred_capable_renderer`
([../07_rendering/DESIGN.md](../07_rendering/DESIGN.md)) alongside `create_solid_texture()`:

```cpp
using gpu_dynamic_texture = void*;
gpu_dynamic_texture create_dynamic_texture(int width, int height);
void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels);
ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex);
void destroy_dynamic_texture(gpu_dynamic_texture tex);
```

`gpu_dynamic_texture` is a handle distinct from `ImTextureID`, the same way
`gpu_target_group` is distinct from it (bridged back via
`dynamic_texture_handle()`, mirroring `gpu_target_texture()`) -- necessary
because the two backends assign texture identity on different schedules:
`sdl3_gpu_renderer`'s `ImTextureID` *is*
`reinterpret_cast<ImTextureID>(SDL_GPUTexture*)`, stable from the moment the
texture is created, but `web_deferred_renderer`'s `TexID` isn't assigned
until the *next* `end_frame()`'s texture walk resolves it. A texture
created once and rewritten every frame from the moment it exists needs a
handle stable *before* that first resolution -- a plain `ImTextureID`,
`create_solid_texture()`'s own return type, doesn't work here.

`video_manager` never creates/destroys this handle itself -- it exposes a
stable, opaque, per-track storage slot, one per material channel
(`cached_gpu_texture(id, texture_channel)`/`set_cached_gpu_texture(id,
texture_channel, handle)`, `texture_channel` being `Albedo`/`Normal`/
`Depth`) plus a flat orphan-notification queue across all three
(`take_orphaned_gpu_textures()`, drained once per tick) so
`resolve_video_image()` (mirrors `resolve_material_image()`'s
albedo/normal/depth shape, via a shared `resolve_video_channel_texture()`
helper called once per channel) can create each channel's texture once,
`update_dynamic_texture()` it every call thereafter, and
`destroy_dynamic_texture()` it once its owning track is torn down --
normal/depth are skipped (left at a null `ImTextureID`, falling back to the
usual flat-normal/zero-depth placeholder) whenever `current_frame()`'s
`normal_pixels`/`depth_pixels` are null, i.e. every `channel_layout` except
`"Grid2x2"`. `video_component` takes **top precedence** in both draw loops'
existing resolution chain (`video_component` > `animated_mesh_component` >
`material_component`) -- an object's own generated texture always wins when
present, mirroring the chain's existing "highest-precedence one wins" rule.

**Scope cut.** Video only renders on a `deferred_capable_renderer` backend
(`sdl3_gpu`/`web_deferred`) -- wish's plain `sdl3`/`web` renderers have no
raw-pixel-upload hook and never will without a wish-level change
(deliberately avoided, same scope cut as the deferred renderer interface
itself). It does not (yet) special-case `video_component` in
click-to-select picking the way `animated_mesh_component` is special-cased
-- a video object falls back to mesh-footprint-only (solid) picking rather
than sampling its actual decoded alpha, a known, disclosed gap rather than
a rendering-visible one (clicking a transparent region of a video still
selects the object in the editor; the rendered scene itself is unaffected).

## Testing

`src/video/tests/test_ffmpeg_smoke.cpp` exercises the FFmpeg dependency
directly (encodes a tiny synthetic clip, decodes it back), mirroring
`test_miniaudio_smoke.cpp`'s role. `test_video_classes.cpp` covers
`video_asset`/`video_component`'s plain-data behavior (field defaults,
cloning, magic-bytes validation, play/pause/stop), mirroring
`test_audio_classes.cpp`. `test_video_manager.cpp` runs the real decode
pipeline against a generated clip: autoplay/explicit play-pause-stop
transitions, scene-eviction cleanup, and both end-of-stream behaviors (loop
keeps playing past the clip's natural duration; non-looping holds its last
frame and stops) -- all polled with a `tick_until()` helper identical in
shape to `test_audio_manager.cpp`'s, since video's decode thread is
genuinely asynchronous the same way real audio device playback is. It also
covers the `"Grid2x2"` channel layout: a dedicated test decodes a clip with
`channel_layout = "Grid2x2"_key` and asserts the resulting `frame_view` is
cropped to half the native decoded resolution and carries non-null
`normal_pixels`/`depth_pixels`, while the default `"None"` layout (covered
by the autoplay test) asserts those pointers stay null.
`test_audio_manager.cpp` covers the push-PCM extension separately: a
non-null handle, cursor `std::nullopt` for a null handle, no-op
teardown/sync on an untracked id, and pushed frames' cursor eventually
advancing once the mixer consumes them.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) -- the `component` base pattern
  `video_component` follows.
- [../03_assets/DESIGN.md](../03_assets/DESIGN.md) -- the `asset`/`asset_manager`
  pattern `video_asset` follows, and `material_asset`'s albedo/normal/depth
  channel convention this subsystem mirrors.
- [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) -- `deferred_capable_renderer`
  and the forward/deferred draw loops that resolve a video's texture.
- [../10_audio/DESIGN.md](../10_audio/DESIGN.md) -- `audio_manager`, including the
  push-PCM extension a video's audio track is played through.
