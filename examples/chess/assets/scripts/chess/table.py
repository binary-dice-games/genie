"""The game on the table, as everything on this app's screen sees it.

Only match.py changes these variables. The rest of the scripts read them and
call the functions below to ask for something."""
import genie
from scripts.chess.rules import legal_moves

game = None         # rules.Game, or None before the first one
round = 0           # goes up with every rematch
legal = {}          # square -> legal moves of its piece, for the side to move
result = None       # (winner, reason) once the game is over
mine = 'both'       # what this player moves: 'white', 'black' or 'both'
waiting = False     # hosting, and nobody has joined yet
computer_thinks = False
votes = ''          # who asked for a rematch: 'white', 'black'


def turn():
    return 'white' if game.position.white else 'black'


def can_move():
    """Is it this player's turn?"""
    return game is not None and result is None and not waiting and mine in ('both', turn())


def moves_from(square):
    """Legal moves of the piece on a square. match.py looks for all of them, one
    piece a frame; a player quicker than that gets this piece's at once."""
    if square not in legal and game is not None and result is None and square >= 0:
        piece = game.position.board[square]
        if piece != '.' and (piece < 'a') == game.position.white:
            moves = legal_moves(game.position, square)
            if moves:
                legal[square] = moves
    return legal.get(square, [])


def _ask(what, **arguments):
    # In a network game these run on the host, whoever asks.
    genie.send(genie.scene.find('Match'), what, **arguments)


def propose(move):
    """Ask for a move, by name: 'e2e4'."""
    _ask('propose', move=move, ply=len(game.moves))


def resign():
    _ask('resign')


def rematch():
    _ask('rematch')
