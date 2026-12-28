# 16_video — video playback (`src/video`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

`video_component` decodes a video file frame-by-frame onto its owning
object's mesh, with its audio track played back spatialized -- like an
`audio_source` -- in sync with the decoded frames, for playing pre-rendered
animations inside the rendered scene. Supports play/pause/stop, looping or
holding the last frame at end-of-stream, and transparency via a packed
color+mask video convention.

## Why Ogg Theora

Video is decoded from **Ogg Theora** files (Vorbis audio), in software, by
Xiph's reference libraries vendored as submodules: `extern/ogg` and
`extern/vorbis` (upstream CMake) and `extern/theora` (1.2.0; no upstream
CMake, so `cmake/XiphVideo.cmake` lists its `lib/` sources as the
`genie_theora` target, portable C with the x86/ARM assembly off). This is
the approach Godot takes for its built-in `VideoStreamPlayer`.

It replaced an FFmpeg backend (until 2026-12), which was a system package
(FFmpeg has no CMake build), sat behind an opt-in `GENIE_ENABLE_VIDEO` flag
that turned itself off when `pkg-config` found nothing, and was missing from
the browser build. The Xiph libraries are plain C with no other
dependencies: video is always built, on every platform, wasm included
(BSD-3, linked statically; Theora's VP3 patents were licensed royalty-free
by On2).

Accepted limitations, the same as Godot's:

- **No hardware decoding.** No GPU decodes Theora, and browsers dropped it
  (Chrome 123, Firefox 126) -- irrelevant here, since genie decodes it
  itself, in wasm too. Clips should stay modest: at most 720p, 30 fps on
  web and mobile.
- **Larger files** than VP9/AV1/H.264 at the same quality; fine for the
  short clips this feature targets.
- **`.ogv` only.** Other formats are converted once at authoring time
  (`docs/building.md`, "Video playback"); genie never runs FFmpeg.

Hardware-decoded alternatives (WebM VP9/AV1 through WebCodecs, Media
Foundation and VA-API with a software fallback; MP4/H.264) were considered
and rejected as far more work for this feature's needs.

## `video_asset` + `video_component`

`video_asset` (`src/assets/video_asset.hpp/.cpp`) is a thin `asset`
subclass with one `"path"` field, mirroring `sound_asset` exactly -- see
[../03_assets/DESIGN.md](../03_assets/DESIGN.md) for the generic asset/
`asset_manager` loading contract. `load_contents()` is cheap magic-bytes
validation only (the Ogg `"OggS"` page signature), never a real demux --
the decoder (`ogg_video_decoder`) is opened later, lazily, by whichever
decode thread actually plays the video (`video_manager`), never on
`asset_manager`'s background worker.

`video_component` (`src/scene/video_component.hpp/.cpp`) follows the
standard `component` pattern described in
[../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md); it attaches alongside a plain
`sprite_component` (which still supplies the quad/grid geometry) the same way
`animated_sprite_component` does, and needs no mesh `"image"`, since its
texture is generated at runtime from decoded frames, never resolved through
a baked atlas. Fields:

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
following `animated_sprite_component`'s/`audio_source`'s own convention;
`video_manager` owns all of it.

## `video_manager` & the AV-sync algorithm

