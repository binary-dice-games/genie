# Documentation & Project Files Maintenance

## README.md — keep it concise

`README.md` is the first file agents read each conversation. Its purpose is to give a quick project overview, core build commands, a quick-start snippet, and a summary of concepts — then link out to `docs/` for details. **Do not inline long how-to content into README.md.**

Rules:
- Keep `README.md` under ~200 lines. Prose should be tight; no padded explanations.
- Detailed setup instructions belong in `docs/building.md`.
- Example run instructions belong in `docs/examples.md`.
- When you add or change a feature, update the relevant section in `README.md` (or the relevant `docs/` file) to reflect the change. Do not leave stale content.
- If you add a new `docs/` file, add a row for it in the "Further Documentation" table in `README.md`.

## Code documentation

Maintain clear, concise doc comments in code, especially for public APIs, classes, and module-level contracts. Prefer brief Doxygen comments that explain intent, parameters, return values, and failure modes.

## spec/ — project specifications

Design and plan documents live in `spec/`, one folder per project, never next
to the code. A project is a coherent piece of work with its own design and
plan: a subsystem (e.g. `spec/07_rendering/`) or a cross-cutting change (e.g.
`spec/18_architecture_migration/`).

```
spec/
  INDEX.md                 one row per project: status, summary, topics
  01_core_architecture/
    DESIGN.md
    PLAN.md
  02_<descriptive_name>/
```

- **Folder names:** two-digit number in start order, underscore, short
  snake_case description. Never renumber or rename an existing folder.
- **`spec/INDEX.md`:** one row per project: folder, status, one-sentence
  summary, topics (including the source directories it covers). Keep it
  short enough to read in full.
- **Which files to read:** `spec/INDEX.md` first, then only the folder of the
  project you work on plus folders whose topics match the code you change.
  `spec/01_core_architecture/DESIGN.md` holds the project-wide architectural
  decisions; every other design builds on it.
- **A new project:** create the next-numbered folder when the user asks for a
  design or plan for new work. Its `DESIGN.md` links to earlier projects'
  documents rather than copying them. A small change to an existing
  subsystem updates that subsystem's `DESIGN.md` instead.
- **Links:** cite files by path, e.g. `spec/07_rendering/DESIGN.md`'s
  "Renderer backends" section (or "section N" in numbered documents).

### DESIGN.md — project architecture

Purpose and scope, key abstractions, public API contract, and the *why*
behind non-obvious decisions. Do not restate what the code says.
Read it before changing code it covers; update it after any change to the
architecture, public API surface or a key design decision, and keep its
`spec/INDEX.md` row in step. Create it only when asked (the `/design` skill
runs an interactive design session).

### PLAN.md — implementation plan

An intro pointing to `DESIGN.md`, then numbered steps, each with **Goal**,
**Deliverables** and **Tests**, ending with **Completion Criteria**. Follow the
steps in order; update the plan *before* diverging from it; record each
step's result (status tag) when done. Create it only when asked. Older
implemented projects may have no `PLAN.md`; do not write one after the fact.

## Startup reading

At the start of every new conversation, always read `README.md` and `spec/INDEX.md` to understand the project's structure and goals. When task-specific details are needed, read the relevant `spec/` folder, the relevant `docs/` file and the in-code documentation.

## Tests

Always write automated tests validating any new or modified behavior. Maintain and update tests alongside code changes; tests should be concise, deterministic, and focused on public behavior.

# Whish Coding Style Guide for Claude Code Assist

Use this guide when generating or editing code in this repository.

## General

- Match the style already used in nearby files first.
- Keep changes minimal and focused; do not reformat unrelated code.
- Preserve existing public API names and behavior unless explicitly requested.
- Prefer readable, explicit code over clever shortcuts.
- Use ASCII by default.

## C++ Style (Primary)

### Formatting

- Follow `.clang-format` exactly.
- Use 2-space indentation, never tabs.
- Keep line length around 80 columns.
- Use attached braces (`if (...) {`, `class X {`, `namespace N {`).
- Use one space before control statement parentheses (`if (...)`, `for (...)`).
- Use pointer alignment on the left (`Type* ptr`).
- Let includes be sorted by formatter rules.

### File Structure

- Start files with the MIT license header used in this repo.
- Add `@file` and `@brief` Doxygen comments for public headers and key sources.
- Use section dividers for readability in larger files (for example: `// ── Section ──`).

