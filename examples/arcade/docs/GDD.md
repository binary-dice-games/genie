# Arcade — Game Design Document

What the game is; [TDD.md](TDD.md) says how it is built. Status: **approved**.
Numbers are starting values, to be tuned by playing. What was decided is in
[section 10](#10-decisions).

## 1. Summary

- **Pitch:** up to four heroes on one screen fight their way down a dark dungeon: throw
  weapons, smash the buildings the monsters pour out of, find keys, open doors, take
  the stairs down, and **collect as many points as they can before their torch dies**. Nine levels, one torch.
- **Working title in the game:** *Nine Floors Down*.
- **Genre, view, session length:** arcade action in the style of *Gauntlet* (1985), seen from
  above; 3 to 4 minutes a level, half an hour for a whole run.
- **What this example teaches:** tilemaps with raised floors, ramps and columns; a dark world lit by
  torches and by the heroes; walls that stop light and sight; monsters that are drawn only
  while somebody sees them; fog of war; local multiplayer; many enemies from few prefabs,
  varied by size and color.
- **Out of scope:** network play, close combat, inventories, an experience system,
  generated levels, heroes who hurt each other, a split screen.

## 2. Core loop

See a little of the dungeon, decide where to go, fight through what comes out of the dark.
**Monsters never stop coming while their building stands**, so the players must push forward
to the building instead of holding a corner. Keys open doors to treasure, power-ups and the
way on. What falls out of monsters and buildings has to be fetched, and the torch burns all the while: going on gives time,
detours give points. That is the choice in every level.

## 3. Controls

One stick and two buttons for each player. Any mix of up to four of these can play:

| Action | Keyboard, left | Keyboard, right | Gamepad (each) | Touch screen (one player) |
|---|---|---|---|---|
| Walk, and look that way | W A S D | Arrows | Left stick, D-pad | Stick at the lower left |
| Throw; hold to go on | Space | Right Ctrl | South, right trigger | Large button |
| Use a potion | E | Right Shift | East | Small button |
| Join, in the hero selection | Space | Right Ctrl | South | The same button, smaller |
| Pause | Escape | Escape | Start | Pause button |

- A hero **stands still while throwing** and turns with the stick, as in the original: whoever
  shoots does not run away.
- Menus work with every device; the pause belongs to whoever opened it.

## 4. Mechanics

A *cell* is 16 pixels of the art. A hero is about one cell wide and high. The screen shows
about 26 x 15 cells.

### Walking and throwing

| Value | Now |
|---|---|
| Walking speed | 5 cells a second |
| Weapon speed | 15 cells a second |
| Time between two throws | 0.25 s |
| Weapons of one hero in the air | 2 |
| Directions: walking / throwing | any with the stick, 8 with the keys / 8 |

- **Eight directions, four pictures.** Walking and throwing work along the diagonals too, no faster than straight.
  The figure then shows its side picture; the weapon itself is turned to where it flies.
- **A weapon flies straight until it hits** a monster, a building, a wall, a door or a crate. It passes
  through the other heroes.
- Only two weapons in the air: who stands close to the target throws faster. Courage pays.
- Monsters and buildings block the way; heroes do not block each other.

### Health, and falling

- A hero has 100 health. A hit costs the monster's strength less the hero's armor, at least
  1. Then the hero flashes and cannot be hurt for 0.5 seconds.
- At 0 the hero falls and leaves a gravestone. **If any other hero reaches the stairs, the
  fallen one is back at the next level** with 50 health.
- When all have fallen the game is over.
- Health carries over from level to level. Only food and potions bring it back.

### Monsters and their buildings

- A building sends out a monster every 3 seconds while a hero is within 20 cells of it, and
  while **fewer than its limit** of its own monsters are alive: 4, and 2 more for each player after the first.
  A burrow sends three rats every 6 seconds, up to 6. Nothing comes out while its door is blocked.
- There are never more than 80 monsters in a level: then the buildings wait.
- **Heroes hold their ground.** A crowd cannot push a hero away, but a hero who walks pushes through it.
- Buildings are destroyed by throwing at them. They show the damage in three stages and then
  collapse; the monsters already outside live on.
- Each building makes one kind of monster.

### Dark, light and sight

- The dungeon is dark. Each hero carries a light, torches burn on walls and floors. Some torches are
  cold: **touching one lights it** for the rest of the level.
- Walls, closed doors, columns and buildings stop light *and* sight.

| A place | Looks |
|---|---|
| Never seen by any hero | Black: nothing is drawn |
| Seen before, not now | Gray, blurred and dim; its monsters and items are not shown |
| Seen now | In color, as the light falls |

- **A monster is shown only while a hero sees it**: in reach of light and with no wall between. Something
  in the dark is heard, not seen.
![A room in the trial map](images/00_view.png)

*Made in the engine while designing, with stand-in tiles: in color what is seen now, gray what is remembered.*

- All heroes share what they see. Opening a door shows the room behind it at once.

### Floors and ramps

- A level has the ground and, in places, one or two raised floors, joined by ramps and stairs.
- Heroes and monsters may **drop off an edge** without harm; the way up is the ramp.
- Weapons stay on the floor they were thrown on and drop over its edge, so a hero on a platform
  can hit what is below; from below one must climb.

### Keys and doors

- Keys belong to the **whole party**. Touching a locked door with a key opens it and uses the key up.
- Every level has at least as many keys in reach as doors on the way to the stairs: nobody can get stuck.
- Gates have no lock. A lever somewhere in the level opens them.

### Points

**Points lie on the floor.** Killing gives none: who wants them has to walk there and pick them up, whoever did the killing.

| Dropped by | What | Worth |
|---|---|---|
| Monster | Coins; 7 in 100 also drop food | 10 to 250 (section 5). Gone after 15 seconds; they blink before |
| Building | A treasure, and a torch | 100, 200 or 300, by its strength. They stay |
| The level | Coins, treasure | 50, 200 |

### The torch

- **The party has one torch for the whole run.** It begins with 2:00 and never stops burning while somebody is in a level.
- **More time:** finishing a level (section 6), and every torch one picks up: 20 seconds. Each building leaves one. Monsters
  leave none, as they never stop coming.
- **In the last minute it dies slowly.** The light of the heroes dims, and light and view shrink evenly to about a third. In the last
  10 seconds it flickers. A new torch brings all of it back at once.
- **At 0:00 it is dead:** all torches on the walls go out, and the run is over. The points collected until then count.
- A level ends when **all living heroes** have taken the stairs; who goes first waits below and is safe.

## 5. Objects

### Heroes

All play the same. They differ a little in numbers:

| Hero | Throws | Speed | Strength | Armor | Magic |
|---|---|---|---|---|---|
| Knight | sword | 5.0 | 2 | 3 | 1 |
| Barbarian | axe | 4.6 | 3 | 1 | 1 |
| Mage | fireball, which glows | 5.0 | 2 | 0 | 3 |
| Archer | arrow | 5.8 | 1, but 3 in the air | 1 | 2 |

*Strength* is the damage of a throw, *magic* multiplies that of a potion. Two players may take the
same hero; a ring under the feet in the player's color tells them apart.

### Monsters

All walk towards the nearest hero they can reach. They wake when they see a hero within 8 cells, or when a weapon hits
them. A few sleep so deeply that only a hit wakes them (capital letters in a plan).

| Monster | Health | Hits for | Speed | Points | Special |
|---|---|---|---|---|---|
| Rat | 1 | 4 | 5.5 | 10 | Comes in packs |
| Goblin | 2 | 6 | 3.5 | 20 | |
| Orc | 4 | 10 | 3.0 | 40 | |
| Shaman | 3 | 8 | 2.5 | 50 | Keeps 6 cells away and throws fireballs, which light up the walls |

**Strains.** The same four, varied by size and color. A strain changes numbers only, and its look
says so: larger is tougher, and the color is always the same for the same strength.

| Strain | Size | Color | Health | Hits for | Speed | Points | From level |
|---|---|---|---|---|---|---|---|
| Young | 0.75 | paler | half | half | x 1.2 | half | 1 |
| Common | 1 | as drawn | x 1 | x 1 | x 1 | x 1 | 1 |
| Cave | 1.25 | blue | x 2 | x 1.25 | x 1 | x 2 | 3 |
| Fire | 1.25 | orange, glows | x 2 | x 2 | x 1.1 | x 3 | 5 |
| Giant | 2 | violet | x 6 | x 2 | x 0.7 | x 5 | 6 |
| **The King** (orc) | 3 | gold | 120 | 25 | 2.5 | 2500 | 9 |

### Buildings

Two by two cells. Health 10, 20 or 30, by the strain they make.

| Building | Makes | Look |
|---|---|---|
| Burrow | Rats | Heap of earth and bones with a hole |
| Hut | Goblins | Round hut of hides and sticks |
| Barracks | Orcs | Timber house with an iron door |
| Shrine | Shamans | Standing stones with a fire, which gives light |

### Pickups

Taken by touching: it rises for a moment, so that all see what it was. **What a hero has no use for stays there** for the
others: food when he is whole, a fourth blue potion, a power he has three times.

| Pickup | Effect | Lasts |
|---|---|---|
| Food | 25 health. A weapon that hits it destroys it | |
| Red potion | All health | |
| Blue potion | Carried, up to 3, also to the next level. Used: a flash, and 5 damage times *magic* to every monster the party sees | |
| Whetstone | Strength +1 | until the hero falls, also in the next levels; at most +3 |
| Shield | Armor +1 | the same |
| Quiver | One more weapon in the air | the same |
| Boots | Speed +10 % | the same |
| Lantern | The hero's light reaches half as far again | this level |
| Star | Cannot be hurt | 8 seconds |
| Map | Shows the whole level, gray | this level |
| Key, coins, treasure | Section 4 | |

### The dungeon

| Object | Behaviour |
|---|---|
| Door, wide door | Locked; opens with a key. Stops weapons, light and sight while closed |
| Gate and lever | The gate lets light and sight through, but nobody and no weapon. Touching the lever opens it for good |
| Chest, of wood or iron | Opens at a touch; what is in it falls out in front. Iron ones hold the better things |
| Crate, pot | Break after one hit; some hold coins or food |
| Spikes | In and out every 2 seconds; 10 damage, less the armor, to heroes *and* monsters, once each time they come out |
| Torch, cold torch | Section 4, *Dark, light and sight* |
| Stairs down | The way on: steps into a shaft in the floor, and one walks down them. A pale light shines out |

## 6. Levels and progression

| # | Name | Cells | Torch | New in it | Buildings |
|---|---|---|---|---|---|
| 1 | The Cellar | 40 x 32 | 1:00 | walking, throwing, one key, one door; rats | 2 burrows |
| 2 | Goblin Market | 44 x 36 | 1:15 | columns, chests, cold torches; goblins | 2 burrows, 2 huts |
| 3 | The Balcony | 44 x 44 | 1:30 | **raised floor, ramps**, dropping down; cave strain | 4 |
| 4 | Barracks | 52 x 40 | 1:30 | levers and gates, spikes; orcs | 5 |
| 5 | The Dark Hall | 48 x 48 | 1:45 | hardly any torch burns; fire strain, which glows | 6 |
| 6 | Shrine | 52 x 44 | 1:45 | shamans on platforms; giants | 6 |
| 7 | The Well | 48 x 56 | 2:00 | **two raised floors** around a deep middle | 7 |
| 8 | Maze of Gates | 60 x 48 | 2:00 | everything, in a maze; few keys | 8 |
| 9 | The King's Floor | 56 x 56 | none | the King carries the key to the last stairs | 9 |

- **Torch:** the time that finishing the level adds. First guesses, until you have played them.
- Every new thing is shown alone and safely first, then with enemies.
- **Ways are two cells wide or more.** Giants and the King fit through two cells. Through a single one no monster finds
  its way: a hole for heroes and weapons only.
- **The King** sleeps in his hall behind two gates, each with its lever in another wing. A hit does not stop him, as it
  stops the others. His music begins when he wakes.
- **Look:** levels 1 to 3 blue-gray stone and warm torches, 4 to 6 greenish stone, 7 to 9 violet stone and cold
  blue torches. The same tiles, tinted.
- **More players, more enemies:** each player after the first raises the limit of every building by 2.
  Health and damage stay as they are.
- **Won:** the last stairs. **Over:** the torch is dead, or all heroes have fallen. Both lead to the score table.
- The party is saved at the beginning of each level. *Continue* goes on from there; a lost run cannot be continued.

## 7. Screens and UI

```
 Title                     Hero selection                 In a level
+----------------------+  +----------------------+  +----------------------+
|   NINE FLOORS DOWN   |  |  P1    P2    P3   P4 |  |1 KNIGHT 2 MAGE  3    |
|                      |  |[knight][mage] join join| |###---   ####--  join |
|  [ New Game ]        |  | < >   < >   SPACE  A |  |  1250     980   2:14 |
|  [ Continue ]        |  |                      |  |                 k 2  |
|  [ Scores ]          |  | speed    ###-        |  |     (the dungeon)    |
|  [ Settings ] [Quit] |  | strength ##--        |  |                      |
|  knights walk by     |  | READY   ready?       |  |                      |
+----------------------+  +----------------------+  +----------------------+
```

- **Hero selection:** each player joins with their own *Throw* button, chooses left and right, and presses it
  again when ready. The game starts when everyone who joined is ready.
- **Level title:** "3 - THE BALCONY" for 2 seconds on black, then the light opens.
- **HUD, at the top:** for each player the color, hero and health, **and the points below the name**; potions and power-ups;
  at the right the party's keys and how long the torch still burns, red in the last 30 seconds. An empty place says *join*: a player can **join at any time**.
- **Camera:** all heroes share one picture. It follows their middle, and nobody can walk out of it.
- **Level done:** for each hero the points of this level and in all, and the time the torch gains. *Throw* goes on to the next level, or ten seconds do.
- **Game over / You did it:** the score; who is among the best ten enters three letters with the stick.
- **Scores:** the ten best heroes: letters, hero, level reached, points.
- **Continue:** the same selection, with the heroes of the saved run: who joins first is player 1. Who does not join again is out.
- **Pause:** Resume, Settings, Give Up (ends the run), Main Menu (it can be continued from the beginning of the level). A lost gamepad pauses, too. **Settings:** music and effects volume, brightness, fullscreen.

## 8. Audio and feedback

The kit has no sounds; they are made for this game. What happens in the level is heard from its place.

| Event | Seen | Heard |
|---|---|---|
| Throw | attack frames | a swish, one for each weapon |
| Hit, monster falls | white flash; its death frames, blood | thud, squeak or grunt |
| Building hit, destroyed | dust; stones fly, the picture shakes | crack; crash |
| Hero hurt, fallen | red flash, the lost part of the bar is white for a moment; gravestone | grunt; a low bell |
| Health under 25 | the bar blinks, the hero's light flickers | heartbeat |
| Food, power-up, key, coin | sparkle, its name rises | a chime for each kind |
| Door, gate | swings open, the light spreads | creak, chain |
| Blue potion | a white wave of light from the hero | boom |
| The last minute; 30 seconds; 0:00 | light and view shrink; the time turns red; all torches go out | crackling; ticking; a gong |
| Monsters near but unseen | | their voices, from their side |

Music: title, three for the dungeon (one for each three levels), the King, game over.

## 9. Done when

- [x] One to four players, in any mix of keyboard and gamepads, can join, play and leave, each
      moving only their own hero.
- [ ] All nine levels can be finished one after the other, alone and with four. *Each was walked by the test player alone, without
      monsters, and its stairs lead to the next. To do by people: with monsters, and with four.*
- [x] No building ever has more monsters alive than its limit, and none sends any once destroyed.
- [x] No monster is ever seen behind a wall, in the dark or in a gray area.
- [x] What was never seen is black, what was seen is gray and blurred, also on raised floors.
- [x] Light and shadows stop at walls and doors, and change when a door opens.
- [x] Heroes and monsters use the ramps; both can be on a raised floor and under its edge at once.
- [x] No level can become impossible, whatever order keys and doors are used in.
- [x] Each strain is told from the others at a glance.
- [x] Points come only from what is picked up, and are shown under the name at once.
- [x] Light and view shrink in the last minute of the torch, and a new torch brings them back.
- [x] The points on the result screen add up; the ten best are still there after a restart.
- [ ] With 80 monsters on screen and four heroes the game keeps 60 frames a second. *The scripts keep to their time (`horde`);
      the picture is to be measured on a real graphics card.*

## 10. Decisions

You chose the proposal at every point, and changed 2 and 6 after step 6.

| # | Question | Decided | Not taken |
|---|---|---|---|
| 1 | Does a hero stand still while throwing? | Yes, as in *Gauntlet* | Walk and throw, looking in the direction held when throwing began |
| 2 | What happens at 0:00? | The torch of the party is dead, and the run is over. One clock for the run, not one for each level | Torches go out, health drains, the level goes on |
| 3 | Fallen heroes | Back at the next level, if another one gets there | Back after 15 seconds; or a few lives each |
| 4 | Keys | Shared by the party | Each hero has their own, as in *Gauntlet* |
| 5 | Power-ups | Kept until the hero falls | End with the level; or after some seconds |
| 6 | Score | Each hero has their own, from what they pick up, and the table lists heroes | One score for the party; points for a kill |
| 7 | The fourth hero: the kit has no barbarian | Made from the knight's frames ([art guide](ART_GUIDE.md#the-barbarian)) | Three heroes |
| 8 | How many levels at first? | 1 to 3, then your review, then 4 to 9 | All nine at once |
| 9 | The King at the end | Yes: a large orc with a key, no new mechanic | Only the stairs |