`video_manager` (`src/video/video_manager.hpp/.cpp`, registered as
`"__GenieVideoManager"`, pimpl'd like `audio_manager`) is a per-session
singleton, taking the session's
`asset_manager` and `audio_manager` as constructor dependencies.
`tick(scene&)` walks every `video_component`, starting/stopping a decode
thread per its `"play_state"`/`"play_request_id"` (mirroring
`audio_manager`'s own "create on first playing observation" logic), and is
called once per loaded scene per frame by `update_session()`
(`src/server/session_tick.cpp`), before any `Viewport` draws that frame
(see [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md)) -- same reasoning as
`animation_manager::tick()`: this tick's chosen frame must be visible this
same frame.

**One decode thread per active track**, pulling decoded frames and audio
blocks from an `ogg_video_decoder` (below) in file order. Video frames
arrive as RGBA; audio as interleaved f32 at the stream's own sample rate
and channel count -- no resampling, since the engine's own mixer handles
arbitrary sound formats. Decoded video frames land in a small bounded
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
loop restart bumps a running `loop_pts_offset` by the end time of the
pass's last frame (its pts plus one frame duration) rather than resetting
to 0 -- so frame selection needs no special-casing at
a loop boundary, since the audio cursor is *also* monotonic (PCM keeps
flowing into the same, never-recreated `ma_sound`/ring buffer across a
loop).

**`ogg_video_decoder`** (`src/video/ogg_video_decoder.hpp/.cpp`, the only
file that includes the Xiph headers) reads the file through `genie::vfs`
(so videos inside packages play), following libtheora's
`player_example.c`: beginning-of-stream pages identify the first Theora and
first Vorbis logical stream (others are ignored), their three header
packets are parsed, then `read()` returns the next video frame or audio
block -- audio first whenever a decoded block or packet is available, then
video, reading another page when both streams are dry, so decoding follows
the file's interleaving. Theora frames (`th_decode_ycbcr_out()`) are
converted to RGBA with BT.601 limited range, cropped to the picture
rectangle (`ycbcr_to_rgba()`); their pts is `th_granule_frame()` times the
frame duration. Zero-byte "dropped" frames (`TH_DUPFRAME`) produce nothing:
the previous frame stays up. Theora has no B-frames, so no end-of-stream
flush is needed. `rewind()` seeks the reader to 0, resets the page and
stream state, reallocates the Theora decoder, restarts Vorbis
(`vorbis_synthesis_restart()`) and skips the header packets as they come
round again. Broken audio headers leave the video playing silently.

**Seeking.** Only the editor's video preview seeks; `video_component` has no
position. `ogg_video_decoder::seek()` rewinds, walks the packets to the
target and decodes the picture only from the last keyframe before it
(`TH_DECCTL_SET_GRANPOS` keeps the later timestamps right); the audio before
the target is decoded and dropped. It reads the file from its start, so its
cost grows with the position. Theora stores no duration:
`scan_duration()` counts the frames. `video_manager::set_start_time()` makes
the next `play()` of a component begin at a position: a new track, whose
clocks start there and wait for its first frame.

**End of stream.** Non-looping: the decode thread exits once the decoder
reports end of stream;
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
more robust than restarting an already-exited decode thread, given `play()`
is a rare, deliberate action rather than a hot path). Looping:
`ogg_video_decoder::rewind()`, then decoding continues uninterrupted (a
pass that produced no frame ends the track instead of spinning).

Errors (missing file, not Ogg, no Theora stream, corrupt data) are caught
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
the atlas's own albedo/normal channels (see
[../03_assets/DESIGN.md](../03_assets/DESIGN.md)) plus alpha:

- `"None"` (1x1): the whole decoded frame is color, opaque -- no split.
- `"SideBySideRightIsMask"` (1x2, split left/right, doubling width) /
  `"StackedBottomIsMask"` (1x2, split top/bottom, doubling height): one half
  is color, the other a grayscale alpha mask.
- `"Grid2x2"` (2x2, four equal quadrants, doubling both dimensions):
  top-left is color, top-right a grayscale alpha mask, bottom-left a
  tangent-space normal map; bottom-right is unused (it held depth until
  spec/28_unified_deferred_rendering removed depth maps).

Compositing happens **on the decode thread** (`composite_channels()`),
immediately after the decoder converts the native decoded frame to RGBA
and before it reaches the render-thread queue -- never on the render
thread, keeping `tick()` cheap. Each grid cell is extracted via one shared
`extract_cell()` helper; the color and mask cells (whenever a mask cell
exists) are then combined via `combine_color_and_mask()` into one real RGBA
albedo buffer -- the mask cell's red channel becomes the output alpha
channel (the mask is grayscale, so any channel works). `"Grid2x2"`'s
normal cell is copied through as its own plain RGBA buffer, unmodified: no
special encoding, since the geometry pass reads a normal texture's `.xy`
the same way for every component type. No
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
backends may assign texture identity on different schedules (the former
`web_deferred_renderer`'s `TexID` was only assigned at the *next*
`end_frame()`). A texture
created once and rewritten every frame from the moment it exists needs a
handle stable *before* that first resolution -- a plain `ImTextureID`,
`create_solid_texture()`'s own return type, doesn't work here.

