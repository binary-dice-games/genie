# Platformer — Game Design Document

What the game is; [TDD.md](TDD.md) says how it is built. Status: **approved,
first version built**. Numbers are starting values, to be tuned by playing.

## 1. Summary

- **Pitch:** run and jump through nine short levels, collect coins and three
  stars in each, bounce on enemies, and reach the flag.
- **Genre, view, session length:** side-scrolling platformer in the style of
  Mario; flat 2D, with scenery behind and before the level that moves at other speeds;
  1 to 2 minutes a level.
- **What this example teaches:** the import pipeline: finished art of another tool
  (sprite sheets, Tiled maps) that stays in its own files and is imported again
  whenever it changes; the side view, tilemaps, a character moved by physics, enemies and pickups as
  prefabs, sprite animation, triggers, a follow camera, parallax, a menu with
  level selection, saved progress.
- **First version:** all prefabs, the menu, and **two real levels**, *Meadow* and
  *Factory*. Levels 3 to 9 are copies of these two, to be replaced later.
- **Out of scope:** wall jumps (the kit has the frames), power-ups,
  swimming, bosses, choosing a character, two players, moving in depth.

## 2. Core loop

Run to the right, read what comes, jump. Coins mark the safe way and tempt off
it; the stars need a detour or a harder jump. Touching the flag ends the level and
shows what was collected, which invites another try for the missing stars.

## 3. Controls

| Action | Keyboard | Gamepad | Touch screen |
|---|---|---|---|
| Run | A / D, Left / Right | Left stick, D-pad | Stick at the lower left; it comes to where the finger goes down |
| Jump; hold for a higher one; again in the air for a second one | Space, W, Up | South button | Round button at the lower right |
| Pause | Escape, P | Start | Pause button |
| Menus | Mouse, or arrows and Enter | D-pad, South, East to go back | Tap |

The stick and the jump button show only on a touch screen, and not while a menu is open or a
gamepad is in use.

## 4. Mechanics

A *tile* is 16 pixels of the art. The hero is about 1.25 tiles wide and 1.75 high.

### Running and jumping

| Value | Now |
|---|---|
| Running speed | 7.5 tiles a second |
| Time to full speed, on the ground / in the air | 0.1 s / 0.2 s |
| Jump height: held / tapped | 4.25 tiles / about 1.5 |
| Second jump, in the air | 3.25 tiles more |
| Longest gap at full speed, with one jump | about 7 tiles; levels use at most 5 |
| Fastest fall | 20 tiles a second |
| Still jumps after leaving an edge (*coyote time*) | 0.1 s |
| Jump pressed too early still counts (*buffer*) | 0.1 s |

- The hero turns at once, and can be steered in the air.
- Letting go of jump while rising cuts the jump short.
- **Second jump:** once in the air, after a jump, a fall from an edge, a stomp or a spring. Landing gives it
  back. Just above the ground the button waits for the ground instead, for a full jump. No level needs it.

### Stomping and getting hurt

- **Falling onto an enemy** defeats it and bounces the hero up 2 tiles, or as high as
  a jump if the button is held.
- **Touching an enemy any other way**, a trap or a shot, costs one life. So does
  falling out of the level.
- The hero then flashes, disappears and comes back at the last checkpoint, and cannot
  be hurt for 1.5 seconds. Coins, stars and defeated enemies stay as they are.
- A level starts with 3 lives. Without lives: *Game Over*, retry or menu.

### Collecting

- **Coin:** 1. **Gem:** 5 coins, in places off the way. Each 100 coins give a life.
- **Star:** three in each level, one easy, one off the way, one hard.
- The best result of each level is kept: finished or not, most stars, most coins.

### Platforms

- **Solid ground and blocks** stop the hero from all sides.
- **Thin planks and bars** can be jumped through from below and stood on.

## 5. Objects

All are prefabs, configured in the Inspector, and work wherever they are placed.

### Hero, goal and pickups

| Prefab | Behaviour |
|---|---|
| Hero (the fox) | Section 4 |
| Goal flag (with the cup) | Unfurls when the hero touches it: the level is done |
| Checkpoint (white flag) | Unfurls at the first touch: the hero comes back here |
| Coin, gem (four colours), star | Turn; vanish with a flash when collected |
| Sign (golden arrow) | Points the way; decoration |

### Enemies

