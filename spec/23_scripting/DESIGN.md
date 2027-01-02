# 23_scripting — sandboxed Python game scripts (`src/scripting`)

**Status:** implemented (see [PLAN.md](PLAN.md)). Sections below describe
the design as built; section 15 lists where the build differs from the
first draft and why. Script authors: [docs/scripting.md](../../docs/scripting.md).

## 1. Purpose and scope

Let game authors write gameplay logic as **script assets** attached to
scene objects, Unity `MonoBehaviour`-style: a script is a Python class
that receives engine events (`on_start`, `on_tick`, `on_enter`,
`on_exit`, `on_collide`, `on_click`, ...) and changes the game state
through a `genie` API (move, play, spawn, `load_scene`, ...). Scripts reach
engine objects through **bison reflection**: every scriptable field and
method of a component, object or manager shows up in Python automatically,
the same way bison's and wish's Python bindings wrap a `bison::dynamic`
(`extern/wish/extern/bison/bindings/python/bison/dynamic.py`'s
`__getattr__`: hash the name, look up a field or method, convert). No
per-class binding code is written.

Hard requirements this design answers:

- **Runs in WebAssembly.** The interpreter compiles with Emscripten into the
  same `genie.html` bundle as the rest of the engine
  (`spec/20_webassembly/DESIGN.md`).
- **Sandboxed.** A script can import only genie-approved modules and other
  script assets. It cannot open files, open sockets, load native code or
  read the host environment. All disk, network and game-state access goes
  through the `genie` API, which itself goes through the session sandbox
  (`file_service`, `asset_manager`).
- **Same architecture as every other subsystem.** Scripts are assets, like
  atlases and textures (`spec/03_assets/DESIGN.md`). A component attaches
  them to an object and holds only data. A per-session manager owns the
  live state and ticks it (`spec/01_core_architecture/DESIGN.md`'s
  "Managers").

Builds on: `spec/01_core_architecture/DESIGN.md` (architectural decisions,
"every public capability is a bison field or method"),
`spec/04_scene_graph/DESIGN.md` (components, objects, ref params),
`spec/08_events/DESIGN.md` (channels), `spec/11_physics/DESIGN.md`
(trigger and collision events), `spec/15_coroutines/DESIGN.md` (the yield
semantics scripts reuse), `spec/21_editor_ux/DESIGN.md` section 11 (play
mode), and `spec/20_webassembly/DESIGN.md` (threading, main-thread render
loop).

**Out of scope for this project:** a script debugger (breakpoints,
stepping), static type checking, network access from scripts (the gate is
designed in section 9.4, but no host is allowed by default), multiplayer
replication of script state, and scripts that run in edit mode (Unity's
`[ExecuteInEditMode]`).

## 2. Unity reference model and how genie maps it

| Unity | genie |
|---|---|
| `MonoScript` asset (`.cs`) | `script_asset` (`.py`), loaded by `asset_manager` |
| `MonoBehaviour` subclass | Python class deriving from `genie.Behaviour` |
| Adding a script to a GameObject | A `ScriptComponent` slot on an `object` |
| Several scripts on one GameObject | Several slots in one `ScriptComponent` (section 6) |
| `[SerializeField] public float speed = 5;` | `speed: float = 5.0` class annotation, saved in the slot's `params` |
| `Awake`/`Start`/`Update`/`LateUpdate` | `on_create`/`on_start`/`on_tick`/`on_late_tick` |
| `OnEnable`/`OnDisable`/`OnDestroy` | `on_enable`/`on_disable`/`on_destroy` |
| `OnTriggerEnter2D`/`Exit2D` | `on_enter(other)`/`on_exit(other)` |
| `OnCollisionEnter2D`/`Exit2D` | `on_collide(other)` or `on_contact(contact)`/`on_collide_end(other)` |
| `OnMouseDown` | `on_click(event)` |
| `StartCoroutine` + `yield return new WaitForSeconds(1)` | `self.start(gen())` + `yield genie.wait_seconds(1)` |
| `GetComponent<Rigidbody2D>()` | `self.object.rigidbody` or `self.object.get_component("RigidbodyComponent")` |
| `SendMessage("Hit", 10)` | `genie.send(target, "hit", amount=10)` → `on_message`/`hit` |
| `SceneManager.LoadScene` | `genie.scene.load("levels/2.scene")` |
| `Instantiate(prefab)` / `Destroy(go)` | `genie.scene.instantiate("x.prefab", ...)` (spec/24_prefabs) or `genie.scene.spawn(template, ...)` / `genie.scene.destroy(obj)` |
| `PlayerPrefs` | `genie.storage` (section 9.3) |

Two Unity behaviors are deliberately kept: scripts run only in play mode,
and script instance state is not saved. Only the declared parameters
(`params`) persist with the scene, as Unity's serialized fields do.

## 3. Choosing the script engine

### 3.1 Candidates

| Engine | Language | WASM | Sandboxing | Embedding | Verdict |
|---|---|---|---|---|---|
| **PocketPy v2** (`pocketpy/pocketpy`, MIT) | Python 3.x subset | Emscripten is an officially tested platform | No dependencies beyond the C standard library. `PK_ENABLE_OS=0` build flag, a `py_callbacks()->importfile`/`lazyimport` import hook, and `py_watchdog_begin(ms)`/`py_watchdog_end()` CPU timeout (`PK_ENABLE_WATCHDOG=1`) | C11 amalgamation (`pocketpy.c`/`.h`). Native types via `py_newtype`, userdata via `py_newobject`, attribute hooks via `py_tphookattributes`. Generators supported. Up to 16 VMs per process (`py_switchvm`) | **Recommended** |
| MicroPython (MIT) | Python 3 subset | Official `webassembly` port (used by PyScript) | Good: modules and VFS are chosen at build time | Port-based build (`mpconfigport.h`, its own make system). Interpreter state is process-global (`MP_STATE_*`), so there is one interpreter per process, not one per session | Viable fallback for a single-session player. Poor fit for a multi-session server |
| CPython / Pyodide | Full Python | Yes (Pyodide, ~10 MB+) | **Not sandboxable in-process.** Introspection (`__subclasses__`, frame objects, `ctypes`) defeats any allowlist. Documented by CPython itself | Heavy. Global interpreter state | Rejected |
| RustPython | Python 3 | Yes | Feature flags can drop `os`/`socket` | Rust toolchain in the C++ build, large binary, slower than PocketPy | Rejected (toolchain cost) |
| Luau (Roblox, MIT) | Lua dialect | Yes | Best in class: designed for untrusted code, with interrupt callbacks and a sandboxed stdlib | C++, small and fast | Strongest non-Python option. Kept as the documented fallback (section 3.3) |
| QuickJS | JavaScript | Yes | Good (no I/O unless added) | C, small | Not Python. Not pursued |

### 3.2 Recommendation: PocketPy v2

PocketPy (pinned at v2.2.0) is built for exactly this case: "a Lua
alternative for game scripting". Embedders include godot-pocketpy, TIC-80 and the crescent 2D
engine. It is the only Python option that has all four of the following:

1. **WASM with no extra work.** Plain C11, no threads required
   (`PK_ENABLE_THREADS=0`), already tested under Emscripten. It drops into
   the existing `cmake --preset wasm` build like Box2D did.
2. **Small trusted surface.** There is no `os`, `sys.modules` mutation,
   `ctypes` or filesystem unless enabled. The few risky built-ins it does
   ship (section 5.2) are removed by name at VM creation, and a snapshot
   test catches any new one on upgrade.
