# Project extensions

C++ code in a project's `src/` folder is compiled into genie. Use it for
components and game logic specific to a genre or a game. Scripts
([scripting.md](scripting.md)) need no rebuild; try them first.

## Layout

```
projects/my_game/        usually its own git repository
  genie.project          required
  src/                   at least one .cpp
    extension.cpp
    extension.cmake      optional: extra libraries or definitions
  tests/*.cpp            optional GoogleTest files
```

Clone it into `projects/`, then configure and build as usual. CMake prints
`genie extension: <folder>` for each one. Every built-in extension is active,
whichever project is open.

## A minimal extension

```cpp
#include "src/extensions/extension.hpp"
#include "src/server/genie_context.hpp"

class my_extension : public bdg::genie::extension {
 public:
  const char* name() const override { return "my_game"; }
  void register_classes() override { /* register_component_class(...) */ }
  void on_tick(bdg::genie::context&, bdg::genie::scene&, float dt) override {}
};

GENIE_DEFINE_EXTENSION(my_extension)  // exactly once per extension
```

A complete example, a platformer player controller with Inspector fields and
ray-cast ground detection, is in
[tests/fixtures/extensions/platformer](../tests/fixtures/extensions/platformer/src/extension.cpp).

Component classes derive from `bdg::genie::component`, override `clone_ptr()`
and are registered with `register_component_class()`. Prefix class names with
the game's name: they share one namespace.

A component that needs an area or a path gets its fields, viewport handles and
script methods from one call: [shapes.md](shapes.md#in-c-extensions).

## Changing what an object shows

Use a component's setters (`pose->set_position()`, `sprite->set_color()`,
`sprite->set_image()`). After writing a field without one, say so, or the
change is not drawn until something else about the object changes:

```cpp
(*sprite)["emissive"_key] = 1.0f;
sprite->note_field_write("emissive"_key);
```

To find a missing call, run with the environment variable
`GENIE_CHECK_SPRITE_ITEMS=1`: drawing then stops with an error naming the
object and the field.

## Hooks

`register_classes`, `on_app_init`, `on_app_close`, `on_session_created`,
`on_session_destroyed`, `on_scene_start`, `on_tick`, `on_scene_stop`. When
each runs: [design, section 5](../spec/41_project_extensions/DESIGN.md).

Per-session state goes in `ctx.extensions->state<T>(*this)`, not in members of
the extension.

## CMake options

| Option | Default | Meaning |
|---|---|---|
| `GENIE_ENABLE_EXTENSIONS` | `ON` | `OFF` builds the plain engine. |
| `GENIE_PROJECTS_DIR` | `projects/` | Folder scanned for extensions. |
| `GENIE_DISABLED_EXTENSIONS` | empty | Folder names to leave out. |

## Troubleshooting

- **A new project is not picked up:** re-run `cmake -S . -B build`.
- **One extension does not compile:** add its folder name to
  `GENIE_DISABLED_EXTENSIONS`.
- **"unknown component class ... is inactive":** the scene uses an extension
  this build lacks. Its data is kept when the scene is saved.
- **Safety:** building runs the project's C++ and `extension.cmake`. Only
  clone repositories you trust.
