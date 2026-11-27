# 23_scripting — sandboxed Python game scripts (`src/scripting`)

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
  materials and textures (`spec/03_assets/DESIGN.md`). A component attaches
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
| `OnCollisionEnter2D`/`Exit2D` | `on_collide(other, contact)`/`on_collide_end(other)` |
| `OnMouseDown` | `on_click(event)` |
| `StartCoroutine` + `yield return new WaitForSeconds(1)` | `self.start(gen())` + `yield genie.wait_seconds(1)` |
| `GetComponent<Rigidbody2D>()` | `self.object.rigidbody` or `self.object.get_component("RigidbodyComponent")` |
| `SendMessage("Hit", 10)` | `genie.send(target, "hit", amount=10)` → `on_message`/`hit` |
| `SceneManager.LoadScene` | `genie.scene.load("levels/2.scene")` |
| `Instantiate(prefab)` / `Destroy(go)` | `genie.scene.spawn(template, ...)` / `genie.scene.destroy(obj)` |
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

PocketPy is built for exactly this case: "a Lua alternative for game
scripting". Embedders include godot-pocketpy, TIC-80 and the crescent 2D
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
`script_vm` (`src/scripting/script_vm.hpp`): create/destroy, compile a
module from source, call a function with a deadline, and convert values.
Only `script_vm_pocketpy.cpp` and `script_bridge_pocketpy.cpp` include
`pocketpy.h`. This is not a plugin interface (one implementation ships).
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

`extern/pocketpy` is compiled with `PK_ENABLE_OS=0`, `PK_ENABLE_DLL=0`,
`PK_ENABLE_THREADS=0` and `PK_ENABLE_WATCHDOG=1` (and `NDEBUG` in
release). PLAN step 1 audits exactly what `PK_ENABLE_OS=0` removes, since
the header does not document it, and records the result here.

### 5.2 Layer 2: VM scrub at creation

After `py_initialize`/`py_switchvm` and before any script runs,
`script_vm` enforces **allowlists**, not denylists:

- **Built-ins allowlist.** Pure-computation built-ins are kept (`len`,
  `range`, `min`, `max`, `abs`, `isinstance`, `print` (rebound to the
  genie log, section 9.1), the standard types and exceptions). These are
  removed: `open`, `exec`, `eval`, `compile`, `input`, `breakpoint`,
  `globals`, `__import__` (replaced by the hooked importer, 5.3), and any
  built-in not on the list.
- **Module allowlist.** These may be imported: `genie` (section 9), `math`,
  `random`, `vmath`, `json` (pure text in, value out), `collections`,
  `functools`, `itertools`, `typing`, `dataclasses`, `enum`, `bisect`,
  `heapq`, `operator`, and `time` (read-only clocks). These are explicitly
  removed even if present: `stdc` (ctypes-like raw memory access),
  `pickle` (object construction from bytes), `pkpy` (exposes the watchdog
  and profiler controls), `gc`, `sys`, `os`, `io`, and anything else not on
  the list.
- **Snapshot test.** `test_sandbox_surface` lists every built-in and
  importable module of a fresh scrubbed VM and compares the result against
  a checked-in list. Any PocketPy upgrade that adds a module or built-in
  fails this test until someone reviews it and adds it to an allowlist.

### 5.3 Layer 3: import hook

`py_callbacks()->lazyimport` returns only allowlisted native modules.
`py_callbacks()->importfile` resolves a module path to a **script asset
only**: `import enemies.common` → `asset_manager::find/load(
"scripts/enemies/common.py", "ScriptAsset")`, under the session sandbox's
`file_service::resolve_path()` rules. There is no `sys.path`, no relative
filesystem lookup, and no `.so`/`.pyd`. A missing or denied import raises
`ImportError` with the asset path.

### 5.4 Layer 4: the bridge is deny-by-default

Scripts never hold a raw pointer, a `shared_ptr` or an RMI id. They hold
proxies that wrap a `std::weak_ptr<bison::dynamic>` (section 7.1), and
proxies expose only scriptable members (section 7.4). Writes are
type-checked against the existing field and cannot add fields.

### 5.5 Layer 5: resource limits