3. **A reflection-friendly C API.** `py_tphookattributes()` installs
   `getattribute`/`setattribute` hooks on a native type. That is the C
   equivalent of bison's Python `Dynamic.__getattr__`, and it is all the
   bison bridge needs (section 7).
4. **Per-session isolation.** Several VMs per process (`py_switchvm`,
   indices 0-15, `py_setvmctx` for per-VM user data) give each genie
   session its own interpreter.

PocketPy's Python dialect differs from CPython in places (no full stdlib,
some semantics simplified). Script authors write "game Python", not
"pip Python". That is acceptable, and it is the point: there is no stdlib
surface to sandbox. PocketPy ships `vmath` (`vec2`, `vec3`, `color32`,
...), so genie's vector fields map onto native vector types (section 7.3).

### 3.3 Containing the choice

The interpreter is wrapped behind one internal C++ boundary,
`script_vm` (`src/scripting/script_vm.hpp`): create/destroy, run or
compile source, and the `entry` guard that holds the deadline. Its header
exposes no PocketPy type. `pocketpy.h` is included only by the scripting
sources (`script_vm.cpp`, `script_bridge.*`, `script_runtime.cpp`,
`pocketpy_sandbox.c`, `pocketpy_alloc.cpp`); `script_manager`,
`script_runtime.hpp` and the rest of the engine never see it. This is not a plugin interface (one implementation ships).
It exists so that replacing the interpreter (with Luau, say, if PocketPy's
safety or performance falls short) touches two files and the API stubs,
not the managers. Script assets carry a `language` field (`"python"`
today) for the same reason.

## 4. Architecture overview

```
 script_asset (.py source)          ScriptComponent (on an object)
   loaded by asset_manager            slots: [{script, class_name, params, enabled}]
            \                                 /
             \                               /
              v                             v
        script_manager  (per session, "__GenieScriptManager")
          |- script_vm (one PocketPy VM per session)
          |    |- module "genie"   (API surface, section 9)
          |    |- one module per loaded script_asset
          |- instances: (scene, object id, slot) -> live Python Behaviour
          |- event routes: event_manager channel -> Behaviour method
          |- coroutines: Python generators driven via coroutine_manager
          `- bison bridge: Python proxy <-> bison::dynamic (reflection)
