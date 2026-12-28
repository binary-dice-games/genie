"""The rules of chess. Knows nothing about the scene, so it can be tested alone.

The board is a list of 64 characters, square 0 = a8 (top left), 63 = h1:
upper case is white, lower case black, '.' empty. A move is a tuple
(from, to, promotion), promotion being '' or one of 'qrbn'."""

START = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'
FILES = 'abcdefgh'
DIAGONAL = [(1, 1), (1, -1), (-1, 1), (-1, -1)]
STRAIGHT = [(1, 0), (-1, 0), (0, 1), (0, -1)]
JUMPS = [(1, 2), (2, 1), (-1, 2), (-2, 1), (1, -2), (2, -1), (-1, -2), (-2, -1)]
# The castling right lost when something leaves or enters a corner.
CORNER_RIGHT = {0: 'q', 7: 'k', 56: 'Q', 63: 'K'}


def _rays(directions, reach):
    """For each square, the squares passed in each direction, nearest first."""
    table = []
    for square in range(64):
        rays = []
        for dx, dy in directions:
            x, y, ray = square % 8 + dx, square // 8 + dy, []
            while 0 <= x < 8 and 0 <= y < 8 and len(ray) < reach:
                ray.append(y * 8 + x)
                x += dx
                y += dy
            if ray:
                rays.append(ray)
        table.append(rays)
    return table


RAYS = {
    'N': _rays(JUMPS, 1),
    'K': _rays(DIAGONAL + STRAIGHT, 1),
    'B': _rays(DIAGONAL, 7),
    'R': _rays(STRAIGHT, 7),
    'Q': _rays(DIAGONAL + STRAIGHT, 7),
}


def is_white(piece):
    return 'A' <= piece <= 'Z'


