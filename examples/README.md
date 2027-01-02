# genie examples

Small complete games made with genie, to learn from and to start your own.
They use only the editor and Python scripts, no C++ extensions.

| Game | What it teaches | Status |
|---|---|---|
| [Chess](chess/docs/GDD.md) | Game UI and menus, clicking on the world, tilemaps, camera views, rules in scripts, a computer opponent, a host/client game, animation, mouse cursors, a post effect, a phone version | Playable. Ships the chess engine Sunfish (GPLv3) |
| [Billiards](billiards/docs/GDD.md) | Rigid bodies at a high step rate, collisions and triggers, a sprite shader that draws turning balls, aiming and pulling with the mouse, a preview of a physical movement, particles, sounds that follow the physics, other controls on a touch screen | Playable, with placeholder art |
| [Platformer](platformer/docs/GDD.md) | Importing sprite sheets and Tiled maps, parallax layers without a script, a double jump, gravity, collision layers and one-way planks, enemies that share a script and patrol along paths, checkpoints and lives, a menu with nine levels, saved results | Playable; levels 3 to 9 are copies of the first two |
| [Arcade](arcade/docs/GDD.md) | Up to four players at one screen with a device each; planned: tilemaps with raised floors, light and sight that walls stop, fog of war, many enemies from few prefabs | In work: menus, hero selection, scores, music and the first three of nine levels can be played. A party of heroes finds keys, powers and potions, opens doors, gates and chests, fights monsters in six strains, and collects what they drop before its torch dies |

## Running one

Play them in the browser: <https://binary-dice-games.github.io/genie/>. Every
folder here with a `genie.project` is published there from `main`
([how](../docs/releases.md#the-engine-in-the-browser)); playing over the
network needs the desktop engine.

From the repository root, after [building genie](../docs/building.md):

```sh
./build/app/genie --project=examples/<game>                     # open in the editor
./build/app/genie --project=examples/<game> --mode=game --rebake  # play
```

## What is in a game

```
examples/
  shared/             assets used by several games
  templates/          the documents every game starts from
  <game>/
    genie.project     the project: settings, startup scene, shared folder
    assets/           scenes, scripts, textures, sounds
    docs/
      GDD.md          game design: what the game is
      TDD.md          technical design: how it is built
      ART_GUIDE.md    how it looks and sounds, and its asset list
      NOTES.md        how it was built, step by step
      images/         screenshots for the notes
```

Agents working here: read [CLAUDE.md](CLAUDE.md).