```

- **`script_asset`** holds source text only. Compiling needs the VM, which
  lives on the render thread (section 10), so compilation happens in
  `script_manager`, not in `load_contents()`.
- **`ScriptComponent`** holds only data, per genie's "components hold only
  data, never live subsystem state" rule.
- **`script_manager`** owns every live Python object. It is the only code
  that calls into the VM.

## 5. Sandbox and security model

**Threat model.** Script assets may be untrusted: downloaded levels, mods,
user-generated content, or scripts an AI agent wrote through the MCP server
(`spec/22_mcp_server/DESIGN.md`). A script must not read or write outside
the session sandbox, reach the network, load native code, read process
memory, or reach engine capabilities not marked scriptable. A script also
must not freeze the frame forever or exhaust memory without being stopped.

**Not defended against:** memory-safety bugs inside PocketPy itself (a C
interpreter). This is mitigated by fuzzing (PLAN step 2), by pinning
versions, and, in the browser build, by the browser's own wasm sandbox.
Timing side channels are also not defended against. Denial of service is
bounded only at watchdog granularity.

Defense in depth, six layers. Each layer has its own tests
(`src/scripting/tests/sandbox/`):

### 5.1 Layer 1: build configuration

`extern/pocketpy` is compiled by genie's own `genie_pocketpy` target (not
PocketPy's CMakeLists, which sets directory-wide flags) with
`PK_ENABLE_OS=0`, `PK_ENABLE_DLL=0`, `PK_ENABLE_THREADS=0`,
`PK_ENABLE_WATCHDOG=1` and `NDEBUG`, and with
`src/scripting/pocketpy_hooks.h` force-included into every PocketPy source.

**Audit of `PK_ENABLE_OS=0` (v2.2.0):** it removes the `os` and `io`
modules, the filesystem default import loader, the debugger's socket
server and `conio`'s terminal input. It does **not** remove `sys`
(`setrecursionlimit` could raise the recursion limit past the C stack),
`time` (`sleep` blocks), `stdc` (raw memory read/write by address),
`pickle`, `pkpy` (watchdog off switch) or `gc`, and `type.__subclasses__()`
can still reach `stdc`'s types. The scrub (5.2) handles all of these.

**Hooks header.** PocketPy v2.2.0 has no allocator callbacks, but its
`PK_MALLOC`/`PK_REALLOC`/`PK_FREE` macros are overridable: the hooks header
routes them through a per-VM accounting allocator (`pocketpy_alloc.cpp`,
5.5). It also redirects `clock()`: the watchdog compares `clock()` (process
CPU time over every thread, and a 32-bit `clock_t` on wasm32 that wraps
after ~36 minutes) against its deadline, so `clock` becomes
`genie_pk_clock()`, a monotonic wall clock reset at each VM entry. The
watchdog asks after every bytecode, and in a browser the time costs more than
the bytecode: the real clock is read every 256th time. So a script goes on for
up to 255 bytecodes after its time is over, which a limit of seconds, there to
end endless loops, does not notice.

### 5.2 Layer 2: VM scrub at creation

After `py_initialize`/`py_switchvm` and before any script runs,
`script_vm` enforces **allowlists**, not denylists:

- **Built-ins allowlist.** Pure-computation built-ins are kept (`len`,
  `range`, `min`, `max`, `abs`, `isinstance`, `print` (rebound to the
  genie log, section 9.1), the standard types and exceptions). These are
  removed: `exec`, `eval`, `compile`, `input`, `globals`, `locals`, `exit`,
  `help`, `id`, and any built-in not on the list (`open` does not exist
  with `PK_ENABLE_OS=0`). `__import__` is kept: PocketPy's own `dir()`
  calls it, and it goes through the same hooked importer as the `import`
  statement, so it reaches nothing new.
- **Module allowlist.** These may be imported: `genie` (section 9), `math`,
  `random`, `vmath`, `json` (pure text in, value out), `collections`,
  `functools`, `itertools`, `typing`, `dataclasses`, `enum`, `bisect`,
  `heapq`, `operator`, `easing`, `base64`, `cmath`, `unicodedata` and
  `array2d`. `time` is **not** allowed (`time.sleep` blocks the frame);
  scripts use `genie.time`. Everything else is scrubbed: `stdc`
  (ctypes-like raw memory access), `pickle`, `pkpy` (watchdog and profiler
  controls), `gc`, `sys`, `dis`, `inspect`, `traceback`, `importlib`,
  `picoterm` and `datetime`.
- **How the scrub works.** PocketPy has no API to unregister a module, and
  the `import` statement checks the module table before any hook. So the
  scrub (`pocketpy_sandbox.c`, using PocketPy's internal VM structures)
  clears the dict of every non-allowlisted module (importing it yields an
  empty module), pre-registers denied embedded libraries as empty modules,
  clears the type dict of every type a denied module defines plus the
  `stdc` types (marking them final), and deletes `type.__subclasses__`.
- **Snapshot test.** `Sandbox.SurfaceMatchesSnapshot` lists every built-in and
  importable module of a fresh scrubbed VM and compares the result against
  a checked-in list. Any PocketPy upgrade that adds a module or built-in
  fails this test until someone reviews it and adds it to an allowlist.

### 5.3 Layer 3: import hook

`py_callbacks()->lazyimport` returns only allowlisted native modules.
`py_callbacks()->importfile` resolves a module path to a **script asset
only**: `import enemies.common` → `asset_manager::find/load(
"scripts/enemies/common.py", "ScriptAsset")`, under the session sandbox's
`file_service::resolve_path()` rules. There is no `sys.path`, no relative
filesystem lookup, and no `.so`/`.pyd`. A package `scripts` is probed as
`scripts.__init__` and exists when `scripts/__init__.py` does or
`scripts/` is a directory. A missing or denied import raises `ImportError`.

### 5.4 Layer 4: the bridge is deny-by-default

Scripts never hold a raw pointer, a `shared_ptr` or an RMI id. They hold
proxies that wrap a `std::weak_ptr<bison::dynamic>` (section 7.1), and
proxies expose only scriptable members (section 7.4). Writes are
type-checked against the existing field and cannot add fields.

### 5.5 Layer 5: resource limits

All limits are configurable via `genie::config` (`scripting.*`). Defaults:

| Limit | Default | Mechanism | On breach |
|---|---|---|---|
| Time of one VM entry: a callback, or loading a script with its imports | `scripting.stuck_ms = 2000`, 5000 in the browser; `callback_ms` if that is set higher | `py_watchdog_begin(ms)` around every VM entry, plus a trace hook that re-arms it on every new source line once the deadline passed (PocketPy's watchdog fires once, so a caught `TimeoutError` would otherwise keep running) | `TimeoutError` → that slot is **faulted** (section 8.4). The second instance of a class that gets stuck faults all of them, and new ones until the script is reloaded or play restarts: each would hold up the game as long again. While loading: the script does not load |
| Call depth | PocketPy `RecursionError` (`PK_VM_STACK_SIZE`) | Built in | Slot faulted |
| Session heap | `scripting.heap_mb = 64` | The `PK_MALLOC` override counts bytes per VM (each block records the VM that allocated it) | The allocation that crosses the cap arms the watchdog, so the running script stops at its next bytecode; every script of the session is faulted, then GC |
| Live coroutines per instance | 64 | `script_manager` counter | `RuntimeError` at `start()` |
| Subscriptions per instance | 64 | counter | `RuntimeError` |
| Source size per asset | 1 MiB | `script_asset::load_contents()` | Asset `failed` |

**Budgets are not limits.** `scripting.callback_ms = 20` per VM entry and
`scripting.frame_ms = 50` for all entries of a frame say what scripts should take
for a smooth picture. `genie.time.left` counts them down (the smaller of the two),
so long work can pace itself. Running over them has no consequence but a warning,
at most one in ten seconds: every script still runs, in full.

They used to be the limits as well, and the two purposes contradict each other. A
limit that keeps the picture smooth is a few milliseconds; on a busy computer,
in a browser tab or while the machine bakes assets, any blameless script can
exceed that. Being stopped is for good, so the punishment was out of proportion,
and the frame's limit hit whoever ran last, not who used the time up. Only an
endless loop has to be stopped, and it can be told apart by waiting much longer
than any pause of the computer lasts. An entry's limit therefore does not
depend on what other scripts took. Leaving out the remaining scripts of a slow
frame is no alternative: it would always be the same ones, and game logic that
misses an event or a tick is broken, not slow.

Both measure real time, not the processor time of the script's thread.

**Garbage collection.** PocketPy collects by itself only after 20,000 to
160,000 new objects. For an ordinary game that is minutes of garbage, and dead
`genie.Ref`s keep native memory that the session heap does not count. So
`late_tick()` ends with `script_vm::step_garbage_collection()`, which starts a
collection once the heap has grown by half of what survived the last one, at
least 1 MB (`spec/69_memory_management/REPORT.md`).

A collection is spread over frames. Its first frame marks the live objects,
in one go. The next ones free the rest, for about 0.5 ms each, and object
allocations free some as well. `src/scripting/pocketpy_heap.c` implements this
in place of PocketPy's `heap.c` and `objectpool.c`, which it includes, so the
submodule stays unmodified; check it when PocketPy is upgraded.

- *Only the freeing is spread.* An unreachable object cannot come back, so
  nothing else has to know about it. Spreading the mark needs a write barrier
  wherever PocketPy stores a reference; one that is missed frees a live
  object. The mark's cost follows the live script data (some 0.1 ms for a
  2 MB heap, 2 ms for 20 MB).
- *Everything the mark reads must be initialized.* PocketPy leaves two fields of
  a traceback entry unset, so an exception alive during a collection could
  crash genie. `src/scripting/pocketpy_exception.c` replaces `PyException.c`
  in the same way and clears them.
- *Unswept arenas are taken out of their pool*, so a new object never shares
  one with garbage and marks stay unambiguous.
- *Past half of the heap cap the rest is freed at once*: garbage counts
  towards the cap, and crossing it faults every script.
- PocketPy's own trigger still marks inside a script that creates very many
  objects in one frame, after freeing what the previous collection left.

The performance panel shows the time as "Script garbage collection".

The heap cap cannot fail an allocation: PocketPy has no failure path, and
returning `NULL` would crash. It stops the script right after the
allocation that crossed the cap. A *single* huge allocation (`[0] *
10**9`) is therefore still attempted; bounding single allocations needs a
PocketPy change and is a known limitation (section 14).

The limits stop runaway scripts, so slow engine work a script asks for once
does not count: bindings wrap it in `script_vm::limits_pause`, which stops the
watchdog and both budgets meanwhile. Used by
`genie.multiplayer.host()` (reads the scene's file) and `connect()` (may look
a name up). A bison method gets the same with the attribute `ScriptUntimed`:
`play_music()` and `crossfade_to()` open the sound's file.

### 5.6 Layer 6: all I/O through genie

Every side effect a script can cause is a bison method on an engine object
marked scriptable, or a `genie` API function built on one: file reads
through `asset_manager`, save data through `genie.storage`, network
through `genie.net` (section 9.4). Each is already subject to the session
sandbox. The scripting layer adds no I/O path of its own.

## 6. `script_asset` and `ScriptComponent`

### 6.1 `script_asset` (`src/assets/script_asset.hpp/.cpp`)

Registered `"ScriptAsset"` (parent `"Asset"`). Fields: `path`,
`language` (`key_t`, `"python"`). The C++-only member `source_` holds the
UTF-8 text. `load_contents()` reads the file (at most 1 MiB), validates
UTF-8, and stores the text. It does **not** compile, because compiling
needs the VM, which is bound to the render thread. Asset reloads
(`asset_manager` reload, or the Assets panel's rebuild) bump a
`revision` counter that `script_manager` watches for hot reload
(section 8.5).

Build-time check: a new `"script"` toolchain (`src/toolchains/`,
`spec/13_asset_toolchains/DESIGN.md`) copies `assets/**/*.py` into
`resources/` and compiles each file with a native PocketPy VM, so syntax
errors fail the build with `file:line`. The engine still compiles from
source at runtime. Shipping bytecode is a later option (`py_execo`) and is
not needed.

### 6.2 `ScriptComponent` (`src/scene/script_component.hpp/.cpp`)

Registered `"ScriptComponent"`. An object's `"components"` field is a map
keyed by component class name (`spec/04_scene_graph/DESIGN.md`), so an
object holds at most one component per class. Unity's "several scripts
per object" is therefore modeled as **slots inside one component**:

```
ScriptComponent
  slots: [            # ordered array of nested dynamics, run in this order
    { script:     "scripts/player.py",   # asset path, a lookup name, never a dynamic_ptr
      class_name: "Player",              # optional; default: the module's only Behaviour subclass
      enabled:    true,
      params:     { speed: 5.0, jump_sound: "sfx/jump.wav" } },  # declared params, persisted
    { script: "scripts/hurtbox.py", ... }
  ]