`video_manager` never creates/destroys this handle itself -- it exposes a
stable, opaque, per-track storage slot, one per atlas channel
(`cached_gpu_texture(id, texture_channel)`/`set_cached_gpu_texture(id,
texture_channel, handle)`, `texture_channel` being `Albedo`/`Normal`/
`Depth`) plus a flat orphan-notification queue across all three
(`take_orphaned_gpu_textures()`, drained once per tick) so
`resolve_video_image()` (the
albedo/normal/depth shape of the mesh image path, via a shared `resolve_video_channel_texture()`
helper called once per channel) can create each channel's texture once,
`update_dynamic_texture()` it every call thereafter, and
`destroy_dynamic_texture()` it once its owning track is torn down --
normal is skipped (left at a null `ImTextureID`, falling back to the usual
flat-normal placeholder) whenever `current_frame()`'s `normal_pixels` is
null, i.e. every `channel_layout` except `"Grid2x2"`. `video_component`
takes **top precedence** in the geometry pass's resolution chain (`video_component` > the mesh's current image) -- an object's own generated texture always wins when
present, mirroring the chain's existing "highest-precedence one wins" rule.

**Scope cut.** Video only renders on a `deferred_capable_renderer` backend
(`sdl3_gpu`/`sdl3_gl`) -- wish's plain `sdl3`/`web` renderers have no
raw-pixel-upload hook and never will without a wish-level change
(deliberately avoided, same scope cut as the deferred renderer interface
itself). It does not (yet) special-case `video_component` in
click-to-select picking the way `animated_sprite_component` is special-cased
-- a video object falls back to mesh-footprint-only (solid) picking rather
than sampling its actual decoded alpha, a known, disclosed gap rather than
a rendering-visible one (clicking a transparent region of a video still
selects the object in the editor; the rendered scene itself is unaffected).

## Testing

`src/video/tests/ogv_test_clip.hpp` encodes tiny synthetic clips with
`libtheoraenc`/`libvorbisenc` (built into `genie_theora` and
`Vorbis::vorbisenc` for the tests only): a red top half, a blue bottom half
and a white column moving 4 pixels per frame, optionally with a stereo or
mono tone. `test_ogg_video_decoder.cpp` covers `ycbcr_to_rgba()` (BT.601
extremes, cropping) and the decoder: every frame decoded with its size and
pts, top-row-first colors, the Vorbis track's format and length, `rewind()`
restarting at pts 0 with identical pixels, and rejection of missing and
non-Ogg files. `test_video_classes.cpp` covers `video_asset`/
`video_component`'s plain-data behavior (field defaults, cloning, Ogg-only
magic-bytes validation, play/pause/stop), mirroring `test_audio_classes.cpp`.
`test_video_manager.cpp` runs the real decode pipeline against generated
clips: autoplay/explicit play-pause-stop transitions, scene-eviction
cleanup, both end-of-stream behaviors (loop keeps playing past the clip's
natural duration; non-looping holds its last frame and stops), a clip with
an audio track (played through `audio_manager`, finishing on the audio
clock), the `"Grid2x2"` layout (half-resolution frame with non-null
`normal_pixels`, null for `"None"`), and `decode_video_thumbnail()` on the
demo's `portal.ogv` -- all polled with a `tick_until()` helper identical in
shape to `test_audio_manager.cpp`'s, since video's decode thread is
genuinely asynchronous the same way real audio device playback is.
`test_audio_manager.cpp` covers the push-PCM extension separately: a
non-null handle, cursor `std::nullopt` for a null handle, no-op
teardown/sync on an untracked id, and pushed frames' cursor eventually
advancing once the mixer consumes them.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) -- the `component` base pattern
  `video_component` follows.
- [../03_assets/DESIGN.md](../03_assets/DESIGN.md) -- the `asset`/`asset_manager`
  pattern `video_asset` follows, and `atlas_asset`'s albedo/normal
  channel convention this subsystem mirrors.
- [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) -- `deferred_capable_renderer`
  and the geometry pass that resolves a video's texture.
- [../10_audio/DESIGN.md](../10_audio/DESIGN.md) -- `audio_manager`, including the
  push-PCM extension a video's audio track is played through.