### Includes

- In headers/sources, keep project includes grouped before standard library includes.
- Prefer explicit includes over relying on transitive includes.

### Naming

- Keep namespace style as `bdg::wish::...` and close with a namespace comment.
- Follow existing naming in each subsystem
- Use trailing underscores for private member fields (`running_`, `mtx_`).
- Use descriptive local names (`payload_bytes`, `request_id`, `workers_mutex_`).

### API and Error Handling

- Prefer clear contract comments on public methods (`@param`, `@return`, failure behavior).
- Use `std::runtime_error` (and derived errors) for C++ error reporting where appropriate.
- At C ABI boundaries, catch all exceptions and convert to error codes/null handles.
- For optional results, prefer `std::optional` over sentinel values.

### Concurrency

- Use standard primitives (`std::mutex`, `std::lock_guard`, `std::shared_mutex`, atomics).
- Keep lock scope tight.
- Use condition variables with explicit shutdown/stop flags.

## Testing Style (GoogleTest)

- Use `TEST` / `TEST_F` with descriptive suite and test names.
- Prefer `ASSERT_*` for preconditions and `EXPECT_*` for subsequent checks.
- Group tests with clear section banners in larger test files.
- Keep tests deterministic and avoid timing-sensitive flakiness where possible.

## Python/C#/Java Binding Style

- Maintain consistent formatting and naming (snake_case for Python, PascalCase for C#/Java).
- Ensure public APIs have clear documentation (docstrings or XML comments).

## The bison library

The `extern/bison` submodule (also checked out at `d:\github\bison`) is a first-party
dependency and **may be modified**. When a wish feature requires a missing bison capability
(a new hook, a template helper, a new transport primitive, etc.):

1. Identify the minimal change needed in bison.
2. Propose the change to the user with a clear rationale before implementing.
3. Once approved, apply the change to `d:\github\bison`, commit it there, then update
   the wish submodule to reference the new bison commit.

Follow the same coding style and documentation standards as the rest of bison (see the bison
source for conventions). Do not modify bison unilaterally — always get explicit approval first.

### Updating the submodule after a bison commit

**Never commit directly inside `d:\github\wish\extern\bison`.** That checkout is the
submodule working tree; committing there creates an orphan commit on a detached HEAD
that diverges from `d:\github\bison`'s `main` branch. When wish is later pushed,
git cannot reconcile the two histories and rejects the push as non-fast-forward.

The correct sequence after committing a bison change at `d:\github\bison`:

```
# 1. Push bison main so the new commit exists on the remote.
git -C d:/github/bison push origin main

# 2. In the submodule checkout, fetch and detach HEAD at the new commit.
git -C d:/github/wish/extern/bison fetch origin
git -C d:/github/wish/extern/bison checkout <new-sha>

# 3. Stage the updated submodule pointer in wish and commit.
git -C d:/github/wish add extern/bison
git -C d:/github/wish commit -m "..."
```

Step 1 must come before step 2 so the new SHA is available on the remote when wish is
eventually pushed.

## Automation: debugging and testing genie's UI/rendering

genie reuses wish's optional automation module (`extern/wish/src/automation/`,
gated by `WISH_ENABLE_AUTOMATION`, requires `WISH_ENABLE_WEB=ON` and/or
`WISH_ENABLE_SDL3=ON`/genie's own SDL3 backends) through **two** independent
implementations, one per renderer family: the browser-based path below
(`--renderer web_deferred`, `spec/07_rendering/DESIGN.md`), and native (in-process, no
transport) automation on `sdl3_gpu_renderer`/`sdl3_gl_renderer` via
`genie_create_windowed()` — see "SDL3 native automation" further down. Both
let an agent *see and drive* the running genie app instead of reasoning
about render code and guessing at runtime state: query the live widget
tree, take a real screenshot of exactly what the renderer produced, and
inject mouse/keyboard input. Full protocol/architecture:
`extern/wish/src/automation/DESIGN.md`; the agent-facing usage patterns
(gotchas, workflows, Python API table) for the *browser* path are in
`extern/wish/CLAUDE.md`'s own "Automation" section — read that first, this
section only covers what's genie-specific.

**Use this whenever you are debugging a visual/rendering bug (e.g. a flip,
wrong color, misplaced widget), verifying a render fix, or writing an e2e
regression test** — a screenshot of the real WebGL2 output is much stronger
evidence than re-reading `genie_ui_renderer.cpp` and reasoning about clip-space
math by hand.

### Key difference from a generic wish app

The `genie` binary already contains both halves: a `genie::server`
(`app/main.cpp`) and its own `genie::client` (`app/app_client.cpp`) over
the in-memory transport — there is no separate RMI client process to start.
Launching the binary itself already opens and renders a project's scene
(default: the demo project's hub; pass `--mode=game --scene=scenes/<name>.scene`
to go straight to one demo), so
`AutomationClient.launch(server_cmd=[...])` is enough on its own; skip the
"second RMI client" workflow described in `extern/wish/CLAUDE.md`.

### Build and run

```sh
cmake -S . -B build -DWISH_ENABLE_AUTOMATION=ON   # GENIE_ENABLE_WEB_DEFERRED
                                                    # and WISH_ENABLE_WEB already
                                                    # default ON (see CMakeLists.txt)
cmake --build build --target genie
```

```python
from wish.automation import AutomationClient   # extern/wish/bindings/python on sys.path

with AutomationClient.launch(server_cmd=[
        "build/app/genie", "--renderer", "web_deferred", "--web_port", "8099"]) as ui:
    tree = ui.get_tree()
    png = ui.screenshot()                 # exactly what web_deferred_renderer produced
    ui.click("some.dot.path")             # e.g. the "Render Mode" combo, "Wireframe" toggle
```

For one still frame of a scene no automation is needed:
`SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy build/app/genie --mode=game
--scene=scenes/lighting.scene --renderer=sdl3_gl --exit_after_frames=60
--screenshot=out.png` (native backends; `tools/demo_content/scenes/run_scene.sh`
rebuilds, bakes and screenshots a demo scene in one go).

`--renderer web_deferred`'s `render_mode` dispatch (`render_viewport()`,
`src/imgui/genie_ui_renderer.cpp`) is the same Forward/Deferred switch exposed
in the SDL3 GPU window's own "Render Mode" dropdown — toggle it the same way
via `click()` to reproduce a bug reported against either backend, since both
paths share `render_viewport_forward()`/`render_viewport_deferred()`.

