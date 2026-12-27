# Loading scenes

Only one scene is **active**: it is the one simulated, and the one the game
player shows. Other loaded scenes are dormant until `set_active`. Leaving a
scene releases its runtime state (script instances, physics, particles,
sounds); its objects and fields stay, and `on_start` runs again on return.

`genie.scene.load(path)` is synchronous. `load_async` reads the scene and its
assets on worker threads and uploads textures a little each frame.

## Without a loading screen

```python
import genie
from genie import Behaviour

class Gate(Behaviour):
    def on_enter(self, other):
        genie.scene.load_async('scenes/cave.scene', 'cave')

    def on_load_finished(self, info):
        if not info['error']:
            genie.scene.set_active(info['name'])
```

The current scene keeps running until you call `set_active`.

## With a loading screen

```python
genie.scene.load('scenes/loading.scene', 'loading')   # once, small
genie.scene.load_async('scenes/cave.scene', 'cave', loading_scene='loading')
```

The engine shows `loading`, then switches to `cave` when it is ready (pass
`activate=False` to wait for your own `set_active`). A failed or cancelled
load returns to the scene you came from. In the loading scene:

```python
from genie import Behaviour, vec2

class ProgressBar(Behaviour):
    def on_load_progress(self, info):
        self.object.pose.scale = vec2(info['progress'], 1.0)
```

## Reference

| Call | Notes |
|---|---|
| `genie.scene.load_async(path, name=None, loading_scene=None, activate=None, preload=None)` | `name` defaults to the current scene. `activate` defaults to True with a loading screen or over the current scene. `preload` lists assets only scripts name (spawned prefabs, ...). |
| `genie.scene.set_active(name)` | Takes effect next frame. |
| `genie.scene.unload(name)` | End of frame. The previous scene is never unloaded for you. |
| `genie.scene.previous` | The scene you came from (loading screens skipped), or `''`. |
| `on_load_started(info)`, `on_load_progress(info)`, `on_load_finished(info)` | `info`: `name`, `path`, `progress`, `stage`, `previous`, `error` (empty on success). Delivered to the active scene's scripts. |

Over RMI or MCP: `__GenieSceneLoader` `load_async`, `status`, `cancel`;
`__GenieSceneManager` `set_active`, `active`, `previous`.

## Startup loading screen

Set `"loading": {"scene": "scenes/loading.scene"}` in the project's
`"settings"` or the `--config` file; game mode shows it while the first scene
loads.

## Settings

| Key | Default | Meaning |
|---|---|---|
| `loading.budget_ms` | 4 | Render-thread time per frame for uploads. |
| `loading.workers` | hardware threads - 2 (at most 8) | Files loaded at a time, on the asset manager's threads. |

Above 64 MB of decoded images waiting for upload no further image is started;
uploading runs while others are decoded.
