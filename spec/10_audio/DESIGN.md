# 10_audio — spatial audio and music playback (`src/audio`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## Library: miniaudio

Built on [miniaudio](https://github.com/mackron/miniaudio)
(`extern/miniaudio`, genie's own submodule — genie's only third-party
dependency of its own; everything else reuses a wish target, e.g.
`stb_image`), a single-header, public-domain/MIT-0 C library. Unlike
`stb_image`, miniaudio ships a real upstream `CMakeLists.txt`, so it's
vendored via `add_subdirectory(extern/miniaudio)` rather than a hand-rolled
header-only `INTERFACE` target — this also picks up that build's own Linux
`pthread`/`m`/`dl` linking for free; `ole32`/`user32`/`winmm` are linked
explicitly for native Windows (`src/CMakeLists.txt` — see "Known
limitations" below).

Its high-level `ma_engine`/`ma_sound` API supplies everything genie needs
directly: 3D spatialization (position, direction, attenuation model,
distance range), a mixing graph with bus-style `ma_sound_group`s, built-in
WAV/MP3/FLAC decoding (see "Sound formats"), and time-based volume
fades (`ma_sound_set_fade_in_milliseconds`) applied continuously by
miniaudio's own internal mixing thread — genie's own code never manually
interpolates a fade.

**Scope.** Wired for the `sdl3`/`sdl3_gpu` renderer backends; `--renderer
web` has no audio output. `audio_manager` is constructed identically
regardless of renderer, but is never wired to a browser client's own
speakers — the device-less degradation described below happens to cover
this case too, with no renderer-specific code anywhere.

## Sound formats

Compressed sounds are decoded at runtime, as they stream, on every platform
including the browser. No codec is proprietary and none needs a system package.

| Format | Decoder |
|---|---|
| WAV, MP3, FLAC | Built into miniaudio (public domain; the MP3 patents have expired). |
| Ogg Vorbis (`.ogg`) | libvorbis/libvorbisfile (`extern/vorbis`, BSD), the video decoder's library, through miniaudio's own `miniaudio_libvorbis` backend. |

- miniaudio ships no compiled-in Vorbis decoder: it is a *custom decoding
  backend*, which `ma_engine_config` cannot pass on. `audio_manager` therefore
  creates the `ma_resource_manager` itself, configured like the one the engine
  would have made. Its `decodedSampleRate` is set after `ma_engine_init()`,
  once the device's rate is known, so sounds are still resampled while
  decoding.
- miniaudio offers every file to a custom backend first. A thin wrapper checks
  for `"OggS"` before libvorbisfile gets the file, and refuses chained Ogg
  files, whose channel count may change midway.
- `XiphVideo.cmake` is included before `extern/miniaudio`, so that
  `miniaudio_libvorbis` links genie's `vorbisfile` and not a system one.
- Not supported: Opus (free, but it would add two submodules, `opus` and
  `opusfile`, for little over Vorbis at game bitrates) and AAC/WMA
  (patent-encumbered). Convert them once when authoring
  (docs/importing.md "Sounds"); there is no import tool.

## `sound_asset` (`src/assets/sound_asset.hpp/.cpp`)

See [../03_assets/DESIGN.md](../03_assets/DESIGN.md) for the generic
`asset`/`asset_manager` contract. Field: `"path"` only. `load_contents()`
does a **cheap magic-bytes validation only** (`"RIFF"`/`"WAVE"`, an MP3
frame-sync/`"ID3"` tag, `"fLaC"`, or an Ogg page starting a Vorbis stream,
so Opus in an `.ogg` file fails to load instead of staying silent) — never a real miniaudio decode: the
real, expensive resource (an actual `ma_sound`) is created later, lazily, by
whichever thread actually plays it (`audio_manager`'s tick), never on
`asset_manager`'s background worker. Deliberately **no** `is_music`/
default-volume field: whether a given `sound_asset` is played spatially
(`audio_source`) or as background music (`audio_manager::play_music()`) is
decided purely by which API plays it, not an asset-level property — the same
clip can be used either way. Unlike `texture_asset`/`font_asset`, it holds no
resolved-handle C++ member of its own — `audio_manager` owns all live
playback state itself (see `audio_source` below).

## `audio_source` (`src/scene/audio_source.hpp/.cpp`)

A `component` (see [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) for the base
pattern every gameplay component follows). References a `sound_asset` by
lookup name (`"sound_name"`, resolved/cached via
`resolved_sound(asset_manager&)` — the same "lookup name, resolved and
cached lazily as a non-serialized C++ member" pattern
`sprite_component::resolved_atlas()` uses, never a `dynamic_ptr`).
Other fields: `"volume"`, `"loop"`, `"autoplay"`, `"attenuation_model"`
(`key_t`: `"None"`/`"Inverse"`/`"Linear"`/`"Exponential"`, default
`"Inverse"`, mapped to `ma_attenuation_model`), `"min_distance"`/
`"max_distance"` (default `1.0`/`1000.0`). No position/orientation fields —
world position comes from the owning `object`'s `world_transform()`, the
same rule every other component follows.

**Holds zero engine state.** Playback is driven entirely through two
fields: `"play_state"` (`"stopped"`/`"playing"`/`"paused"`) and
`"play_request_id"` (a monotonic counter bumped by every `play()` call),
written only by this component's own `play()`/`pause()`/`stop()` bison
methods or by `audio_manager`'s tick itself when a non-looping sound naturally
finishes (the one place a plain field write happens outside those methods).
A `play()` after `"sound_name"` changed replaces a sound that still plays; the
change alone does not. Effects that should overlap use
`genie.audio.play_sound()` (`play_ui_sound()`): one sound per call, no position.
Sounds of things that are gone at once (a shot that hits, a coin) use
`play_sound_at()`: one sound per call at a fixed place, which needs no object.
It feeds the spatial group like a source, and ends when its scene is left.
`audio_manager` — not the component — owns the map from a scene object's
stable `"id"` field to its live `ma_sound`: a live `ma_sound` is mutable,
time-varying, per-session runtime state, not a re-derivable cache the way
`sprite_component::resolved_atlas_` is for a read-only asset lookup, so it can't safely
live as a component member. Storing it on the manager instead means cloning
an object never has to think about engine state at all — the clone simply
isn't in the manager's map until it's first ticked and, if `play_state` says
so, played fresh.

## `audio_listener` (`src/scene/audio_listener.hpp/.cpp`)

Near-empty: one field, `"master_volume"`, applied to the "spatial"
`ma_sound_group` (below) so it scales every `audio_source`-driven sound at
once without affecting the independent music/crossfade bus. Like
`light_component`'s direction, "forward" (needed for stereo panning) is
derived, not stored: `audio_listener::forward(world_transform)` applies the
owning object's world transform to the canonical local vector `{0, -1}`.

**Discovery.** `audio_manager`'s tick walks the ticked scene's layers
(`for_each_layer_ordered()` + `layer::for_each_descendant()`, the same
traversal `light_component` discovery uses) looking for an
`AudioListenerComponent`; the first one found is that tick's listener. This
is a "one scene-graph component acts as a session-relevant singleton"
pattern with no other precedent in genie — `Viewport`'s camera is a plain
field on the UI element, entirely outside the scene graph. A second
`AudioListenerComponent` in the same scene is silently ignored (first found
wins, deterministically across ticks); zero listeners doesn't silence
anything — sources still play, positioned relative to the engine's own
default listener at the origin.

## `audio_manager` (`src/audio/audio_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`), registered `"__GenieAudioManager"`, reachable as
`genie::context::audio_manager`. Constructed via
`audio_manager::instantiate(asset_manager_ptr, resource_dir)` — resolving a
sound by name needs `asset_manager::load()`, and resolving its `"path"`
field to a real filesystem path needs `resource_dir`, the same way
`resolve_texture()` re-resolves `texture_asset::"path"`. Needs no
`sync_context_ptr`: its only background-thread-adjacent work is miniaudio's
own internal engine/job-queue threads, which never touch genie's bison
object tree — this makes it architecturally closer to `event_manager` than
to `asset_manager`.

Owns exactly one `ma_engine` and two `ma_sound_group`s (a "spatial" bus for
every `audio_source`, a "music" bus for `play_music`/`crossfade_to`, below)
kept as an opaque `engine_impl` behind a `unique_ptr` (pimpl) — no miniaudio
type or macro is ever named in `audio_manager.hpp`, so nothing downstream of
`genie_core` needs miniaudio visible. `audio_manager.cpp` is the sole
translation unit that includes `<miniaudio.h>`; since miniaudio links as a
real upstream-built static library, this file does **not** also define
`MINIAUDIO_IMPLEMENTATION` (that already lives inside
`extern/miniaudio/miniaudio.c`) — defining it a second time produces
duplicate-symbol link errors across every `ma_dr_wav_*`/`ma_dr_flac_*`/
`ma_dr_mp3_*` decoder symbol, so the two must stay mutually exclusive.

**Address stability.** A live `ma_sound`'s address is wired into miniaudio's
own engine node graph at `ma_sound_init_from_file()` time — relocating the
struct afterward (a move, a copy, or reallocating its owning container)
corrupts that wiring. Every live sound is therefore constructed **in
place**, directly inside its final, permanent storage: per-`audio_source`
sounds live inside `std::unordered_map<key_t, live_sound>` nodes
(node-based, so `try_emplace()` followed by
`ma_sound_init_from_file(..., &node.sound)` never relocates across a
rehash), and the music bus's current/fading-out tracks are each a
separately heap-allocated `music_slot` behind its own `std::unique_ptr` —
"handing off" the old track during a crossfade is a pointer move
(`std::move` of the `unique_ptr`), never a move of the `ma_sound` struct
itself.

**Device-less degradation.** If opening a real playback device fails,
`audio_manager` re-initializes the engine with `ma_engine_config::noDevice =
MA_TRUE` instead of throwing — mixing still runs internally (every
`ma_sound`/`ma_engine` call still succeeds), it's simply never audible. This
one mechanism is deliberately both genie's headless-CI test fixture and its
`--renderer web`/no-audio-hardware safe-no-op: `audio_manager` never
inspects which renderer is active, it just degrades automatically whenever
no real device is available.

**Per-frame tick.** `update_session()` (`src/server/session_tick.cpp`)
calls `gs.audio_manager->tick(sc)` once for every scene `scene_manager`
currently has loaded, before any `Viewport` renders — genie's only real
per-frame hook outside rendering itself. Ticking lives in `update_session()`
rather than `render_viewport_deferred()`
specifically so a scene shown by more than one `Viewport` in the same frame
is still only ticked once (see that function's doc comment). `event_manager`'s
`"scene_will_render"`/`"scene_rendered"` channels
([../08_events/DESIGN.md](../08_events/DESIGN.md)) are not a usable substitute:
nothing in the codebase actually `send()`s an event on either channel —
`render_viewport` only `dispatch()`es them (a drain point for
already-queued events, not a data-carrying event of its own), so
subscribing `audio_manager` there would never fire.

Each tick: discovers the listener (above) and pushes its
position/direction/`master_volume`; walks every `AudioSourceComponent`,
driving a `{stopped, playing, paused} x {request-id-changed}` state machine
against its own id-keyed live-sound map — creating, restarting,
pausing/resuming, or tearing down sounds as needed, and evicting any
previously-tracked id absent from this tick's fresh walk (self-healing:
requires zero cooperation from any object-removal code path elsewhere in
genie). `ma_sound_init_from_file()` is always called with
`MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM`, since it loads synchronously
by default and `tick()` runs on the shared render thread — loading any other
way would stall every session's rendering, not just the one playing the
sound.

**Music/crossfade bus.** `play_music`/`crossfade_to`/`stop_music` are bison
methods resolving the same `sound_asset` class `audio_source` uses (not a
separate asset kind), played via `MA_SOUND_FLAG_NO_SPATIALIZATION`. They and
`play_ui_sound()` load the asset themselves (`asset_manager::load()`): their
caller names a file that no component of the scene refers to, so nothing else
would. A sound that cannot be played is reported in the log. A track repeats
until another one or `stop_music()`, since that is what background music is for;
`"loop"` = false plays it once (a jingle). The save participant keeps the flag. Volume
fades are applied once, at call time, via
`ma_sound_set_fade_in_milliseconds()`; miniaudio's own mixing thread ramps
the volume continuously and sample-accurately with no further per-frame work
from genie. **API gotcha worth keeping in mind:**
`ma_sound_set_fade_in_milliseconds()` has **no** "negative `volumeBeg` means
use the current volume" special case — that shorthand only exists in the
lower-level `ma_fader_set_fade_ex()` miniaudio uses internally, so a
fade-out must read the actual current volume explicitly via
`ma_sound_get_current_fade_volume()` first. The only thing `tick()` still
has to do for an in-progress crossfade is **cleanup**: once a fading-out
track's duration has elapsed, stop and free it (`ma_sound_uninit()`), since
miniaudio does not auto-free a sound just because its volume reached zero. A
crossfade started while a previous one's fade-out is still in progress
tears down the still-fading track immediately rather than queuing it — a
deliberate simplification.

**Threading.** `tick()` always runs on the single render thread every
session's rendering shares. `play_music()`/`crossfade_to()`/`stop_music()`
may be called concurrently from a different thread (the host application is
free to call any bison method from whatever thread it chooses, since these
are ordinary in-process calls, not RMI-dispatched) — this needs no
additional locking of genie's own: miniaudio's
own "7.2. Thread Safety and Locking" section (`extern/miniaudio/miniaudio.h`)
documents that attaching/detaching/uninitializing a node (what
starting/stopping/reconfiguring a sound ultimately does) is protected by an
internal spinlock specifically so it's safe concurrently with the audio
thread's own lock-free read path — every miniaudio call `audio_manager`
makes falls into that already-thread-safe category.

### Buses

`audio_manager` mixes through a tree of miniaudio sound groups
(spec/44_game_ui/DESIGN.md section 9.5): `master` feeds the engine
endpoint; `music` (the music track, audio sources whose `"bus"` is
`Music`) and `sfx` (other audio sources, video audio, UI sounds) feed
`master`. `set_bus_volume(bus, volume)` sets a bus group's volume (0..4,
thread-safe, also an RMI/script method); the `audio.*_volume` player
settings call it. An audio source's `"bus"` is read when its sound starts.
The listener's `"master_volume"` scales both spatial groups, and the
`audio.master_volume` config/`--mute` still set the engine volume beneath
the buses.

### Asset preview

`start_preview(file)` / `pause_preview()` / `seek_preview()` / `stop_preview()`
play one file for the editor's Inspector (spec/09_editor/DESIGN.md "Asset
previews"): not spatialized and directly on the `master` bus, so the volumes of
music and effects do not change what is heard. `start_preview()` first checks
that the file decodes, because miniaudio (0.11) can hang the next stream after a
synchronous one fails to open. The free function
`read_waveform()` decodes a whole file to at most N low/high peaks for drawing.
It touches no session state, so it runs on a worker thread. The length of a
file may be unknown until its end: whenever the list is full, neighbouring peaks
are merged and later ones cover twice as much.

## Video audio (push-PCM tracks)

[../16_video/DESIGN.md](../16_video/DESIGN.md)'s `video_manager` needs a video's decoded
audio track played back spatialized, in sync with its decoded frames.
`audio_source`'s file-based `ma_sound_init_from_file()` has nothing to load
from for that case, so `audio_manager` exposes a second, parallel sound
lifecycle driven by a live PCM push stream rather than a file:
`start_video_audio()` / `push_video_audio_frames()` /
`video_audio_cursor_pcm_frames()` / `sync_video_audio()` /
`stop_video_audio()`, keyed by the owning object's stable `"id"` exactly
like `AudioSourceComponent`'s map. The separation of concerns mirrors
`audio_source`: `video_manager` reads `VideoComponent`'s fields and owns the
decision of when a track starts/stops/loops, calling `sync_video_audio()`
every tick to push position/volume/attenuation/play-state
(`set_video_audio_spatialized()` turns panning off for a video shown outside a
scene); `audio_manager`
stays unaware of `VideoComponent` and owns only the resulting miniaudio
state. Frames are pushed from the decode thread into miniaudio's own
`ma_pcm_rb` ring buffer — safe with no additional locking, since it's
lock-free for the single-producer (decode thread)/single-consumer (engine
mixer thread) case this is. Looping is intentionally never applied through
this path's data-source loop range — `video_manager` loops by re-seeking its
own decoder and continuing to push PCM into the same track. Caller contract:
`video_manager` must join/stop the decode thread owning a track's handle
*before* calling `stop_video_audio()` — the handle is dangling immediately
after.

## Wiring

`genie::context` gains `audio_manager_ptr audio_manager`;
`genie::context::attach_managers()`/`find_manager()` construct/
special-case it exactly like the other session services (`spec/05_server/DESIGN.md`).
`register_engine_classes()` registers `sound_asset`
in the asset block, `audio_source`/`audio_listener` in the component block,
and `audio_manager` in the manager block, in the same dependency order the
other registrations already establish.

## Known limitations

- **`object::clone_ptr()`'s interaction with an id-keyed live-sound map is
  unresolved.** `object` has no custom `clone_ptr()` override, so it
  inherits `cloneable_dynamic<object>::clone_ptr()`'s default, which copies
  the `"id"` field verbatim — cloning an object duplicates its stable id.
  This predates audio, but means `audio_manager`'s id-keyed live-sound map
  could in principle collide across an object and a simultaneously-loaded
  clone of it that both carry an `AudioSourceComponent`.
- **Native Windows/MSYS2 link flags are unverified.** `ole32`/`user32`/
  `winmm` are the commonly-documented requirement for miniaudio's
  WASAPI/WinMM backends on native Windows, added defensively, but this has
  only been built and tested on Linux so far.
- **Zero vs. multiple `audio_listener`s, and multiple simultaneous sessions
  each opening a real playback device,** both have a defined, non-crashing
  default behavior (above) but are product-level decisions, not purely
  technical ones — worth explicit confirmation before relying on the
  current default long-term.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — the `component` base pattern
  `audio_source`/`audio_listener` follow.
- [../03_assets/DESIGN.md](../03_assets/DESIGN.md) — the `asset`/`asset_manager`
  contract `sound_asset` follows.

## Browser (WebAssembly) build

In the browser build (spec/20_webassembly/DESIGN.md) the engine has no device
of its own. `browser_output` (`src/audio/browser_output.hpp`) opens an
`AudioContext` at the device's own sample rate, and a thread mixes
(`ma_engine_read_pcm_frames()`) into a ring buffer in the shared wasm memory,
from which an `AudioWorklet` plays on the browser's audio thread. So a slow
frame cannot interrupt the sound: miniaudio's own Web Audio device mixes in a
`ScriptProcessorNode` callback on the page's main thread, which crackled as
soon as a frame took longer than its 46 ms buffer, as on phones.

- The thread mixes 50 ms ahead. Each time the worklet still runs dry, it mixes
  25 ms further ahead, up to 200 ms (`output_pacer`).
- A sound file up to 16 MB is read into memory when it opens. Each file read is
  proxied to the main thread, and decoding a second of a stream takes many, so
  slow frames also starved the music at its source.
- miniaudio's AudioWorklet mode is not used: it needs `ASYNCIFY`, and mixes on
  the audio thread, which may not wait for a lock.
- The worklet reads the ring as raw memory; its script in `browser_output.cpp`
  and `output_ring` change together. A ring is never freed, as the worklet
  ends in its own time.
- The context and its node only exist on the browser main thread, while an
  `audio_manager` is built and destroyed on an RMI worker thread:
  `run_on_browser_main_thread()` (`src/audio/main_thread.hpp`) proxies these
  calls. The sounds are released on the calling thread: releasing a stream
  waits for miniaudio's loader thread, whose file reads are proxied to the main
  thread, which cannot serve them from inside a proxied call (it froze the page
  when a game with music quit).
- The browser keeps the context suspended until a user gesture; each click,
  touch or key press resumes it, also after the system interrupted it.
- A browser without worklets gets miniaudio's own device.

miniaudio has no null backend on Emscripten, so where there is no Web
Audio at all (the wasm unit tests under Node) the engine falls back to the
device-less mode, nothing pulls frames through the mixer, and the two tests
that need that skip.