All limits are configurable via `genie::config` (`scripting.*`). Defaults:

| Limit | Default | Mechanism | On breach |
|---|---|---|---|
| CPU per callback | `scripting.callback_ms = 20` | `py_watchdog_begin(ms)` around every VM entry | `TimeoutError` → that slot is **faulted** (section 8.4) |
| CPU per frame, whole session | `scripting.frame_ms = 50` | Remaining budget passed to each callback's watchdog | Remaining slots skip this frame, logged once |
| Call depth | PocketPy `RecursionError` (`PK_VM_STACK_SIZE`) | Built in | Slot faulted |
| Session heap | `scripting.heap_mb = 64` | `py_appcallbacks()->malloc/realloc/free` count bytes per current VM (section 10) | Soft cap: GC, then all of the session's scripts are faulted and the error is logged. A hard OOM is never reached by design |
| Live coroutines per instance | 64 | `script_manager` counter | `RuntimeError` at `start()` |
| Subscriptions per instance | 64 | counter | `RuntimeError` |
| Source size per asset | 1 MiB | `script_asset::load_contents()` | Asset `failed` |

The heap cap is soft because PocketPy's allocator callbacks are shared by
every VM and have no failure path. Returning `NULL` would abort.
Accounting per VM and stopping the session's scripts cleanly is the honest
limit.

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

Bison methods (all scriptable, all reachable over RMI and the C ABI):
`add_slot(script, class_name)`, `remove_slot(index)`,
`set_enabled(index, bool)`, `set_param(index, name, value)`. Asset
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
    sound: genie.SoundRef = "sfx/door.wav"   # asset-typed param, gets an asset picker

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
param: name, type, default, and attributes (`DisplayName`, `Range` via
`typing.Annotated[float, genie.Range(0, 10)]`, asset kind for
`SoundRef`/`MaterialRef`/`SceneRef`/...). Scripts are compiled when first
needed, so an Inspector query triggers a compile if necessary. The schema
is exposed as the bison method `script_manager.param_schema(script,
class_name)`, which the Inspector uses (section 11). On instance creation,
the defaults are overlaid with the slot's `params`. Unknown saved params
are kept (a renamed param is not destroyed) but ignored, and logged once.

## 7. The bison bridge (reflection exposure)

This is the core of the design. It is a direct analogue of bison's Python
binding (`Dynamic.__getattr__` → `bison_get_field_attributes` /
`bison_get_method_attributes` → convert), but in-process: no C ABI, no
ctypes, no copying of whole objects.

### 7.1 Proxy type and lifetime

One native PocketPy type, `genie.Ref` (`py_newtype`), whose userdata is:

```cpp
struct script_ref {
  std::weak_ptr<bison::dynamic> target;  // never keeps an engine object alive
  bison::hash_t klass;                   // cached class for member lookup
};
```

- **Weak, not strong.** A script holding `self.enemy` must not keep a
  destroyed object alive (a leak, and a "ghost" still in physics). This
  mirrors `event_manager`'s rule of identifying by id, not by owning
  pointer (`spec/08_events/DESIGN.md`).
- **A destroyed target behaves like Unity's destroyed object.** Every
  access raises `genie.DeadRefError`. `bool(ref)` is `False`, so the
  idiom `if self.enemy:` works. `ref == None` stays `False`; scripts use
  truthiness.
- **Identity.** A proxy is cached per target in a per-VM
  `unordered_map<dynamic*, py_Ref>`, cleared when the target expires, so
  `a is b` holds for the same object and `==`/hash compare target identity.
- **Class-specific Python subclasses are not generated.** Every engine
  object is a `genie.Ref`. `type(ref).__name__` gives `"Ref"`, and
  `ref.class_name` gives the bison class (`"PoseComponent"`).
  `isinstance` checks use `ref.is_a("Component")`, which walks bison's
  class chain.

### 7.2 Attribute resolution

`py_tphookattributes(Ref, getattribute, setattribute, ...)`:

**`getattribute(name)`**, in this order:
1. Built-in proxy members (`class_name`, `is_a`, `id`, `alive`,
   `__dir__`, ...).
