# Chess — Game Design Document

What the game is; [TDD.md](TDD.md) says how it is built. Status: **approved**.
Points marked **(proposed)** were not in the request.

## 1. Summary

- **Pitch:** classic chess against the computer, against a friend on the same
  computer or over the network, on a pixel-art board you can look at from above or as a diorama.
- **Genre, view, session length:** board game; top or isometric view, flat (2D)
  or in perspective (3D); 5 to 40 minutes.
- **What this example teaches:** game UI and menus, settings, clicking on world
  objects, tilemaps, camera views, game rules in scripts, a computer opponent
  that thinks across frames, a host/client game, the animation system, mouse
  cursors, sound and music.
- **Out of scope:** hints or move evaluation; clocks; saved
  games; internet matchmaking; more than two players or spectators.

## 2. Core loop

Look at the board, pick a piece, see where it may go, move it, hand over to the
opponent. The game ends in checkmate, a draw or a resignation, and the result
screen offers a rematch.

## 3. Controls

The game is played with the cursor alone. The keyboard is only for typing text.

| Action | Mouse |
|---|---|
| Select a piece of yours | Left click on it |
| Move, or capture | Left click on a marked square or the piece on it |
| Change selection / cancel | Click another piece of yours / anywhere else |
| Scroll the move history | Wheel or scrollbar |
| Buttons, sliders, options | Left click, drag |
| Type the host's address | Keyboard, in the Join screen's text field |

The cursor is the game's own: an arrow, a hand over buttons and over a piece
that can move, and a running hourglass while the computer thinks.

**On a phone** a tap is the click, and there is no cursor. The board has nearly the whole height
of the screen, with the bar's buttons beside it, and buttons and windows are larger. In a browser
the menu has no Host Game and Join Game: a web page cannot open those connections.

## 4. Mechanics

### Rules

- White moves first, then the players alternate.
- Every piece moves as in standard chess, with castling, en passant and
  promotion. A pawn reaching the last row opens a choice of queen, rook, bishop
  or knight.
- A move that leaves your own king in check is not offered.
- A captured piece leaves the board and joins the captured pieces.

### End of the game

| Result | When |
|---|---|
| Win | Checkmate, the opponent resigns, or **(proposed)** the opponent leaves a network game |
| Draw | Stalemate; **(proposed)** neither side can mate (king against king, or king and one bishop or knight), the same position three times, or 50 moves each without a capture or pawn move |

### Help on the board

- The selected piece's square is marked, and each legal target: a dot on an
  empty square, a red mark on a capture.
- The squares of the last move stay marked. A king in check has the red mark.

### Turning the board **(proposed)**

- Network: each player sees their own pieces nearest.
- Against the computer: the player's pieces are nearest.
- Local: white is nearest; the setting *Turn board each move* turns it for
  whoever is to move (off by default).

## 5. Objects

| Object | Behaviour |
|---|---|
| Board | 8 x 8 squares in a frame, with coordinates A-H, 1-8 at the player's left and near side |
| Pieces | 16 for each side; slide to their square, knights hop |
| Markers | Selection, targets, last move, check |

## 6. Match flow

- **Single player:** the player chooses white or black and a level (Easy, Normal,
  Hard). The computer answers within a few seconds; the game never stops while it
  thinks.
- **Local:** both players share the cursor. The game starts at once.
- **Network:** one player hosts and plays white; the other joins with the host's
  address and plays black **(proposed)**. The host decides whether a move is
  legal. Until the opponent arrives the host sees "Waiting for opponent".
- **Rematch:** colours swap, except against the computer. Over the network both players must accept.

## 7. Screens and UI

### Main menu

Behind the menu stands a dark board in perspective, with four kings of three
of the piece sets on it.

Single Player, Local Game, Host Game, Join Game, Settings, Credits, Quit. Single
Player asks for the colour and the level and remembers both. Join asks for the host's
address in a text field, remembers the last one, and says why when joining fails.

### Credits

Who made what: the engine, the chess art and the chess engine. The address of
each opens in the browser.

### Game

```
+----------------------------------------------------------------+
| [Menu]          White to move           [Top|Iso]   [2D|3D]    |
+--------------+--------------------------------+----------------+
| Captured     |                                | Moves          |
|  by white    |                                | 1. e4     e5   |
|  o o n       |             board              | 2. Nf3    Nc6  |
|              |                                | 3. Bb5    a6   |
|  by black    |                                | ...            |
|  o b         |                                |                |
+--------------+--------------------------------+----------------+
```

- **Left:** the captured pieces of each side, ordered by value.
- **Right:** the history in standard notation, newest visible, scrollable.
- **Top:** the Menu button, whose turn it is, and the two view buttons. They can
  be combined freely:

| | 2D | 3D |
|---|---|---|
| **Top** | flat, straight board | the board tilts away in perspective |
| **Isometric** | flat diamond | diamond with perspective |

- **Menu:** Resume, Settings, Resign (asks to confirm), Main Menu.

### Settings

Reached from the main menu and the game; saved between sessions.

| Setting | Options |
|---|---|
| Board | 8 designs, each with its frame |
| Pieces | 16 sets |
| Markers | thin, bold |
| Music, effects volume | sliders |
| Fullscreen | on, off |
| Turn board each move | on, off |

Board, pieces and markers are buttons with a picture of the choice. Each opens a
screen with a grid of all the options, eight a page; a click chooses one, which
shows at once in the game. In a network game each
player sees their own choice.

### Result

After the last move the board stays visible for a moment. Then the result comes
in: *White wins*, *Black wins* or *Draw*, the reason, the number of moves, and
Rematch and Main Menu. On a win a short animation (about 3 seconds) plays: the
losing king falls, the winning king rises with a crown and the title drops in.
The kings are the large pictures of the chosen set.
A draw has a calmer one with both kings.

## 8. Audio and feedback

| Event | Sound |
|---|---|
| Select, move, capture | light tap, wooden knock, heavier knock |
| Castling, promotion | double knock, short chime |
| Check | warning note |
| Win, draw | fanfare, soft chord |
| Button hover, button click | tick, click |
| Opponent joins, leaves | rising, falling notes |

Music: one calm loop for the menu and one for the game.

## 9. Done when

- [ ] A game against the computer can be played at each level, with either
      colour, and the picture keeps moving while it thinks.
- [x] A local game can be played from the menu to checkmate, and a rematch started.
- [ ] Two computers on one network can play a whole game; leaving ends it cleanly.
      (Done between two games on one computer.)
- [x] Illegal moves are impossible, castling, en passant and promotion included.
- [x] Every result of section 4 is detected and shown with its reason.
- [x] The four view combinations work, also in the middle of a move.
- [x] History and captured pieces are right after every move.
- [x] Changing board, pieces and markers shows at once and survives a restart.
- [ ] Every event of section 8 can be heard.
- [x] Everything except typing the address works with the mouse alone.
