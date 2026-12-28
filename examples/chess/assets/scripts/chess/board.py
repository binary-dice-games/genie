"""The board: puts the pieces on it, turns clicks into moves and marks squares."""
import genie
from genie import Behaviour, vec2
import scripts.chess.table as table
from scripts.chess.rules import *

SQUARE = 32.0       # world units

# kind -> (image, color, order)
MARKS = {
    'last': ('fill', [1.0, 0.85, 0.25, 0.42], 0),
    'check': ('fill', [0.95, 0.15, 0.1, 0.65], 1),
    'selected': ('select', [1.0, 0.95, 0.7, 1.0], 2),
    'target': ('dot', [0.15, 0.55, 0.3, 0.85], 3),
    'capture': ('ring', [0.8, 0.2, 0.12, 0.9], 3),
}


def square_at(x, y):
    """The square under a point of the ground, or -1."""
    column, row = int(x // SQUARE) + 4, int(y // SQUARE) + 4
    return row * 8 + column if 0 <= column < 8 and 0 <= row < 8 else -1


def place(square):
    """The middle of a square. White sits at positive y."""
    return vec2((square % 8 - 3.5) * SQUARE, (square // 8 - 3.5) * SQUARE)


def piece_image(letter):
    """'K' (white king) -> its picture in the chosen set."""
    side = 'w' if is_white(letter) else 'b'
    return 'textures/pieces.atlas#' + genie.settings.get('chess.pieces', 'classic') + '-' + side + letter.lower()


class Board(Behaviour):
    def on_start(self):
        self.pieces = {}        # square -> (object, letter)
        self.marks = []         # marker objects, reused
        self.selected = -1
        self.promoting = -1     # where a pawn goes once its new piece is chosen
        self.look = ''
        self.subscribe('new_game', self.on_new_game)
        self.subscribe('move_played', self.on_move_played)
        self.subscribe('moves_found', self.on_moves_found)
        self.subscribe('promotion_chosen', self.on_promotion_chosen)

    # -- Looks ----------------------------------------------------------------

    def on_tick(self, dt):
        board, pieces = genie.settings.get('chess.board', 'wood'), genie.settings.get('chess.pieces', 'classic')
        if board + pieces != self.look:
            self.look = board + pieces
            self.object.get_component('SpriteComponent').image = 'textures/boards.atlas#' + board
            for square in self.pieces:
                piece, letter = self.pieces[square]
                genie.send(piece, 'show', piece_image(letter))

    # -- Pieces ---------------------------------------------------------------

    def on_new_game(self, event):
        for square in self.pieces:
            genie.scene.destroy(self.pieces[square][0])
        self.pieces = {}
        board = from_fen(START).board   # moves already played follow as events
        for square in range(64):
            if board[square] != '.':
                piece = genie.scene.instantiate('prefabs/piece.prefab', at=place(square), layer='Pieces')
                genie.send(piece, 'set_up', square, piece_image(board[square]))
                self.pieces[square] = (piece, board[square])
        self.select(-1)

    def on_move_played(self, event):
        start, target, promotion = parse_move(event['params']['move'])
        letter = self.pieces[start][1]
        victim = target
        if letter in 'Pp' and start % 8 != target % 8 and target not in self.pieces:
            victim = start // 8 * 8 + target % 8        # en passant
        if victim in self.pieces:
            genie.send(self.pieces.pop(victim)[0], 'be_captured')
        if promotion:
            letter = promotion.upper() if is_white(letter) else promotion
        self.move_piece(start, target, letter)
        if letter in 'Kk' and abs(target - start) == 2:     # castling
            if target > start:
                self.move_piece(start + 3, start + 1, self.pieces[start + 3][1])
            else:
                self.move_piece(start - 4, start - 1, self.pieces[start - 4][1])
        self.select(-1)

    def move_piece(self, start, target, letter):
        piece = self.pieces.pop(start)[0]
        self.pieces[target] = (piece, letter)
        to = place(target)
        genie.send(piece, 'go', target, to.x, to.y, letter in 'Nn', piece_image(letter))

    # -- Clicks ---------------------------------------------------------------

    def on_click(self, event):
        self.square_clicked(square_at(event['x'], event['y']))

    def piece_clicked(self, square, x, y):
        # A tall piece covers part of the square behind it. From above, the
        # square under the cursor counts. From the side the piece does, unless
        # the player can go to that square and has no use for the piece.
        behind = square_at(x, y)
        if genie.settings.get('chess.view', 'Top') == 'Top':
            square = behind
        elif behind in self.targets() and square not in self.targets() and \
                (square == self.selected or not self.is_mine(square)):
            square = behind
        self.square_clicked(square)

    def square_clicked(self, square):
        if not table.can_move():
            return
        moves = [m for m in table.moves_from(self.selected) if m[1] == square]
        if len(moves) == 1:
            table.propose(move_name(moves[0]))
            self.select(-1)
        elif moves:
            self.promoting = square
            genie.publish('promotion_needed')
        elif self.is_mine(square) and square != self.selected:
            self.select(square)
            genie.publish('piece_selected')
        else:
            self.select(-1)

    def on_promotion_chosen(self, event):
        table.propose(square_name(self.selected) + square_name(self.promoting) + event['params']['kind'])
        self.select(-1)

    def is_mine(self, square):
        """Is there a piece of the side to move?"""
        board = table.game.position.board
        return 0 <= square and board[square] != '.' and is_white(board[square]) == table.game.position.white

    def targets(self):
        return [m[1] for m in table.moves_from(self.selected)]

    # -- Markers --------------------------------------------------------------

    def on_moves_found(self, event):
        self.show_marks()

    def select(self, square):
        self.selected = square
        self.show_marks()

    def show_marks(self):
        game = table.game
        wanted = []
        if game.moves:
            start, target, _ = parse_move(game.moves[-1])
            wanted.extend([('last', start), ('last', target)])
        if game.position.in_check():
            wanted.append(('check', game.position.king(game.position.white)))
        if self.selected >= 0:
            wanted.append(('selected', self.selected))
            for target in set(self.targets()):
                taken = game.position.board[target] != '.'
                wanted.append(('capture' if taken else 'target', target))
        while len(self.marks) < len(wanted):
            self.marks.append(genie.scene.instantiate('prefabs/marker.prefab', layer='Markers'))
        for i in range(len(self.marks)):
            mark = self.marks[i]
            mark.visible = i < len(wanted)
            if mark.visible:
                image, color, order = MARKS[wanted[i][0]]
                sprite = mark.get_component('SpriteComponent')
                sprite.image = 'textures/markers.atlas#' + image
                sprite.color = color
                mark.pose.position = place(wanted[i][1])
                mark.pose.sort_order = order
