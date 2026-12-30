# Billiards — Game Design Document

What the game is; [TDD.md](TDD.md) says how it is built. Status: **waiting for
approval**. Points marked **(proposed)** were not in the request. Numbers are
starting values, to be tuned by playing.

## 1. Summary

- **Pitch:** 8-ball pool for two players at one computer, seen from above, with
  balls that really roll: their numbers and stripes turn with every movement.
- **Genre, view, session length:** sports, top view, 5 to 15 minutes a game.
- **What this example teaches:** rigid bodies, collisions and triggers; a sprite
  shader that draws a turning sphere; aiming and pulling with the mouse; a
  preview of a physical movement; game rules in scripts; game UI, settings, the
  animation system, sound.
- **Out of scope:** a computer opponent; **(proposed)** network play, side spin
  and other effects on the cue ball, jump shots, a clock, other billiard games,
  saved games.

## 2. Core loop

Look at the table, aim, pull the cue back, release, and watch the balls. Pocket a
ball of your own and you shoot again; miss or commit a foul and the other player
shoots. The game ends with the 8 ball, and the result window offers a rematch.

## 3. Controls

The mouse is all the game needs.

| Action | Mouse |
|---|---|
| Aim | Move the mouse: the cue ball will travel towards the cursor |
| Set the strength | Hold the left button and pull the mouse back, away from the target |
| Shoot | Release the left button |
| Cancel the shot | Right click while pulling, or push the mouse back to where the pull began and release |
| Place the cue ball (ball in hand) | Move it with the mouse, left click to put it down |
| Call the pocket for the 8 ball | Left click on a pocket; right click to choose again |
| Buttons, sliders | Left click, drag |

- **The aim is locked while the button is held**, so pulling changes only the
  strength. The cue draws back with the mouse, and a bar shows the strength.
- Only the movement along the line of the shot counts, and full strength is 180
  pixels of it. A pull of less than 8 pixels does not shoot.
- Nothing can be aimed while a ball moves.

## 4. Mechanics

### The balls

- A cue ball, solids 1 to 7, the black 8, and stripes 9 to 15. All have the same
  size and weight.
- They collide, bounce off the cushions and slow down until they stop. The next
  shot begins when all of them rest.
- They roll without slipping: a ball that travels its own circumference has
  turned once, around the axis its direction gives.
- A cue ball that hits another one full stops there, as in a *stun shot*. There is
  no follow, draw or side spin **(proposed)**.

| Value | Start with |
|---|---|
| Table | 36 x 18 balls wide, 6 pockets |
| Fastest shot | 90 ball widths a second |
| Slowing down | 8 ball widths a second, each second |
| Speed kept: ball on ball, ball on cushion | 95 %, 75 % |

### The preview

While aiming, the table shows where the shot goes:

- a line from the cue ball to the first thing it touches, and there a ring, the
  *ghost ball*, where the cue ball will be;
- a short line from the ball that is hit, in the direction it will take;
- a short line for the cue ball after the hit;
- when a cushion comes first, the line bounces once and goes on to the next thing
  it touches.

The two short lines are longer the more speed the ball gets: on a thin cut, the
ball hit gets a short one. A red ring means the ball would be hit first against
the rules. The preview ends there; it does not show a second collision.

**What the preview shows is what happens**: up to the first ball touched, the
real balls follow the lines to within 1 degree, and within 2 degrees at full strength.

### A game

1. **Rack:** the 15 balls in a triangle, the 8 in the middle, one solid and one
   stripe in the back corners, the others at random.
2. **Break:** the player places the cue ball behind the head line and shoots.
   Player 1 breaks in the first game, then the players alternate **(proposed)**.
3. **Open table:** nobody has a group until a player pockets a ball without a foul
   after the break. Its group is theirs: solids or stripes. If balls of both
   groups fall, the first one decides.
4. **Turns:** a player who pockets a ball of their group without a foul shoots
   again. Otherwise the turn passes. On an open table, any ball but the 8 counts.
5. **The 8 ball:** with the whole group pocketed, the player calls a pocket and
   shoots at the 8. No other shot has to be called **(proposed)**.

Pocketed balls stay down, also after a foul.

### Fouls

| Foul | When |
|---|---|
| Scratch | The cue ball falls into a pocket |
| Wrong ball first | The first ball hit is not of the player's group (on an open table: it is the 8; with the group cleared: it is not the 8) |
| No ball hit | The cue ball touches no ball |
| No cushion | After the hit no ball is pocketed and no ball touches a cushion |

After a foul the opponent has **ball in hand**: they place the cue ball anywhere
it touches nothing.

### The break has its own rules

