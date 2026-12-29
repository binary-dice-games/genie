"""The mouse cursor: an arrow, a hand over what can be clicked, and an hourglass
while the computer thinks. The cursors are assets of their own
(assets/cursors); hovering is reported by button.py and piece.py."""
import genie
from genie import Behaviour
import scripts.chess.table as table

over = []           # ids of the buttons under the mouse
piece = None        # the square of the piece under the mouse


def enter(thing):
    if thing.id not in over:
        over.append(thing.id)


def leave(thing):
    if thing.id in over:
        over.remove(thing.id)


def enter_piece(square):
    global piece
    piece = square


def leave_piece(square):
    global piece
    if piece == square:
        piece = None


def on_movable_piece():
    return piece is not None and table.can_move() and piece in table.legal


class Pointer(Behaviour):
    def on_create(self):
        over.clear()        # nothing of the last scene is left
        leave_piece(piece)

    def on_tick(self, dt):
        if over or on_movable_piece():
            genie.cursor.set('cursors/hand.cursor')
        elif table.computer_thinks:
            genie.cursor.set('cursors/wait.cursor')
        else:
            genie.cursor.set('cursors/arrow.cursor')