### Playwright/browser setup in this environment

`playwright` (Python package) is already installed; a headless Chromium is
already configured. Screenshotting genie's window does **not** need a real X
server, Xvfb, or ImageMagick's `import` — those were dead ends tried before
finding this section (Xvfb's unix-socket dir is read-only in this container,
and `import` hangs/mis-parses `-window root` here). Always prefer
`AutomationClient.screenshot()` over any of those for this repo.

### SDL3 native automation

Unlike the browser path above, `sdl3_gpu_renderer`/`sdl3_gl_renderer`
automation is exposed directly on `genie_client_c.h`'s C ABI
(`genie_automation_*`) and, in Python, as methods on `genie.Session`
itself, reached via a **windowed** session (`Session(renderer="sdl3_gpu",
...)`) instead of the default headless one. A `Session` runs its
`genie::server` in-process and is already its RMI client, so there's no
"second client" step: the same `Session` object builds the scene (over
RMI) and drives/inspects the window (calling the in-process renderer
directly):

```python
from genie import Session

with Session(renderer="sdl3_gpu", title="genie automation demo") as s:
    scene_mgr = s.find_manager("scene_manager")
    # ... build/load a scene as usual ...
    tree = s.get_tree()
    png = s.screenshot()          # exactly what sdl3_gpu_renderer produced
    s.click("some.dot.path")
```

See `docs/building.md`'s "Running native automation (SDL3)" section for the
build flags, and `spec/07_rendering/DESIGN.md`'s "Automation" notes under
`sdl3_gpu_renderer`/`sdl3_gl_renderer` for how the screenshot readback works
on each backend. `sdl3_gpu_renderer` needs a real (or software, e.g.
`mesa-vulkan-drivers`' lavapipe) Vulkan device to open a window at all —
same prerequisite as running that backend normally, see "Build and run"
above.

## Claude Code Assist Behavioral Rules for This Repo

- Do not introduce broad stylistic rewrites.
- Do not change naming conventions in existing APIs.
- When adding new C++ files, mirror the RMI/core style in nearby files.
- When adding bindings/tests, mirror style from sibling binding/test files.
- If style is ambiguous, prefer consistency with adjacent code over generic defaults.