def square_name(square):
    return FILES[square % 8] + str(8 - square // 8)


def square_index(name):
    return FILES.index(name[0]) + 8 * (8 - int(name[1]))


def move_name(move):
    """(52, 36, '') -> 'e2e4'"""
    return square_name(move[0]) + square_name(move[1]) + move[2]


def parse_move(name):
    return (square_index(name[0:2]), square_index(name[2:4]), name[4:])


class Position:
    """Where everything stands and what may still happen."""

    def __init__(self, board, white, castling, passed):
        self.board = board
        self.white = white          # is it white's turn?
        self.castling = castling    # rights left, of 'KQkq'
        self.passed = passed        # square a pawn just jumped over, or -1

    def king(self, white):
        return self.board.index('K' if white else 'k')

    def in_check(self):
        return is_attacked(self.board, self.king(self.white), not self.white)


def from_fen(fen):
    parts = fen.split(' ')
    board = []
    for c in parts[0]:
        if c in '12345678':
            for _ in range(int(c)):
                board.append('.')
        elif c != '/':
            board.append(c)
    castling = '' if parts[2] == '-' else parts[2]
    passed = -1 if parts[3] == '-' else square_index(parts[3])
    return Position(board, parts[1] == 'w', castling, passed)


def is_attacked(board, square, by_white):
    """Could a piece of that colour capture on this square? Looks outward
    from the square, which is faster than asking every enemy piece."""
    for kind in ('N', 'K'):
        enemy = kind if by_white else kind.lower()
        for ray in RAYS[kind][square]:
            if board[ray[0]] == enemy:
                return True
    for kind in ('B', 'R'):
        enemy = kind if by_white else kind.lower()
        queen = 'Q' if by_white else 'q'
        for ray in RAYS[kind][square]:
            for s in ray:
                piece = board[s]
                if piece != '.':
                    if piece == enemy or piece == queen:
                        return True
                    break
    # Pawns capture forwards, so look one row back.
    row = square + (8 if by_white else -8)
    pawn = 'P' if by_white else 'p'
    if 0 <= row < 64:
        if square % 8 > 0 and board[row - 1] == pawn:
            return True
        if square % 8 < 7 and board[row + 1] == pawn:
            return True
    return False


def _pawn_moves(position, square):
    board, white = position.board, position.white
    forward = -8 if white else 8
    targets = []
    if board[square + forward] == '.':
        targets.append(square + forward)
        if square // 8 == (6 if white else 1) and board[square + 2 * forward] == '.':
            targets.append(square + 2 * forward)
    for dx in (-1, 1):
        if 0 <= square % 8 + dx < 8:
            t = square + forward + dx
            if t == position.passed or (board[t] != '.' and is_white(board[t]) != white):
                targets.append(t)
    moves = []
    for t in targets:
        for promotion in ('qrbn' if t < 8 or t > 55 else ['']):
            moves.append((square, t, promotion))
    return moves


def _castling_moves(position, square):
    board, white = position.board, position.white
    if square != (60 if white else 4) or is_attacked(board, square, not white):
        return []
    moves = []
    # The king may not pass over an attacked square; legal_moves() checks
    # the one it lands on.
    if ('K' if white else 'k') in position.castling and board[square + 1] == '.' and \
            board[square + 2] == '.' and not is_attacked(board, square + 1, not white):
        moves.append((square, square + 2, ''))
    if ('Q' if white else 'q') in position.castling and board[square - 1] == '.' and \
            board[square - 2] == '.' and board[square - 3] == '.' and \
            not is_attacked(board, square - 1, not white):
        moves.append((square, square - 2, ''))
    return moves


def _candidate_moves(position, square):
    """Moves of the piece on a square, before looking at its own king."""
    board, white = position.board, position.white
    piece = board[square]
    if piece == '.' or is_white(piece) != white:
        return []
    kind = piece.upper()
    if kind == 'P':
        return _pawn_moves(position, square)
    moves = []
    for ray in RAYS[kind][square]:
        for t in ray:
            if board[t] == '.':
                moves.append((square, t, ''))
            else:
                if is_white(board[t]) != white:
                    moves.append((square, t, ''))
                break
    if kind == 'K':
        moves.extend(_castling_moves(position, square))
    return moves


def after(position, move):
    """The position after a move, which must be a legal one."""
    square, target, promotion = move
    board, white = list(position.board), position.white
    castling, passed = position.castling, -1
    piece = board[square]
    if piece in 'Pp':
        if target == position.passed: # en passant
            board[target + (8 if white else -8)] = '.'
        if abs(target - square) == 16:
            passed = (square + target) // 2
        if promotion:
            piece = promotion.upper() if white else promotion
    elif piece in 'Kk':
        if target - square == 2: # castling: the rook jumps over the king
            board[square + 1], board[square + 3] = board[square + 3], '.'
        elif square - target == 2:
            board[square - 1], board[square - 4] = board[square - 4], '.'
        for right in ('KQ' if white else 'kq'):
            castling = castling.replace(right, '')
    for s in (square, target):
        if s in CORNER_RIGHT:
            castling = castling.replace(CORNER_RIGHT[s], '')
    board[square], board[target] = '.', piece
    return Position(board, not white, castling, passed)


def legal_moves(position, square):
    """Legal moves of the piece on a square: none for an empty square or the
    side that is not to move."""
    moves = []
    for move in _candidate_moves(position, square):
        n = after(position, move)
        if not is_attacked(n.board, n.king(position.white), not position.white):
            moves.append(move)
    return moves


class Game:
    """A game from its start: the position plus what depends on the moves
    before it."""

    def __init__(self, fen=''):
        self.position = from_fen(fen or START)
        self.moves = []             # names such as 'e2e4'
        self.notation = []          # as players write them: 'e4', 'Nf3'
        self.captured = []          # captured pieces, in order
        self.quiet = 0              # moves in a row without capture or pawn move
        self.seen = {}              # how often each position was on the board
        self._count()

    def _count(self):
        p = self.position
        passed = -1
        if p.passed >= 0: # it only matters if a pawn can really capture there
            back = p.passed + (8 if p.white else -8)
            for s in (back - 1, back + 1):
                if s // 8 == back // 8 and p.board[s] == ('P' if p.white else 'p'):
                    if (s, p.passed, '') in legal_moves(p, s):
                        passed = p.passed
        key = ''.join(p.board) + ('w' if p.white else 'b') + p.castling + str(passed)
        self.seen[key] = self.seen.get(key, 0) + 1
        self.repeated = self.seen[key]

    def play(self, move):
        """Play a legal move. Returns the captured piece or ''."""
        before = self.position
        piece, victim = before.board[move[0]], before.board[move[1]]
        if piece in 'Pp' and move[1] == before.passed:
            victim = 'p' if before.white else 'P'
        written = self._write(move, piece, victim != '.')
        self.position = after(before, move)
        self.moves.append(move_name(move))
        self.notation.append(written + ('+' if self.position.in_check() else ''))
        self.quiet = 0 if victim != '.' or piece in 'Pp' else self.quiet + 1
        self._count()
        if victim == '.':
            return ''
        self.captured.append(victim)
        return victim

    def _write(self, move, piece, captures):
        square, target, promotion = move
        cross = 'x' if captures else ''
        if piece in 'Pp':
            text = (FILES[square % 8] if captures else '') + cross + square_name(target)
            return text + ('=' + promotion.upper() if promotion else '')
        if piece in 'Kk' and abs(target - square) == 2:
            return 'O-O' if target > square else 'O-O-O'
        # Another piece of the same kind that could go there too: say which.
        rivals = []
        for s in range(64):
            if s != square and self.position.board[s] == piece and piece not in 'Kk':
                if (s, target, '') in legal_moves(self.position, s):
                    rivals.append(s)
        which = ''
        if rivals:
            if all([s % 8 != square % 8 for s in rivals]):
                which = FILES[square % 8]
            elif all([s // 8 != square // 8 for s in rivals]):
                which = str(8 - square // 8)
            else:
                which = square_name(square)
        return piece.upper() + which + cross + square_name(target)

    def result(self, can_move):
        """(winner, reason) once the game is over, else None. The winner is
        'white', 'black' or '' for a draw; can_move tells whether the side to
        move has a legal move."""
        p = self.position
        if not can_move:
            if p.in_check():
                if self.notation:
                    self.notation[-1] = self.notation[-1].replace('+', '#')
                return ('black' if p.white else 'white', 'checkmate')
            return ('', 'stalemate')
        rest = [c.upper() for c in p.board if c not in '.Kk']
        if not rest or rest == ['N'] or rest == ['B']:
            return ('', 'material')
        if self.repeated >= 3:
            return ('', 'repetition')
        if self.quiet >= 100:
            return ('', 'fifty moves')
        return None