2. `h = bison::hash(name)` (runtime FNV-1a, identical to `"name"_key`),
   memoized per interned PocketPy name.
3. `findField(h)`, through the class chain → scriptable? → convert the
   field to Python (7.3).
4. `findMethod(h)` → scriptable? → return a bound callable (7.5).
5. **Component aliases** on objects: a component class may carry a
   `ScriptAlias("pose")` class attribute. `obj.pose` is then
   `obj.find_component("PoseComponent")`. Aliases are declared once on
   the component's prototype (`pose`, `mesh`, `material`, `rigidbody`,
   `trigger`, `audio`, `anim`, `text`, `camera`, `light`, `particles`,
   `scripts`, ...), so no list lives in the bridge.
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
culling. `material_component.material_name` → `set_material_name` and
similar "name-setting setters" are tagged the same way.

**`dir(ref)`** lists scriptable fields, methods and aliases. Names come
from `bison::lookup_registered_key_name()` (fields and methods registered
with `_rkey`). A member registered with plain `_key` has no reverse name.
It still works when accessed by name, but does not show up in `dir()`.
PLAN step 3 audits registrations so that every scriptable member uses
`_rkey`.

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
| arrays of `dynamic_ptr` / named collections (`"children"`, `"components"`) | a read-only `list`/`dict` of `genie.Ref`. Mutation goes through the owner's methods (`add_child`, `set_component`) |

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
  `inputSpec()` fields when the method registered one. With no spec, a
  positional call raises `TypeError("set_position() takes keyword
  arguments: x, y")`. PLAN step 3 adds input specs to the commonly called
  setters (`set_position(x, y)`, `apply_impulse(x, y)`, ...) so that
  `pose.set_position(1, 2)` works.
- **Result.** Empty → `None`. A ref result (`set_ref_result()`) →
  `genie.Ref`. If `outputSpec()` declares exactly one field, or the result
  holds exactly one field, it is unwrapped to that value. Otherwise the
  result becomes a `genie.Ref` over the result `dynamic`.
- **Errors.** A `std::exception` thrown by the method becomes a Python
  `RuntimeError(what())`. The bridge catches everything at this boundary,
  exactly as the C ABI does ("at C ABI boundaries, catch all exceptions").

### 7.6 Script objects are bison-visible too

The reverse direction matters for "every public capability is a bison field
or method". Each live `Behaviour` instance is reflected back as the slot's
`instance` view. `ScriptComponent.call_script(slot, method, params)` and
`get_script_var(slot, name)` are bison methods, so a `genie::client`, the
host application (C ABI, CPython `genie.Session`) or the MCP server can
poke and inspect script state with no Python on their side. Values convert
by 7.3 in reverse. Only public names (no leading `_`) are reachable.

## 8. `script_manager` (`src/scripting/script_manager.hpp/.cpp`)

Per-session singleton, registered `"__GenieScriptManager"`, reachable as
`genie::context::script_manager`. It is created and special-cased in
`context::attach_managers()`/`find_manager()` like every other manager
(`spec/05_server/DESIGN.md`).

### 8.1 Instance lifecycle

`tick()` reconciles the scene tree against `instances_` once per frame.
The walk is the same component-index walk other managers use
(`spec/04_scene_graph/DESIGN.md` "Component index"). For each enabled slot
with no instance:

1. Compile the module if needed (one compiled module per script asset per
   VM, shared by every instance).
2. Construct the class, inject `self.object`/`self.scene`/`self.slot`, and
   apply the params.
3. Call `on_create()`, then `on_enable()`. Queue `on_start()` to run just
   before the instance's first `on_tick`, as Unity runs `Start` before the
   first `Update`, so every instance created in the same frame has had
   `on_create` before any of them runs `on_start`.

When a slot is disabled: `on_disable()`. When it is re-enabled:
`on_enable()`. When the object, slot or scene goes away: `on_disable()`
(if enabled), then `on_destroy()`. The manager then stops the instance's
coroutines and subscriptions and releases the Python object. A scene
replaced by play-mode Stop or File > Open is picked up by name on the next
tick, as `spec/21_editor_ux/DESIGN.md` section 11 already requires of
every manager.