```

Bison methods (all scriptable, all reachable over RMI):
`add_slot(script, class_name)`, `remove_slot(index)`, `slot_count()`,
`set_enabled(index, bool)`, `set_param(index, name, value)`. There is no
count field: slots are the consecutive non-null entries `"0"`, `"1"`, ...,
so the editor commits any slot edit as one undoable replace of `"slots"`
(`clone_slots()`). Asset
references follow the "lookup name, never a pointer" rule from
`spec/04_scene_graph/DESIGN.md`. The component holds **no** Python state.
Live instances are owned by `script_manager`, keyed by
(scene name, object id, slot index), like every other manager's
per-object state keyed off `object::id()`.

### 6.3 Script shape

```python
import genie
from genie import Behaviour, vec2

class Door(Behaviour):
    # Declared parameters: shown in the Inspector, saved in slot.params.
    open_offset: vec2 = vec2(0, 64)
    open_time: float = 0.5
    sound: genie.SoundRef = genie.SoundRef("sfx/door.wav")  # asset param: a path string on the instance

    def on_start(self):
        self.closed_pos = self.object.pose.position   # instance state: not persisted
        self.is_open = False

    def on_enter(self, other):                       # from this object's TriggerComponent
        if other.has_tag("player") and not self.is_open:
            self.is_open = True
            genie.audio.play(self.sound, at=self.object)
            self.start(self.slide(self.closed_pos + self.open_offset))

    def on_exit(self, other):
        if other.has_tag("player"):
            self.is_open = False
            self.start(self.slide(self.closed_pos))

    def slide(self, target):                         # a coroutine: a generator
        start = self.object.pose.position
        t = 0.0
        while t < 1.0:
            t = min(1.0, t + genie.time.dt / self.open_time)
            self.object.pose.position = start.lerp(target, t)
            yield genie.next_frame()