| What happens | Then |
|---|---|
| Nothing is pocketed, and fewer than 4 numbered balls touch a cushion | The rack is set again and the opponent breaks |
| The 8 is pocketed | It returns to its spot, or the nearest free place behind it; the player shoots again |
| Scratch | The opponent places the cue ball behind the head line |
| The 8 and the cue ball are pocketed | Both of the above |

The groups are not decided by the break.

### End of the game

| Result | When |
|---|---|
| Win | The 8 falls into the called pocket, without a foul, when the player's group was cleared **before** this shot |
| Loss | The 8 falls too early, in the wrong pocket, or with a foul (scratch included) |
| Loss **(proposed)** | The player concedes in the menu |

There is no draw. A foul on the 8 that does not pocket it is a normal foul.

## 5. Objects

| Object | Behaviour |
|---|---|
| Table | Cloth, six cushions that balls bounce off, wooden frame, head line and foot spot |
| Pockets | Four in the corners and two in the long sides; a ball whose centre passes the edge falls in |
| Balls | Section 4; a pocketed ball shrinks into the dark of the pocket and appears in the tray |
| Cue | Points at the cue ball, draws back with the pull, strikes, and fades while the balls move |
| Preview | Lines, ghost ball |

## 6. Match flow

Main menu, *Start Game*, game, result, rematch or main menu. There is one table
and no levels. Below the names stand the games each player has won since *Start
Game* **(proposed)**.

## 7. Screens and UI

### Main menu

Start Game, Settings, Credits, Quit. Behind them, a few large balls roll slowly
over the dark cloth: the ball shader, seen from near.

### Game

```
+----------------------------------------------------------------+
| [Menu]  PLAYER 1   o o o o o o o | 8 |  o o o o o o o  PLAYER 2 |
|            1       Player 1: solids. Your shot            0     |
|   ()==========================()==========================()   |
|   ||           |                                          ||   |
| ^ ||           |                       o                  ||   |
| # ||           |   ____cue              o o               ||   |
| # ||           |       O - - - - -( )   o o o             ||   |
| # ||           |                        o o               ||   |
| v ||           |                       o                  ||   |
|   ||           |                                          ||   |
|   ()==========================()==========================()   |
+----------------------------------------------------------------+
```

- **Top:** each player's name and tray with the balls of their group: bright when
  still on the table, dark when pocketed. The player to shoot is highlighted.
  Before the groups are decided the trays are empty.
- **Status line:** whose shot it is and what they must do: *Break*, *Open table*,
  *Solids*, *Call a pocket for the 8*, *Ball in hand*.
- **Left:** the strength bar, filled while pulling.
- **Message:** a short banner over the table for a foul with its reason, for the
  groups, and for a new turn. It never blocks the mouse.
- **Menu:** Resume, Settings, Concede (asks to confirm), Main Menu. The balls stand
  still while it is open.

### Settings

Reached from the main menu and the game; saved between sessions.

| Setting | Options |
|---|---|
| Music, effects volume | sliders |
| Fullscreen | on, off |
| Cloth **(proposed)** | green, blue, red, grey |
| Preview **(proposed)** | full, only the line to the first ball, off |

### Credits

Who made what: the engine, the game, the art, sounds and font.

### Result

When the game is decided the balls come to rest. Then the table darkens and a
window opens with a short animation (about 3 seconds): a large 8 ball rolls in
from the left, turning as it goes, and stops in the middle; the title drops in,
*Player 1 wins*; the trophy rises and confetti falls. Below stand the reason
(*8 ball in the called pocket*, *Player 2 pocketed the 8 too early*, ...), the
number of shots, and the buttons Rematch and Main Menu.

## 8. Audio and feedback

| Event | Sound |
|---|---|
| Cue hits the ball | tap, louder with the strength |
| Ball on ball | click, louder with the speed |
| Ball on cushion | dull thud, louder with the speed |
| Ball falls into a pocket | drop and a short roll |
| Foul | low double note |
| Groups decided, pocket called | light chime |
| Win | fanfare |
| Button hover, button click | tick, click |

Music: one calm loop for the menu, one quieter loop for the game.

## 9. Done when

- [ ] A whole game can be played from the menu to the 8 ball, and a rematch started,
      with the mouse alone.
- [ ] Every foul, break rule and result of section 4 is detected and shown with its
      reason.
- [ ] The first ball hit leaves within 1 degree of the preview up to two thirds of the
      pull, and within 2 degrees at full strength.
- [ ] No ball passes through another ball or a cushion, also on the hardest break.
- [ ] Numbers and stripes turn with the balls without a jump, in every direction, and
      stand still when the ball does.
- [ ] A shot can be aimed, pulled, cancelled and played without reading instructions.
- [ ] The result window shows the right winner and its animation.
- [ ] Settings show at once and survive a restart.
- [ ] Every event of section 8 can be heard.
- [ ] The game keeps 60 frames a second during the break.