### 8.2 Tick order

`update_session()` (`src/imgui/genie_ui_renderer.cpp`) already orders
input → coroutines → animation → particles → video → physics → navigation
→ audio. Scripting slots in like this:

```
input_manager.tick()
script_manager.tick()          # reconcile; on_start; on_tick(dt)   <- new
coroutine_manager.tick()       # also resumes script generators (8.3)
animation / particle / video
physics_manager.tick()         # publishes + dispatches trigger/collision -> script events
nav / audio
script_manager.late_tick()     # on_late_tick(dt)                   <- new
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

When a `script_asset`'s `revision` changes, the manager recompiles the
module. Each instance of the old class is then replaced: `on_disable` and
`on_destroy` on the old instance, then a new one with the same params.
Public instance attributes whose names and types still match are copied
over, so tweaking a script during play does not reset a running level
(best effort, like Unity's domain-reload-free iteration). A compile error
keeps the old module running and reports `compile_error`.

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
| `collision_begin` / `collision_end` (`physics_manager`) | `on_collide(other, contact)` / `on_collide_end(other)` | `contact`: point, normal, impulse when published |
| `animation_start` / `animation_end` (`animation_manager`) | `on_animation_start(name)` / `on_animation_end(name)` | |
| `particle_burst_complete` (`particle_manager`) | `on_particles_done()` | |
| `pointer_click` / `pointer_enter` / `pointer_exit` (**new**, see below) | `on_click(event)` / `on_pointer_enter(event)` / `on_pointer_exit(event)` | `event.button`, `event.world_pos` |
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
  since play), `frame`, `unscaled_dt`, `scale` (writable time scale, if
  the managers adopt it later; read-only until then).
- `genie.vec2/vec3/color` (from `vmath`), `genie.math` helpers (`lerp`,
  `clamp`, `move_towards`).
- `genie.random`: a per-session `seeded_rng` (`src/math/random.hpp`), so a
  seeded run is reproducible.

### 9.2 Game state

| Python | Backed by |
|---|---|
| `genie.scene.current`, `find(name)`, `find_by_tag(tag)`, `objects_with("TriggerComponent")` | `scene_manager`/`scene` bison methods, component index |
| `genie.scene.spawn(template, at=vec2, parent=None, name=None)` | object templates (`resources/editor/object_templates.json`, `spec/21_editor_ux/DESIGN.md` section 15) or a saved prefab scene fragment |
| `genie.scene.destroy(obj)` | deferred to end of frame; instance `on_destroy` runs |
| `genie.scene.load(path)` / `load_additive(path)` | `scene_manager.load` (deferred to the end of the frame, as Unity does) |
| `genie.audio.play(sound, at=obj)`, `play_music`, `crossfade_to`, `stop_music` | `audio_manager` (`spec/10_audio/DESIGN.md`) |
| `obj.anim.play("attack")`, `obj.rigidbody.apply_impulse(...)`, `obj.pose.position = ...`, ... | component bison members (automatic, section 7) |
| `genie.input.pressed("jump")`, `value("move")`, `enable_map("menu")` | `input_manager` (`spec/12_input/DESIGN.md`) |
| `genie.nav.find_path(a, b)` | `nav_manager` (`spec/17_navigation/DESIGN.md`) |
| `genie.physics.raycast(...)`, `overlap(...)` | `physics_manager` query methods, marked scriptable as they gain bison methods |
| `genie.assets.load(path, "MaterialAsset")` | `asset_manager.load` (sandboxed paths; returns a `Ref` whose `state` field can be polled) |
| `genie.send(target, name, **params)` | section 9.5 |

### 9.3 Disk: `genie.storage`

Save data is the only script-writable persistence. `genie.storage.get(key,
default)`, `set(key, value)`, `delete(key)`, `keys()`, `save()`. Values
are JSON-compatible (bool/int/float/str/list/dict). They are kept in one
bison `dynamic` per session and written to
`<session sandbox>/genie/save/<game id>.json` through `file_service`,
capped at `scripting.storage_kb = 1024`. In the browser build the same
path lands in the Emscripten FS. Persisting it to IndexedDB is a known
follow-up (it matches `spec/20_webassembly/DESIGN.md` decision 6's
filesystem notes). Scripts never see a path.

### 9.4 Network: `genie.net` (gated, off by default)

`genie.net.get(url, on_done)` / `post(...)`: asynchronous, with a callback
on a later frame and never blocking. Each URL is checked against
`scripting.net.allowed_hosts` (empty by default, so every request fails
with `PermissionError`). Natively it goes through wish's
`net::http_get`, in the browser through `emscripten_fetch`. It is
designed here so the gate exists from day one, and implemented in a
later step (PLAN step 10).

### 9.5 Events from scripts

- `genie.send(target, "hit", amount=10)` calls `target`'s scripts' `hit`
  method (or `on_message(name, params)` if none is defined) at the next
  script dispatch point. It is queued, not synchronous, so one script
  cannot re-enter another mid-callback.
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
  per-frame CPU budget (5.5) exists: a runaway script must not freeze the
  tab.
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
  with a logged error. The `genie` app, the wasm player and
  `genie_create()` use one session each, so this only constrains a
  multi-tenant native server. Raising it means patching one constant in
  the vendored source; it is tracked as a risk (section 14).

## 11. Editor, client and tooling integration

- **Inspector** (`spec/09_editor/DESIGN.md` section 4): `ScriptComponent`
  renders one collapsible section per slot, showing the script asset
  picker, the class dropdown, the enabled toggle, and the params built from
  `param_schema()` with the existing widgets (`DragFloatN`, color, asset
  fields). Edits go through undoable `set_param` commands. A faulted slot
  shows its error inline.
- **Assets panel**: `.py` tiles with a script icon. Dragging one onto an
  object in the Hierarchy or onto the Inspector adds a slot. "Create >
  Script" writes a template `Behaviour` file.
- **Log panel**: script errors with a `path:line` that the user can click
  through to the script editor.
- **Script editor panel** (later step): wish already vendors
  `imgui_color_text_edit`. A Script panel edits `.py` assets in place with
  Python highlighting, saves through `file_service`, and relies on hot
  reload (8.5).
- **MCP server** (`spec/22_mcp_server/DESIGN.md`): create/edit script
  assets, attach slots and read `script_manager.status()` with existing
  tools. Commands stay undoable.
- **`genie::client` / C ABI / CPython bindings**: everything above is bison
  methods (`add_slot`, `set_param`, `call_script`, `status`, `reload`). A
  host app in CPython (`genie.Session`) drives scripts in the engine's
  PocketPy VM. These are two separate interpreters, and the in-engine
  `genie` module is unrelated to the host's `genie` package.

## 12. Build layout

- `extern/pocketpy`: new git submodule pinned to a v2.2.x release tag,
  compiled from its amalgamated `pocketpy.c` into a static `genie_pocketpy`
  target with the section 5.1 flags. No Python is needed at genie build
  time (amalgamation happens upstream).
- `GENIE_ENABLE_SCRIPTING` (default `ON`, including the `wasm` preset)
  adds `src/scripting/script_*.cpp`, `src/assets/script_asset.cpp` and
  `src/scene/script_component.cpp` to `genie_core`. When `OFF`,
  `ScriptComponent` still registers (so scenes load and save their slots)
  but never runs, as `--renderer web_deferred` treats audio as a safe
  no-op.
- `genie_scripting_tests` (GoogleTest), plus the existing wasm test run
  under Node (`spec/20_webassembly/DESIGN.md` "Testing").
- `genie_toolchains` links `genie_pocketpy` for the `"script"` toolchain's
  syntax check.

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
- **Watchdog granularity.** `py_watchdog_begin` is time-based. A native
  bison method that itself blocks (none should) is not interrupted. All
  scriptable manager methods must be non-blocking, which is already true
  of `asset_manager.load` and must be kept true by review.
- **Performance.** Reflection lookups are memoized per (class, name). A
  hot path (thousands of `on_tick`s) may still need batching. Profile in
  PLAN step 11 before adding any optimization.
- **Dialect.** PocketPy is not CPython. Script docs (`docs/scripting.md`)
  list the supported subset rather than promising "Python 3".