```

**Parameter schema.** On compile, `script_manager` reads the class's
`__annotations__` and defaults and builds a bison schema `dynamic` for each
param: name, kind (`float`, `int`, `bool`, `str`, `vec2`, `vec3`, or an
asset kind for `SoundRef`/`SceneRef`/`ScriptRef`/`AssetRef`),
default and `DisplayName`. A parameter is a class annotation **with** a
default value; the kind comes from the default. PocketPy cannot subclass
`str`, so the asset-ref types are small marker classes; on the instance the
parameter is the plain path string. Scripts are compiled when first
needed, so an Inspector query triggers a compile if necessary. The schema
is exposed as the bison method `script_manager.param_schema(script,
class_name)`, which the Inspector uses (section 11). On instance creation,
the defaults are overlaid with the slot's `params`. Unknown saved params
are kept (a renamed param is not destroyed) but ignored, and logged once.

**Parameter attributes.** `speed: float = Param(70.0, 'Walk Speed',
range=(0, 500))` attaches bison attributes to the schema field: `DisplayName`,
`Description`, `Category`, `Range`, `Step`, `Enum`, `ColorField`,
`Multiline`, `Angle`, `Hidden` (arguments: `docs/scripting.md`). Every
parameter also gets an `Order`, its declaration index with base classes
first, since a bison object iterates in key-hash order.

- A marker default, like `NetVar` and `Saved`: PocketPy keeps annotations as
  unevaluated text and the sandbox has no `eval`, so `Annotated[...]` cannot
  carry attributes, and a class decorator would repeat each name.
- Before the schema is read, each `Param` on the class is replaced by its
  default, so scripts, `script_state` and hot reload see the same plain class
  attribute as for an undecorated parameter.
- `genie_module.py` validates the arguments against the parameter's kind. A
  wrong one is a declaration error: the slot's state is `compile_error`.
- An `Enum` on a `str` parameter lists the allowed strings; its integer
  values are only indices. The scene always stores the parameter's own type.

## 7. The bison bridge (reflection exposure)

This is the core of the design. It is a direct analogue of bison's Python
binding (`Dynamic.__getattr__` → `bison_get_field_attributes` /
`bison_get_method_attributes` → convert), but in-process: no C ABI, no
ctypes, no copying of whole objects.

### 7.1 Proxy type and lifetime

One native PocketPy type, `genie.Ref` (`py_newtype`), whose userdata is
one of three kinds:

```cpp
struct script_ref {
  enum class kind { strong, object, component } k;
  dynamic_ptr strong;          // managers, assets, method results, nested data
  std::uint32_t object_id;     // object / component: resolved on every access
  key_t component_class;       // component: which component of that object
};
```

- **Objects by id, not by pointer.** A script holding `self.enemy` must not
  keep a destroyed object alive (a leak, and a "ghost" still in physics).
  Scene lookups also hand out non-owning views, so a `weak_ptr` would
  expire at once. An object (or component) reference therefore stores the
  object's `"id"` and is re-resolved on every access through the runtime's
  id map, rebuilt each tick from the scene tree. This mirrors
  `event_manager`'s rule of identifying by id (`spec/08_events/DESIGN.md`).
  A scene reloaded with the same ids (play-mode Stop) rebinds naturally.
- **Components through their owner.** Aliases and `get_component()` build
  the component reference from the owning object's id, never from the
  component's own owner back-pointer, which a cloned subtree shares with
  its original until relinked.
- **A destroyed target behaves like Unity's destroyed object.** Every
  access raises `genie.DeadRefError`. `bool(ref)` is `False`, so the
  idiom `if self.enemy:` works. `ref == None` stays `False`; scripts use
  truthiness.
- **Identity.** Proxies are not cached, so `a is b` is not guaranteed for
  the same object; `==` and `hash()` compare the target (object id, or
  pointer for strong references), so equality and use as dict keys work.
- **Class-specific Python subclasses are not generated.** Every engine
  object is a `genie.Ref`. `type(ref).__name__` gives `"Ref"`, and
  `ref.class_name` gives the bison class (`"PoseComponent"`).
  `isinstance` checks use `ref.is_a("Component")`, which walks bison's
  class chain.

### 7.2 Attribute resolution

`py_tphookattributes(Ref, getattribute, setattribute, ...)`:

**`getattribute(name)`**, in this order:
1. Built-in proxy members (`class_name`, `is_a()`, `object_id`, `alive`,
   `members()`, `get_component()`). The hook is PocketPy's `__getattr__`
   fallback, so these normal members win.
2. `h = bison::hash(name)` (runtime FNV-1a, identical to `"name"_key`),
   memoized per interned PocketPy name.
3. `findField(h)`, through the class chain → scriptable? → convert the
   field to Python (7.3).
4. `findMethod(h)` → scriptable? → return a bound callable (7.5).
5. **Component aliases** on objects: a component class may carry a
   `ScriptAlias("pose")` class attribute. `obj.pose` is then
   `obj.find_component("PoseComponent")`. Aliases are declared once on
   the component's prototype (`pose`, `sprite`, `rigidbody`,
   `trigger`, `audio`, `anim`, `text`, `camera`, `light`, `particles`,
   `path`, `scripts`, ...), so no list lives in the bridge.
6. Otherwise `AttributeError` with the class name and the closest
   scriptable member name.

**`setattribute(name, value)`**: resolves the name to a field (step 3 rules
only). A method or unknown name raises `AttributeError`; **scripts cannot
add fields to engine objects**. The value is converted against the
field's *current* variant type (7.3), and a mismatch raises `TypeError`.
If the field carries a `ScriptSetter("set_position")` attribute, the write
is routed through that bison method instead of the raw field write. That
matters because `pose_component`'s `position`/`rotation`/`scale` must go
through their setters to mark the culling quad-tree dirty
(`spec/04_scene_graph/DESIGN.md`). A raw field write would silently break
culling. `sprite_component.image` → `set_image` and
similar "name-setting setters" are tagged the same way.

**`ref.members()`** lists scriptable fields and methods (PocketPy's `dir()`
reads `__dict__`, which a native proxy has none of). Names come from
`bison::lookup_registered_key_name()`; every engine field and method is
registered with `_rkey`, so all appear. Names that scripts create (dict
keys and keyword arguments passed to the engine) are registered too, up to
a fixed process-wide budget, so they survive the round trip.

### 7.3 Value conversion

| bison field type | Python |
|---|---|
| `std::monostate` | `None` |
| `bool` / `int32_t` / `float` | `bool` / `int` (range-checked on write) / `float` |
| `std::string` | `str` |
| `key_t` / `hash_t` | `str` when a registered name exists, else `int`. On write, accepts `str` (hashed) or `int`, as `key_param()` does |
| `std::vector<float>` of size 2/3/4 tagged as a vector field (`spec/02_math/DESIGN.md`) | `vmath.vec2`/`vec3`/`color` (a copy; write back by assignment) |
| other `std::vector<float/int32_t/bool/uint8_t>` | a `list` copy (bytes for `uint8_t`) |
| `dynamic_ptr` to a registered engine class | `genie.Ref` (7.1) |
| `dynamic_ptr` to a plain/anonymous `dynamic` | `genie.Ref` too. Its fields are all scriptable when its owner's field is (e.g. `slot.params`) |
| an object's `children`, `parent` | a new `list` of `genie.Ref` in the Hierarchy's order; the parent's `genie.Ref` or `None`. `find_child(name)` looks through every level. The structure changes through `genie.scene` |

Reads return copies of value types. `obj.pose.position.x = 3` therefore
does **not** write through, the same as for a Unity `Vector2` struct. The
documented idiom is `p = obj.pose.position; p.x = 3; obj.pose.position = p`.
The section 6.3 example uses whole-vector assignment. This matches
genie's own single-vector-field rule and keeps the bridge free of
write-through proxy objects.

### 7.4 What is scriptable: two genie attributes

Deny-by-default, using genie-side bison attributes defined like the
existing `ShaderParam`/`ShaderTexture` (`src/assets/shader_asset.hpp`) in
`src/scripting/script_attributes.hpp`:

- **`Scriptable`** on a **class** exposes every field and method of the
  class and its subclasses. Inheritance follows bison's class chain:
  `Component` and `Object` carry it, so every current and future component
  and object subclass is exposed automatically. `Scene` and `Layer` carry
  it as well. **On a single method or field**, it exposes only that
  member. Managers are opted in member by member, so a script reaches
  `audio_manager.play_music` but never `editor_manager` or
  `asset_manager.unload`.
- **`ScriptHidden`** on a field or method withdraws it from an otherwise
  scriptable class (e.g. `object."id"` is read through the `id` proxy
  member instead, and internal bookkeeping fields stay hidden). Fields
  already tagged `Hidden` for the Inspector are *not* automatically hidden
  from scripts. The two concerns are independent.
- **`ScriptReadOnly`** on a field allows reads and makes writes raise
  `AttributeError`.

The check is one attribute lookup per (class, member) pair, cached in the
bridge's per-class member table. The table is built lazily on first
access, keyed by `hash_t`, and invalidated never (bison classes are
registered once at startup).

### 7.5 Method calls

A bison method is `dynamic(dynamic& self, const dynamic& params)`. The
bound callable maps Python arguments to `params`:

- **Keyword arguments** become `params[hash(name)]`, converted per 7.3. A
  `genie.Ref` argument is passed as the live object
  (`resolve_ref_param()` already accepts in-process objects,
  `spec/05_server/DESIGN.md` "Object references over RMI"), so methods like
  `Object.add_child` work unchanged.
- **Positional arguments** are mapped in the order of the method's
  `ScriptArgs` attribute (`{"x:float", "y:float"}`), whose optional type
  suffixes (`float`, `int`, `str`, `key`) also coerce keyword arguments:
  bison methods read their parameters with strict types, so a script's
  `1` must arrive as `1.0f` where a float is expected. Without
  `ScriptArgs`, a positional call raises `TypeError` and scripts pass
  floats explicitly.
- **Result.** Empty → `None`. A ref result (`set_ref_result()`) →
  `genie.Ref`. If `outputSpec()` declares exactly one field, or the result
  holds exactly one field, it is unwrapped to that value. Otherwise the
  result becomes a `genie.Ref` over the result `dynamic`. Its field
  `object_id`, as a ray cast has, reads as the same int as `obj.id`, and
  `result.object` is that object.
- **Errors.** A `std::exception` thrown by the method becomes a Python
  `RuntimeError(what())`. The bridge catches everything at this boundary,
  exactly as the C ABI does ("at C ABI boundaries, catch all exceptions").

### 7.6 Script objects are bison-visible too

The reverse direction matters for "every public capability is a bison field
or method". `script_manager.call_script(object, slot, method, params)` and
`get_script_state(object, slot)` are bison methods, so a `genie::client`,
or the MCP server can
poke and inspect script state with no Python on their side. The state is the
instance's public `bool`/`int`/`float`/`str` attributes, read when asked for
under the runtime's lock, so never in the middle of a tick. (Copying them for
every instance at the end of every tick was the largest script cost of a game
with many scripts.)

## 8. `script_manager` (`src/scripting/script_manager.hpp/.cpp`)

Per-session singleton, registered `"__GenieScriptManager"`, reachable as
`genie::context::script_manager`. It is created and special-cased in
`context::attach_managers()`/`find_manager()` like every other manager
(`spec/05_server/DESIGN.md`).

### 8.1 Instance lifecycle

`tick()` reconciles the scene tree against `instances_` once per frame.
The active and global scenes are walked only when their
`component_generation()` changes (spec/66 CPU-3); the walk remembers the
objects that have a `ScriptComponent`, and each tick reads just their slots,
which can change without a structural change. For each enabled slot
with no instance:

1. Load the module if needed. A script file is one module per VM, shared by
   every instance and by every script that imports it: `scripts/a/b.py` is
   `scripts.a.b`, whether an object or an `import` loads it first
   (`module_name_for()`). So values a script keeps at module level are the
   same for everyone. A file no `import` can name (its path is not made of
   identifiers or is over 63 characters, or it is a package's `__init__.py`)
   gets a private module name. PocketPy would keep a module whose code
   failed, half filled, for later imports to find; the VM takes it out of the
   module table (`genie_pk_forget_module()`), so the next import runs the file
   again and reports its error.
2. Construct the class, inject `self.object`/`self.scene`/`self.slot`, and
   apply the params.
3. Call `on_create()`, then `on_enable()`. Queue `on_start()` to run just
   before the instance's first `on_tick`, as Unity runs `Start` before the
   first `Update`, so every instance created in the same frame has had
   `on_create` before any of them runs `on_start`.

Objects that scripts make do not wait for the next tick: `late_tick()` does
these steps for them after `on_late_tick`, before `genie.send` messages are
delivered. So an object is never drawn before its `on_start` and the messages
sent to it, and its first `on_tick` is in the next frame. One that a handler
makes before the tick (`player_joined`, a collision) gets its messages in that
tick, before its first `on_tick`. What an `on_start` makes starts too, at most
four levels deep: a script that makes itself again must not hang the frame.

An object made before the physics step has a body in that step, but no started
scripts yet. Engine events to it (section 8.6) are kept, in their order, and
delivered after its `on_start` and its messages. Without this, a pickup that
appears under a hero would never learn of it: a trigger tells an overlap once.
The same holds while an object's script asset is still loading.

**Parameters changed while the game runs.** Each instance keeps the value last
applied of every parameter. `reconcile()` compares them with the slot and sets
only those that differ, then calls `on_param_changed(name)` for each once all
are set, if the instance has started. So whoever writes the slot (the
Inspector, MCP, `set_param()`) tunes the running game, and a value the script
assigned itself is not overwritten by an unchanged slot. It happens before a
hot reload in the same tick, which carries the values over. A new instance
would have been simpler, but it loses the script's state. Disabled slots are
skipped: they get the change before `on_enable()`.

When a slot is disabled: `on_disable()`. When it is re-enabled:
`on_enable()`. When the object, slot or scene goes away: `on_disable()`
(if enabled), then `on_destroy()`. The manager then stops the instance's
coroutines and subscriptions and releases the Python object. A scene
replaced by play-mode Stop or File > Open is picked up by name on the next
tick, as `spec/21_editor_ux/DESIGN.md` section 11 already requires of
every manager.

### 8.2 Tick order

`update_session()` (`src/server/session_tick.cpp`) already orders
input → coroutines → animation → particles → video → physics → navigation
→ audio. Scripting slots in like this:

```
input_manager.tick()
script_manager.tick()          # reconcile; on_start; on_tick(dt)   <- new
coroutine_manager.tick()       # also resumes script generators (8.3)
animation / particle / video
physics_manager.tick()         # publishes + dispatches trigger/collision -> script events
nav / audio
script_manager.late_tick()     # on_late_tick(dt); start new objects <- new
event_manager.dispatch(script channels)   # genie.send / custom channels  <- new
```

The rationale is the same as `coroutine_manager`'s
(`spec/15_coroutines/DESIGN.md`): after input, so `on_tick` sees this
frame's actions; before physics, so a velocity or position a script sets
is simulated this frame. Physics-driven events (`on_enter`, `on_collide`)
arrive during physics' own dispatch, so a script's reaction is visible in
the same frame's render. Scripts tick **only while the simulation runs**
(`genie::context::simulation`, play mode), gated the same way the other
managers are. `debug_step(dt)` provides deterministic tests, mirroring
`coroutine_manager::debug_step()`.

### 8.3 Coroutines: Python generators on `coroutine_manager`

`self.start(gen)` wraps a Python generator in a C++ `genie::coroutine`
adapter and hands it to the session's `coroutine_manager`:

```cpp
genie::coroutine drive_generator(script_vm& vm, py_handle gen) {
  while (auto instr = vm.next_with_deadline(gen)) {   // nullopt = finished/raised
    co_await to_yield_instruction(*instr);             // genie.wait_seconds(s) -> wait_seconds{s}, ...
  }
}
```

The `genie` yield objects (`next_frame()`, `wait_frames(n)`,
`wait_seconds(s)`, `wait_until(fn)`, and yielding another generator for
composition) map one-to-one onto `genie::coroutine`'s existing
`yield_instruction`s, so scheduling, the dt clamp, the paused-clock reset
and composition semantics are all reused, not reimplemented. A
`wait_until` predicate is a Python callable evaluated under its own
watchdog. `start()` returns a handle with `stop()`. All of an instance's
coroutines stop with it.

### 8.4 Errors and faulting

Every VM entry (a callback, a generator step, a predicate, a subscription
handler) runs under the watchdog and a Python-exception guard. An
uncaught exception or a `TimeoutError` is logged to the engine log
(`src/logging/genie_log.hpp`, component `"script"`) with the traceback,
the script path and line, and the object name. The slot is then marked
**faulted**: it gets no further callbacks until the script is reloaded or
play restarts. A fault never propagates into the engine, and other slots
keep running. This is a deliberate difference from `coroutine_manager`'s
C++ "rethrow to caller" policy: C++ game code is trusted engine code,
while scripts are not. Faults are visible as bison data:
`script_manager.status()` returns per-slot state
(`ok`/`faulted`/`compile_error`) and the last error, read by the Log
panel, the Inspector and the MCP server.

### 8.5 Hot reload

When the `revision` of an object's `script_asset` changes (an asset reload,
or `ScriptAsset.set_source()` from the editor or MCP), the manager runs the
new source in the same module (`script_vm::reload()`), after emptying it. The
module object stays, so scripts that did `import scripts.a.b` see the new
content; names taken with `from ... import` stay the old ones until their
script is reloaded too, as in Python. Module-level values start again. Each
instance of the old class is replaced: the new instance runs `on_create`, then
the old instance's attributes whose names and types still match are copied
over, `on_start` is not run again, and the old instance is dropped without
callbacks. Tweaking a script during play therefore does not reset a running
level (best effort). An error in the new source puts the module's old content
back, and the old code keeps running; the error is logged. A script that is
only imported is not watched.

### 8.6 Event routing: engine events to script callbacks

Publishers do not change. Engine systems already announce game events on
`event_manager` channels with `source_id` = the object's id
(`spec/08_events/DESIGN.md`, `spec/11_physics/DESIGN.md`). `script_manager`
subscribes to those channels once per session and routes each event to the
scripts on the source object. One declarative table (`script_routes.cpp`)
holds the routing; adding an event is one row:

| Channel (publisher) | Script callback | Arguments |
|---|---|---|
| `trigger_enter` / `trigger_exit` (`physics_manager`, both sides) | `on_enter(other)` / `on_exit(other)` | `other`: `Ref` to the other object |
| `collision_begin` / `collision_end` (`physics_manager`) | `on_collide(other)`, `on_contact(contact)` / `on_collide_end(other)` | `contact`: `other`, `speed`, `point`, `normal`; a callback of its own, so `on_collide(other)` keeps its signature |
| `animation_start` / `animation_end` (`animation_manager`) | `on_animation_start(name)` / `on_animation_end(name)` | |
| `particle_burst_complete` (`particle_manager`) | `on_particles_done()` | |
| `path_end` (`path_mover`) | `on_path_end()` | |
| `pointer_click` / `pointer_enter` / `pointer_exit` (**new**, see below) | `on_click(event)` / `on_pointer_enter(event)` / `on_pointer_exit(event)` | `event['button']`, `event['x']`, `event['y']` |
| input action channels (`input_manager`, e.g. `on_player_jump`) | `on_action(name, value)` on every subscribed instance | `self.subscribe("on_player_jump", fn)` for a specific one |
| `script_message` (**new**, `genie.send`) | the named method, or `on_message(name, params)` | |

Rules:

- **Opt-in by definition.** A route is only bound for a class that defines
  the callback (checked once per class at compile time), so a script
  without `on_collide` costs nothing per collision. This mirrors the "opt-in
  per object" rule of the trigger's direct `on_enter` method call
  (`spec/11_physics/DESIGN.md`).
- **Every slot of the object receives the event**, in slot order, as every
  `MonoBehaviour` on a GameObject receives `OnTriggerEnter2D`.
- **The event fires on the object that owns the component or shape.**
  Trigger events fire on both the trigger's object and the visitor's,
  as physics already publishes one event per side.
- **The `event_manager` path is used, not the direct bison `on_enter`
  call.** The direct call still works for C++ `object` subclasses. Routing
  through channels means scripting needs no per-object `addMethod()`
  injection (which would leak into `clone_ptr()`) and no change to any
  publisher.
- **New `pointer_*` channels.** In play mode, the `Viewport`/Game view
  pointer handling publishes `pointer_click` (and hover enter/exit) with
  `source_id` = the topmost picked object. It reuses the editor's
  alpha-aware, depth-ordered picking (`spec/09_editor/DESIGN.md` "Click-to-
  select and alpha-aware picking") instead of a second picker. Only objects
  whose scripts define a `pointer_*` callback are picking candidates, so a
  click falls through to the clickable object behind a decorative one.

## 9. The `genie` script API

The `genie` module is implemented as a small pure-Python layer shipped as an
embedded resource (`resources/embedded/scripting/genie/*.py`, imported
before scripts) over native functions and **reflected manager proxies**.
Most of the surface is not hand-bound: `genie.audio` *is* a `genie.Ref` to
the session's `audio_manager`, so it exposes exactly the methods marked
`Scriptable` (7.4). The hand-written layer adds only the ergonomics that
reflection cannot (Behaviour base class, yields, time, `vec2` helpers,
asset-ref param types).

### 9.1 Core

- `Behaviour`: base class. `self.object`, `self.scene`, `self.enabled`,
  `self.start(gen)`, `self.subscribe(channel, fn, source=None)`,
  `self.log(...)`. `print()` is rebound to log at info level with the
  script and object as context.
- `genie.time`: `dt` (this tick's clamped dt), `time` (simulation time
  since play), `frame`, `unscaled_dt`, `scale` (the writable session
  time scale, `src/config/game_time.hpp`, honoured by physics, animation,
  particles, coroutines and script `dt`; spec/44_game_ui section 9.5),
  `left` (seconds until the watchdog ends the running callback, so that long
  work can yield before it: a fixed amount of work per frame cannot suit every
  computer).
- `genie.open_url(url)`: opens the player's browser. The runtime only lets
  `http(s)` addresses of printable characters through, as the platform would
  open local files and other applications too; the application sets the handler
  (`server::set_url_handler()`, `SDL_OpenURL`), so tests and headless servers
  open nothing.
- `genie.vec2/vec3/color` (from `vmath`), `genie.math` helpers (`lerp`,
  `clamp`, `move_towards`).
- `genie.random`: a per-session `seeded_rng` (`src/math/random.hpp`), so a
  seeded run is reproducible.

### 9.2 Game state

| Python | Backed by |
|---|---|
| `genie.scene.find(name)`, `find_all(name)`, `find_by_tag(tag)`, `objects_with("TriggerComponent")`, `names` | the runtime's per-tick object index; tags are an Object's new comma-separated `"tags"` field |
| `genie.scene.spawn(name, at=vec2, components={"Class": {field: value}}, parent=None, scene=None, layer=None)` | immediate; components are created by class name and fields set by reflection |
| `genie.scene.instantiate(prefab, at=vec2, parent=None, name=None, scene=None, layer=None)` | a linked prefab instance, built by `prefab_manager::make_instance()` through `script_services::make_prefab_instance` ([../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md)) |
| `genie.scene.clone(obj, name=None, at=None, parent=None)` | deep copy with fresh ids, prefab-style (keep a template object in the scene and clone it) |
| `genie.scene.destroy(obj)` | deferred to end of frame; instance `on_destroy` runs |
| `genie.scene.load(path)` / `load_additive(path)` | `scene_manager.load` (deferred to the end of the frame, as Unity does) |
| `genie.audio.play_music`, `crossfade_to`, `stop_music` | `audio_manager` (`spec/10_audio/DESIGN.md`); one-shot spatial sounds go through an object's `AudioSourceComponent` |
| `obj.anim.play("attack")`, `obj.rigidbody.apply_impulse(...)`, `obj.pose.position = ...`, ... | component bison members (automatic, section 7) |
| `genie.input.action_pressed("jump")`, `action_value("move")`, `enable_action_map("menu")` | `input_manager` (`spec/12_input/DESIGN.md`) |
| `genie.nav.find_path(a, b)` | `nav_manager` (`spec/17_navigation/DESIGN.md`) |
| `genie.physics` | `physics_manager`; it has no scriptable query methods yet (raycasts are future work) |
| `genie.assets.load(path, "AtlasAsset")` | `asset_manager.load` (sandboxed paths; returns a `Ref` whose `state` field can be polled) |
| `genie.send(target, name, **params)` | section 9.5 |

### 9.3 Disk: `genie.storage`

Besides save slots (`genie.save`, spec/43_persistence), this is the only
script-writable persistence. `genie.storage.get(key,
default)`, `set(key, value)`, `delete(key)`, `keys()`, `save()`. Values
are JSON-compatible (bool/int/float/str/list/dict). They are kept in a
Python dict per session (loaded from disk when the VM starts) and written
by `save()` as JSON to `storage.json` in the save directory
(spec/43_persistence section 5.2), capped
at `scripting.storage_kb = 1024`. In the browser build the same
path lands in the Emscripten FS. Persisting it to IndexedDB is a known
follow-up (it matches `spec/20_webassembly/DESIGN.md` decision 6's
filesystem notes). Scripts never see a path.

### 9.4 Network: `genie.net` (gated, off by default)

`genie.net.get(url, on_done)`: asynchronous, with `on_done(ok, text)`
called on a later frame (a worker thread performs the request), never
blocking. Each URL's host is checked against
`scripting.net.allowed_hosts` (a comma-separated string, empty by default,
so every request raises `PermissionError`). It goes through wish's
`net::http_get` (libcurl natively, `emscripten_fetch` in the browser).
`post()` raises `NotImplementedError`: wish has no POST client yet.

### 9.5 Events from scripts

- `genie.send(target, "hit", 10)` calls `target`'s scripts' `hit` method
  (or `on_message(name, args, kwargs)` on scripts that don't define it) at
  the next script dispatch point. It is queued, not synchronous, so one
  script cannot re-enter another mid-callback. PocketPy binds keyword
  arguments only to parameters that have defaults, so messages are
  positional first (`"0"`, `"1"`, ... in the params dynamic).
  A message to an object whose scripts do not exist yet (created by a
  script this frame, or its script asset is loading) waits until they
  have started, so creating and setting up an object needs no delay.
- `genie.publish(channel, source=obj, **params)` and `self.subscribe(
  channel, fn, source=None)` bridge onto `event_manager` channels directly,
  so scripts can talk to a HUD script, a quest tracker, or C++ code.

## 10. Threading and VM ownership

PocketPy's current-VM state is process-global (`py_switchvm`), and
`PK_ENABLE_THREADS=0`. Therefore:

- **All script execution happens on the render thread**, inside
  `update_session()`, under the same context lock every manager ticks
  under. In the wasm build that is the browser main thread
  (`spec/20_webassembly/DESIGN.md` decision 2), which is one more reason the
  time limit (5.5) exists: a runaway script must not freeze the tab.
- Each session gets one VM index, allocated in `on_session_created()` and
  freed (`py_resetvm`) at session end. `script_vm` calls
  `py_switchvm(index)` on every entry and tracks the current index in a
  `static` that the allocator hooks read for per-VM heap accounting.
- **RMI never enters the VM.** Bison methods on `script_manager`/
  `ScriptComponent` that touch scripts (`call_script`, `reload`, `send`)
  run on RMI worker threads, so they **enqueue** onto a
  `bison::synchronized` queue drained at the next tick. A call that needs
  a result (`get_script_var`) returns the value cached at the end of the
  last tick, never by entering the VM from a foreign thread.
- **16-VM limit.** PocketPy caps a process at 16 VMs, so at most 15 genie
  sessions per process can run scripts (index 0 is reserved for the
  `"script"` toolchain and tests). A 16th session gets scripting disabled
  with a logged error. The `genie` app and the wasm player
  use one session each, so this only constrains a
  multi-tenant native server. Raising it means patching one constant in
  the vendored source; it is tracked as a risk (section 14).

## 11. Editor, client and tooling integration

- **Inspector** (`spec/09_editor/DESIGN.md` section 4): the `ScriptComponent`
  section shows each slot as an asset-list row (spec/09_editor "Asset lists":
  drop slot, open, enable, move up/down, remove), an `object_inspector` over a
  view built from `param_schema()` (defaults overlaid with saved values) plus
  `class_name` (one table per parameter category, in a collapsible group),
  and the slot's compile error or fault inline; an "Add Script"
  drop slot appends a slot. Every edit is one undoable `set_field_command` replacing
  `"slots"` with an edited copy.
- **Assets panel**: `.py` files are `ScriptAsset` drag tiles.
- **Log panel**: script errors and `print()` output, component `script`,
  with the traceback (`path`, line, object name).
- **Script editor panel** (not built yet, section 15): wish already vendors
  `imgui_color_text_edit`. A Script panel would edit `.py` assets in place
  with Python highlighting, save through `file_service`, and rely on hot
  reload (8.5).
- **MCP server** (`spec/22_mcp_server/DESIGN.md`): `add_component` attaches
  a `ScriptComponent` and `get_log` shows script errors; tools to write
  script sources and read `script_manager.status()` are future work.
- **`genie::client`**: everything above is bison methods (`add_slot`,
  `set_param`, `call_script`, `status`, `reload`), reachable over RMI. genie
  has no host-side Python binding (spec/05_server); the in-engine `genie`
  module is the only one.

## 12. Build layout

- `extern/pocketpy`: new git submodule pinned to a v2.2.x release tag,
  compiled from its amalgamated `pocketpy.c` into a static `genie_pocketpy`
  target with the section 5.1 flags. No Python is needed at genie build
  time (amalgamation happens upstream).
- Scripting is always built (no option): PocketPy is ~1 MB of portable C11
  with no dependencies, and a `ScriptComponent` that silently never ran
  would be a worse failure than the binary size.
- `genie_script_vm` (`script_vm.cpp`, linked to `genie_pocketpy`) is its own
  small library so `genie_toolchains` can syntax-check scripts without
  `genie_core`. The runtime, bridge, manager, `ScriptAsset` and
  `ScriptComponent` live in `genie_core`.
- `src/scripting/genie_module.py` is embedded at build time as a C++ byte
  array (`cmake/embed_text.cmake` → `genie_module_py.inc`); a string literal
  would exceed MSVC's length limit.
- `genie_scripting_tests` (GoogleTest), plus the existing wasm test run
  under Node (`spec/20_webassembly/DESIGN.md` "Testing").

## 13. Testing strategy

- **Sandbox suite** (`src/scripting/tests/sandbox/*.py` driven by
  `test_sandbox.cpp`), run both natively and as wasm: `import os/sys/io/
  stdc/pickle/pkpy/gc` fail; `open`, `exec`, `eval`, `compile`,
  `__import__` are absent; `__subclasses__()`/`__globals__`/frame-walk
  probes reach nothing outside the allowlist; an import of a path outside
  the sandbox fails; an infinite loop is stopped by the watchdog and the
  slot is faulted; deep recursion and heap growth are stopped; and the
  surface snapshot (5.2) matches.
- **Bridge**: round-trip every field type in 7.3, `ScriptSetter` routing
  (a position write dirties the quad-tree), `ScriptHidden`/deny-by-default,
  weak-ref expiry → `DeadRefError`, positional and keyword calls,
  exception translation.
- **Lifecycle and events**: deterministic `debug_step()` tests with fixture
  scenes covering `on_create` → `on_enable` → `on_start` → `on_tick` order;
  a trigger fixture moving a body through a `TriggerComponent` gives
  exactly one `on_enter`/`on_exit` per side; collision → `on_collide`;
  generator coroutines with each yield type; `genie.send` ordering; hot
  reload state carry-over; play-mode Stop drops instances.
- **Fuzz** (opt-in CI job): libFuzzer over `script_vm::compile` and the
  bridge's conversion entry points with random sources and values.
- **End to end**: a demo scene (a door with a trigger, a player with
  input-driven movement, a coin that plays a sound and despawns) driven
  through native SDL3 automation and the wasm build in headless Chromium,
  checked by screenshot.

## 14. Risks and open questions

- **PocketPy safety in C.** The interpreter's own memory safety is the
  residual risk the sandbox layers cannot cover. Mitigations: pin, fuzz,
  re-run the sandbox suite on every upgrade, and keep the Luau fallback
  (3.3) realistic by keeping the VM boundary narrow.
- **`PK_ENABLE_OS=0` scope is undocumented upstream.** PLAN step 2 audits
  it. The scrub (5.2) does not rely on it.
- **16 VMs per process** (section 10). Acceptable for every current
  deployment. Revisit if a multi-tenant server appears.
- **Single huge allocations.** The heap cap stops a script right after the
  allocation that crossed it, but cannot refuse the allocation itself
  (5.5): `[0] * 10**9` can still exhaust process memory. In the browser
  this is worse: the wasm heap tops out at 2 GB, and growing past it aborts
  the page (seen with `json.dumps` of a multi-megabyte string, whose
  allocation pattern grows the wasm heap far beyond the data size). Fixing
  it needs an allocation-failure path in PocketPy.
- **Watchdog granularity.** `py_watchdog_begin` is time-based. A native
  bison method that itself blocks (none should) is not interrupted. All
  scriptable manager methods must be non-blocking, which is already true
  of `asset_manager.load` and must be kept true by review.
- **Performance.** Reflection lookups are memoized per (class, name). A
  hot path (thousands of `on_tick`s) may still need batching. Profile in
  PLAN step 11 before adding any optimization.
- **Dialect.** PocketPy is not CPython. Script docs (`docs/scripting.md`)
  list the supported subset rather than promising "Python 3".

## 15. Deviations from the first draft

Recorded while implementing (PLAN steps 1-12):

- **PocketPy v2.2.0 API.** No allocator callbacks: heap accounting
  overrides `PK_MALLOC` through a force-included header instead, which also
  redirects the watchdog's `clock()` (5.1). The watchdog fires once, so a
  trace hook re-arms it (5.5).
- **Scrub mechanics.** Modules cannot be unregistered, so denied modules
  are emptied rather than removed, and `type.__subclasses__` plus the
  `stdc` types are neutralized (5.2). `__import__` stays (PocketPy's `dir()`
  needs it).
- **References are id-based** for objects and components, not `weak_ptr`
  (7.1): scene lookups return non-owning views. No identity cache.
- **`ScriptArgs` instead of `inputSpec()`** for positional arguments and
  type coercion (7.5): bison methods read parameters with strict types.
- **Messages are positional** (9.5): PocketPy binds keywords only to
  defaulted parameters. `on_message(name, args, kwargs)`.
- **Asset-ref parameter types** are marker classes, not `str` subclasses
  (6.3).
- **`call_script`/`get_script_state` live on `script_manager`**, not
  `ScriptComponent` (7.6): components hold data only.
- **`ScriptComponent` has no `slot_count` field** (6.2), so a whole-slots
  edit is one undoable command.
- **No `GENIE_ENABLE_SCRIPTING` option** (12).
- **Pointer events** are queued by the Viewport and dispatched at the start
  of the next script tick (8.6), never during rendering. `language_changed`
  is dispatched there too. Without a script VM the tick still drains these
  channels.
- **Not built:** a script editor panel inside the editor (the
  `imgui_color_text_edit` idea in section 11) and MCP script tools. The MCP
  server's generic tools can already add a `ScriptComponent`
  (`add_component`) and read script errors (`get_log`, component
  `script`); writing script sources and reading `script_manager.status()`
  over MCP need new tools (future work). Scripts are edited as files.
