# Billiards — Game Design Document

What the game is; [TDD.md](TDD.md) says how it is built. Status: **approved**.
Numbers are those of the game now, still to be tuned by playing.

## 1. Summary

- **Pitch:** 8-ball pool for two players at one computer, seen from above, with
  balls that really roll and spin: their numbers and stripes turn with every movement.
- **Genre, view, session length:** sports, top view, 5 to 15 minutes a game.
- **What this example teaches:** rigid bodies, collisions and triggers; a sprite
  shader that draws a turning sphere; aiming and pulling with the mouse; a
  preview of a physical movement; game rules in scripts; game UI, settings, the
  animation system, sound.
- **Out of scope:** a computer opponent; network play, jump shots, a clock, other billiard games,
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
| Choose where the cue hits the ball | Click or drag on the large cue ball at the right |
| Raise the cue | Drag the handle of the arc below it |
| Hit the middle with a flat cue again | Right click on either |
| Cancel the shot | Right click while pulling, or push the mouse back to where the pull began and release |
| Place the cue ball (ball in hand) | Move it with the mouse, left click to put it down |
| Call the pocket for the 8 ball | Left click on a pocket; right click to choose again |
| Buttons, sliders | Left click, drag |

- **The aim is locked while the button is held**, so pulling changes only the
  strength. The cue draws back with the mouse, and a bar shows the strength.
- Only the movement along the line of the shot counts, and full strength is 180
  pixels of it. A pull of less than 8 pixels does not shoot.
- Nothing can be aimed while a ball moves.

### On a phone

A finger does not hover and has no second button, so aiming and pulling are separate:

| Action | Touch |
|---|---|
| Aim | Drag anywhere on the table: the cue turns as the finger goes around the cue ball, finer the farther away it is. A tap points the cue there |
| Set the strength, shoot | Push the bar at the left up, let go |
| Cancel the shot | Bring the bar back to the bottom |
| Spin, raise the cue | Drag on the large ball or the arc, which are larger where there is room. The middle of the ball catches the dot |
| Place the cue ball | Drag it, let go |
| Call the pocket for the 8 ball | Tap it; tap another one to choose again |

Buttons and windows are larger, and the picture fills the screen.

## 4. Mechanics

### The balls

- A cue ball, solids 1 to 7, the black 8, and stripes 9 to 15. All have the same
  size and weight.
- They collide, bounce off the cushions and slow down until they stop. The next
  shot begins when all of them rest.
- **They slide first, then roll.** A ball spins and moves independently of each other;
  the cloth rubs on it until the two agree, and from then on it rolls: one turn for each
  circumference.
- Balls do not rub on each other: a hit passes on speed, not spin.

| Value | Now |
|---|---|
| Table | 36 x 18 balls wide, 6 pockets |
| Fastest shot | 90 ball widths a second |
| Slowing down, rolling | 4 ball widths a second, each second |
| Rubbing of the cloth while sliding | 40 ball widths a second, each second |
| Speed kept: ball on ball, ball on cushion | 98 %, 75 % |

### Spin

Where the cue hits the ball decides how it spins. The point can be up to half a radius
from the middle, and the cue can be raised from flat to 75 degrees. Both return to the
middle and flat after each shot.

| Hit | Effect | At 40 ball widths a second |
|---|---|---|
| Above the middle | *Follow*: after a full hit the cue ball runs on | 18 ball widths |
| In the middle | It nearly stops where it hit | 2 to 3 ball widths |
| Below the middle | *Draw*: it comes back | 12 ball widths back |
| Left or right | *Side spin*: it leaves a cushion at another angle | up to 25 degrees, at 30 widths a second |
| Left or right with the cue raised | *Swerve*: the way curves to that side | 13 ball widths aside at 30 degrees, on a way of 47, if the table were as long |

- The effect wears off on the way: a slow ball far from its target already rolls.
- A raised cue pushes the ball partly into the table: the shot is weaker, at 60 degrees by
  half. The ball never jumps.

### The preview

While aiming, the table shows where the shot goes:

- a line from the cue ball to the first thing it touches, curved when the shot is,
  and there a ring, the
  *ghost ball*, where the cue ball will be;
- a short line from the ball that is hit, in the direction it will take;
- a short line for the cue ball after the hit, which shows follow and draw;
- when a cushion comes first, the line bounces once and goes on to the next thing
  it touches; side spin changes the angle.

The two short lines are longer the more speed the ball gets: on a thin cut, the
ball hit gets a short one. A red ring means the ball would be hit first against
the rules. The preview ends there; it does not show a second collision.

**What the preview shows is what happens**: up to the first ball touched, the
real balls follow the lines to within 1 degree, within 2 degrees at full strength, and within
about 3 degrees on a curve or over a cushion.

### A game

1. **Rack:** the 15 balls in a triangle, the 8 in the middle, one solid and one
   stripe in the back corners, the others at random.
2. **Break:** the player places the cue ball behind the head line and shoots.
   Player 1 breaks in the first game, then the players alternate.
3. **Open table:** nobody has a group until a player pockets a ball without a foul
   after the break. Its group is theirs: solids or stripes. If balls of both
   groups fall, the first one decides.
4. **Turns:** a player who pockets a ball of their group without a foul shoots
   again. Otherwise the turn passes. On an open table, any ball but the 8 counts.
5. **The 8 ball:** with the whole group pocketed, the player calls a pocket and
   shoots at the 8. No other shot has to be called.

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
| Loss | The player concedes in the menu |

There is no draw. A foul on the 8 that does not pocket it is a normal foul.

## 5. Objects

| Object | Behaviour |
|---|---|
| Table | Cloth, six cushions that balls bounce off, wooden frame, head line and foot spot |
| Pockets | Four in the corners and two in the long sides; a ball whose centre passes the edge falls in |
| Balls | Section 4; a pocketed ball shrinks into the dark of the pocket and appears in the tray |
| Cue | Points at the chosen spot of the cue ball, looks shorter when raised, draws back with the pull, strikes, and fades while the balls move |
| Preview | Lines, ghost ball |

## 6. Match flow

Main menu, *Start Game*, game, result, rematch or main menu. There is one table
and no levels. Below the names stand the games each player has won since *Start
Game*.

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
| v ||           |                       o                  ||(.)|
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
- **Right:** the cue ball in large, with a red dot where the cue will hit, and below it an
  arc with the angle of the cue. They dim while the balls move.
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
| Cloth | green, blue, red, grey |
| Preview | full, only the line to the first ball, off |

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

- [x] A whole game can be played from the menu to the 8 ball, and a rematch started,
      with the mouse alone.
- [x] Every foul, break rule and result of section 4 is detected and shown with its
      reason.
- [x] The first ball hit leaves within 1 degree of the preview up to two thirds of the
      pull, within 2 degrees at full strength, and within about 3 on a curve or over a
      cushion.
- [x] No ball passes through another ball or a cushion, also on the hardest break.
- [x] Numbers and stripes turn with the balls without a jump, in every direction, and
      stand still when the ball does.
- [x] Draw, follow, side spin and swerve do what section 4 says, and the preview shows them.
- [ ] A ball with draw is seen turning backwards while it slides forwards.
- [ ] A shot can be aimed, pulled, cancelled and played without reading instructions.
- [x] The result window shows the right winner and its animation.
- [x] Settings show at once and survive a restart.
- [ ] Every event of section 8 can be heard.
- [ ] The game keeps 60 frames a second during the break.

The open ones need a person at a computer with a graphics card.