| Prefab | Behaviour | Stomp |
|---|---|---|
| Walker (the TV) | Walks its route to and fro; turns early if something is in the way | Defeats it |
| Hopper (the cactus) | Walks its route, and jumps 2.5 tiles every 2 seconds | Defeats it |
| Charger (the barrel) | Walks its route; sees the hero within 6 tiles at its height, charges at double speed; dazed for 2 seconds when it hits a wall | Defeats it only while dazed; else it just bounces the hero |
| Cannon (the elephant) | Stands; fires a ball every 2.5 seconds while the hero is within 12 tiles | Defeats it |
| Crusher (the red press) | Flies in place; drops when the hero is below, stays a moment, goes back slowly | Its top is safe to stand on, its spikes are not; cannot be defeated |
| Licker (the frog) | Walks its route; stops and shoots its tongue 3 tiles far | Defeats it |

### Traps and boxes

| Prefab | Behaviour |
|---|---|
| Spring | Throws the hero 7 tiles up |
| Spikes | Hurt; always out, or in and out every 2 seconds |
| Saw | Hurts; stands still, or moves along its *Path Follower* (*Playing* on) |
| Tesla coil | Hurts during its flash, 1 second of every 3 |
| Crumbling plank | Breaks 0.5 seconds after the hero steps on it; back after 3 |
| Boxes (wood, planks, metal) | Solid; hit from below or stomped they break after 1, 2 or 3 hits and throw out 1, 3 or 5 coins |

## 6. Levels and progression

| Level | Map | Taken from the kit's map | Size | New in it |
|---|---|---|---|---|
| 1 Meadow | grass, crates, stone pillars, green pattern behind | `1.tmx` | about 128 x 18 tiles | running, gaps, planks, spring, boxes; walkers, hoppers |
| 2 Factory | metal, hazard stripes, girders, blue pattern behind | `2.tmx` | about 128 x 18 tiles | crumbling planks, saw, coil; cannon, charger, crusher |
| 3, 5, 7, 9 | copy of Meadow | | | |
| 4, 6, 8 | copy of Factory | | | |

- The kit's maps are single screens of 32 x 18 tiles. A level is four such screens in a
  row: the kit's room rebuilt as one of them, and three new ones in its style.
- Every level: one idea shown safely, then used with danger, then with another;
  a checkpoint in the middle; the flag at the right end.
- **Every level can be chosen from the start**, so that all can be tried. A locked
  level needs only a condition, and the kit has the icon.

## 7. Screens and UI

```
 Main menu               Level selection            In a level
+--------------------+  +--------------------+  +--------------------+
|     PLATFORMER     |  |    SELECT LEVEL    |  | o 23  * * -   # 3  |
|                    |  |  [1]  [2]  [3]     |  |                    |
|      [ Play ]      |  |  ***  *--  ---     |  |                    |
|    [ Settings ]    |  |  [4]  [5]  [6]     |  |       (hero)       |
|     [ Credits ]    |  |  [7]  [8]  [9]     |  |  ############      |
|      [ Quit ]      |  |  [back]            |  |  ############      |
+--------------------+  +--------------------+  +--------------------+
```

- **Behind the menu** a piece of the Meadow drifts by.
- **Level selection:** nine numbered buttons with the stars reached and a check mark
  on finished levels.
- **HUD:** coins, the three stars, lives. Nothing else, but for the controls on touch screens.
- **Pause:** Resume, Restart, Settings, Main Menu; the game stands still.
- **Level done:** the cup, coins and stars collected, Next Level, Retry, Main Menu.
- **Game over:** Retry, Main Menu.
- **Settings:** music and effects volume, fullscreen. Saved between sessions.
- **Credits:** the engine, the game, CraftPix for the art.

## 8. Audio and feedback

The kit has no sounds; they are made for this game.

| Event | Seen | Heard |
|---|---|---|
| Jump, landing | jump and fall frames, dust | hop, soft thud |
| Coin, gem, star | flash | high blip, brighter for a star |
| Stomp | white flash, enemy drops out of the picture | squash |
| Hurt | white flash, ring, short stop | low buzz |
| Checkpoint, goal | flag unfurls; confetti at the goal | chime, fanfare |
| Spring, box, cannon | their frames, splinters | boing, crack, boom |
| Buttons | pressed frame | tick |

Music: one loop for the menu, one for each kind of level.

## 9. Done when

- [ ] From the menu each of the nine levels can be started, finished at its flag, and
      left; *Next Level* leads on.
- [ ] Meadow and Factory can be finished with all three stars, with keyboard and gamepad.
- [ ] Every enemy, trap, box and pickup of section 5 does what is written there.
- [ ] An enemy is never defeated by touching its side, and never hurts when stomped.
- [ ] The hero never gets stuck in or on tiles, and always jumps when the button is
      pressed on the ground.
- [ ] Moving through a level shows the tops and sides of blocks, and scenery before and
      behind it that moves at other speeds.
- [ ] Coins, stars and finished levels are still there after a restart of the game.
- [ ] Menus work with the mouse, the keyboard and a gamepad.
- [ ] The game keeps 60 frames a second in both levels.
