# Sunfish - a minimalist Python chess engine by Thomas Dybdahl Ahle and contributors.
# Copyright (c) Thomas Dybdahl Ahle. Licensed under the GNU General Public License v3,
# whose text is in LICENSE.md next to this file.
# Original project: https://github.com/thomasahle/sunfish
#
# Changed for genie's chess example in 2026. The search is the original's, but:
#  - Searcher.bound() is a generator: it stops at every position so that the
#    game can draw a frame, and hands its result to `yield from`.
#  - Positions and moves are plain tuples and functions, as PocketPy (the Python
#    in genie) has no namedtuple.
#  - The clock, the UCI interface and the time control are gone: whoever runs
#    search() decides when to stop.
"""The computer player. A position is always seen by the side to move: its
pieces are upper case and move up the board, which is 120 characters with a
border (A8 = 21, H1 = 98)."""

###############################################################################
# Piece-Square tables
###############################################################################

piece = {"P": 100, "N": 280, "B": 320, "R": 479, "Q": 929, "K": 60000}
pst = {
    'P': (   0,   0,   0,   0,   0,   0,   0,   0,
            78,  83,  86,  73, 102,  82,  85,  90,
             7,  29,  21,  44,  40,  31,  44,   7,
           -17,  16,  -2,  15,  14,   0,  15, -13,
           -26,   3,  10,   9,   6,   1,   0, -23,
           -22,   9,   5, -11, -10,  -2,   3, -19,
           -31,   8,  -7, -37, -36, -14,   3, -31,
             0,   0,   0,   0,   0,   0,   0,   0),
    'N': ( -66, -53, -75, -75, -10, -55, -58, -70,
            -3,  -6, 100, -36,   4,  62,  -4, -14,
            10,  67,   1,  74,  73,  27,  62,  -2,
            24,  24,  45,  37,  33,  41,  25,  17,
            -1,   5,  31,  21,  22,  35,   2,   0,
           -18,  10,  13,  22,  18,  15,  11, -14,
           -23, -15,   2,   0,   2,   0, -23, -20,
           -74, -23, -26, -24, -19, -35, -22, -69),
    'B': ( -59, -78, -82, -76, -23,-107, -37, -50,
           -11,  20,  35, -42, -39,  31,   2, -22,
            -9,  39, -32,  41,  52, -10,  28, -14,
            25,  17,  20,  34,  26,  25,  15,  10,
            13,  10,  17,  23,  17,  16,   0,   7,
            14,  25,  24,  15,   8,  25,  20,  15,
            19,  20,  11,   6,   7,   6,  20,  16,
            -7,   2, -15, -12, -14, -15, -10, -10),
    'R': (  35,  29,  33,   4,  37,  33,  56,  50,
            55,  29,  56,  67,  55,  62,  34,  60,
            19,  35,  28,  33,  45,  27,  25,  15,
             0,   5,  16,  13,  18,  -4,  -9,  -6,
           -28, -35, -16, -21, -13, -29, -46, -30,
           -42, -28, -42, -25, -25, -35, -26, -46,
           -53, -38, -31, -26, -29, -43, -44, -53,
           -30, -24, -18,   5,  -2, -18, -31, -32),
    'Q': (   6,   1,  -8,-104,  69,  24,  88,  26,
            14,  32,  60, -10,  20,  76,  57,  24,
            -2,  43,  32,  60,  72,  63,  43,   2,
             1, -16,  22,  17,  25,  20, -13,  -6,
           -14, -15,  -2,  -5,  -1, -10, -20, -22,
           -30,  -6, -13, -11, -16, -11, -16, -27,
           -36, -18,   0, -19, -15, -15, -21, -38,
           -39, -30, -31, -13, -31, -36, -34, -42),
    'K': (   4,  54,  47, -99, -99,  60,  83, -62,
           -32,  10,  55,  56,  56,  55,  10,   3,
           -62,  12, -57,  44, -67,  28,  37, -31,
           -55,  50,  11,  -4, -19,  13,   0, -49,
           -55, -43, -52, -28, -51, -47,  -8, -50,
           -47, -42, -43, -79, -64, -32, -29, -32,
            -4,   3, -14, -50, -57, -18,  13,   4,
            17,  30,  -3, -14,   6,  -1,  40,  18),
}


def _pad(table, value):
    """The table of a kind of piece with its worth added and the border of the board around it."""
    out = [0] * 20
    for i in range(8):
        out.append(0)
        for x in table[i * 8: i * 8 + 8]:
            out.append(x + value)
        out.append(0)
    return tuple(out + [0] * 20)


for _kind in 'PNBRQK':
    pst[_kind] = _pad(pst[_kind], piece[_kind])

# In the end game the king goes to the middle: enough to play KRK and KQK well.
K_MID = pst["K"]
K_END = tuple([piece["K"] + 70 - 10 * (abs(2 * (i // 10) - 11) + abs(2 * (i % 10) - 9)) for i in range(120)])

###############################################################################
# Constants
###############################################################################

A1, H1, A8, H8 = 91, 98, 21, 28
initial = '\n'.join([
    "         ",
    "         ",
    " rnbqkbnr",
    " pppppppp",
    " ........",
    " ........",
    " ........",
    " ........",
    " PPPPPPPP",
    " RNBQKBNR",
    "         ",
    "         ",
    ""])

N, E, S, W = -10, 1, 10, -1
directions = {
    "P": (N, N + N, N + W, N + E),
    "N": (N + N + E, E + N + E, E + S + E, S + S + E, S + S + W, W + S + W, W + N + W, N + N + W),
    "B": (N + E, S + E, S + W, N + W),
    "R": (N, E, S, W),
    "Q": (N, E, S, W, N + E, S + E, S + W, N + W),
    "K": (N, E, S, W, N + E, S + E, S + W, N + W)
}

# Scores beyond MATE_LOWER mean mate; MATE_UPPER, that a king was taken.
MATE_LOWER = piece["K"] - 13 * piece["Q"]
MATE_UPPER = piece["K"] + 10 * piece["Q"]

QS = 36
QS_A = 180
LMR = 70
EVAL_ROUGHNESS = 15
NULL_MARGIN = -200
TABLE_SIZE = 20000      # positions remembered: keeps a game well under scripting.heap_mb

###############################################################################
# Chess logic
###############################################################################

# A position is (board, score, wc, bc, ep, kp):
#   board -- 120 characters, seen by the side to move
#   score -- the board evaluation
#   wc    -- the castling rights, (west side, east side)
#   bc    -- the opponent's castling rights, (west side, east side)
#   ep    -- the en passant square
#   kp    -- the king passant square
# A move is (from, to, promotion).

start = (initial, 0, (True, True), (True, True), 0, 0)


def gen_moves(pos):
    board, wc, ep, kp = pos[0], pos[2], pos[4], pos[5]
    moves = []
    for i in range(A8, H1 + 1):
        p = board[i]
        if p not in "PNBRQK":
            continue
        for d in directions[p]:
            j = i + d
            while True:
                q = board[j]
                # Stay inside the board, and off friendly pieces
                if q in " \nPNBRQK": break
                # Pawn move, double move and capture
                if p == "P":
                    if d in (N, N + N) and q != ".": break
                    if d == N + N and (i < A1 + N or board[i + N] != "."): break
                    if d in (N + W, N + E) and q == "." and j != ep and abs(j - kp) > 1: break
                    # On the last row it can become anything
                    if A8 <= j <= H8:
                        for prom in "NBRQ":
                            moves.append((i, j, prom))
                        break
                moves.append((i, j, ""))
                # Stop crawlers from sliding, and sliding after captures
                if p in "PNK" or q in "pnbrqk": break
                # Castling, by sliding the rook next to the king
                if i == A1 and board[j + E] == "K" and wc[0]: moves.append((j + E, j + W, ""))
                if i == H1 and board[j + W] == "K" and wc[1]: moves.append((j + W, j + E, ""))
                j += d
    return moves


def _swapcase(board):
    for a, b in (("P", "p"), ("N", "n"), ("B", "b"), ("R", "r"), ("Q", "q"), ("K", "k")):
        board = board.replace(a, "*").replace(b, a).replace("*", b)
    return board


def rotate(pos, nullmove=False):
    """Rotates the board, preserving en passant, unless nullmove"""
    board, score, wc, bc, ep, kp = pos
    return (_swapcase(board[::-1]), -score, bc, wc,
            119 - ep if ep and not nullmove else 0,
            119 - kp if kp and not nullmove else 0)


def _put(board, i, p):
    return board[:i] + p + board[i + 1:]


def move(pos, m):
    i, j, prom = m
    board, score, wc, bc, old_ep, _ = pos
    p, ep, kp = board[i], 0, 0
    score += value(pos, m)
    board = _put(_put(board, j, p), i, ".")
    # Castling rights, we move the rook or capture the opponent's
    wc = (wc[0] and i != A1, wc[1] and i != H1)
    bc = (bc[0] and j != H8, bc[1] and j != A8)
    if p == "K":
        wc = (False, False)
        if abs(j - i) == 2:
            kp = (i + j) // 2
            board = _put(_put(board, A1 if j < i else H1, "."), kp, "R")
    if p == "P":
        if A8 <= j <= H8: board = _put(board, j, prom)
        if j - i == 2 * N: ep = i + N
        if j == old_ep: board = _put(board, j + S, ".")
    # Rotated, so it's ready for the next player
    return rotate((board, score, wc, bc, ep, kp))


def value(pos, m):
    i, j, prom = m
    board, ep, kp = pos[0], pos[4], pos[5]
    p, q = board[i], board[j]
    score = pst[p][j] - pst[p][i]
    if q in "pnbrqk": score += pst[q.upper()][119 - j]
    # Castling check detection
    if abs(j - kp) < 2: score += pst["K"][119 - j]
    if p == "K" and abs(i - j) == 2:
        score += pst["R"][(i + j) // 2]
        score -= pst["R"][A1 if j < i else H1]
    if p == "P":
        if A8 <= j <= H8: score += pst[prom][j] - pst["P"][j]
        if j == ep: score += pst["P"][119 - (j + S)]
    return score


def king_capture(pos):
    """The move that takes the opponent's king, if any: the proof that this
    position was reached by an illegal move."""
    for m in gen_moves(pos):
        if pos[0][m[1]] == "k" or abs(m[1] - pos[5]) < 2:
            return m
    return None

###############################################################################
# Search logic
###############################################################################


class Searcher:
    def __init__(self):
        self.tp_score, self.tp_move, self.history = {}, {}, set()
        self.nodes, self.root = 0, None

    def bound(self, pos, gamma, depth, root=False):
        """The score of a position searched to a depth, or a bound of it: at
        least gamma means "this or better", less than gamma "this or worse".
        The original's comments explain the search. A generator; the score is
        what it returns."""
        self.nodes += 1
        yield

        depth = max(depth, 0)
        if pos[1] <= -MATE_LOWER:
            return -MATE_UPPER

        lower, upper = -MATE_UPPER, MATE_UPPER
        if not root:
            lower, upper = self.tp_score.get((pos, depth), (-MATE_UPPER, MATE_UPPER))
            if lower >= gamma: return lower
            if upper < gamma: return upper
            if depth > 0 and pos in self.history: return 0

        killer = self.tp_move.get(pos)
        calm = abs(pos[1]) < 750 and any([c in pos[0] for c in "RBNQ"])
        guard = not root and calm
        reduced = 0
        if calm and depth >= 6:
            t = pos[1] + NULL_MARGIN
            probe = yield from self.bound(rotate(pos, True), 1 - t, depth - 7)
            reduced = 1 if -probe >= t else 0

        best, live = -MATE_UPPER, False
        for val, m in self.moves(pos, depth, guard, killer, gamma):
            if m is None and depth == 0:
                score = pos[1]
            elif m is None:
                score = pos[1] + EVAL_ROUGHNESS
                if score >= gamma:
                    reply = yield from self.bound(rotate(pos, True), 1 - gamma, depth - 4)
                    score = min(score, -reply)
                    proof = king_capture(pos) if score >= gamma else None
                    if proof:
                        m, score, live = proof, MATE_UPPER, True
            elif val >= MATE_LOWER:
                score, live = MATE_UPPER, True
            else:
                cap = _ceiling(pos, val, depth)
                if cap < gamma:
                    best = max(best, cap)
                    break
                less = 1 if guard and depth >= 7 and val < LMR else 0
                reply = yield from self.bound(move(pos, m), 1 - gamma, depth - 1 - less - reduced)
                score = min(cap, -reply)
                live = live or score > -MATE_UPPER
            best = max(best, score)
            if best >= gamma:
                if m is not None and depth:
                    self.tp_move[pos] = m
                    if len(self.tp_move) > TABLE_SIZE:
                        for old in self.tp_move:
                            if old != self.root:
                                break
                        del self.tp_move[old]
                break

        # No legal move was seen: checkmate or stalemate?
        if depth and not live:
            for m in gen_moves(pos):
                yield       # every reply is tried: too long for one stop
                if king_capture(move(pos, m)) is None:
                    break
            else:
                mate = max(1 - MATE_UPPER, -MATE_LOWER - depth * EVAL_ROUGHNESS)
                best = mate if king_capture(rotate(pos, True)) else 0
        if not root:
            self.tp_score[(pos, depth)] = (best, upper) if best >= gamma else (lower, best)
            if len(self.tp_score) > TABLE_SIZE:
                del self.tp_score[next(iter(self.tp_score))]
        return best

    def moves(self, pos, depth, guard, killer, gamma):
        """(value, move) to try, the most promising first. No move: pass."""
        if 2 < depth < 6 and guard: yield None, None
        if depth == 0: yield None, None
        if killer:
            val = value(pos, killer)
            if (val >= QS or depth) and _ceiling(pos, val, depth) >= gamma: yield val, killer
        rest = [(value(pos, m), m) for m in gen_moves(pos)]
        for entry in sorted([e for e in rest if e[0] >= QS or depth], reverse=True):
            yield entry

    def search(self, history):
        """Look deeper and deeper at the last position of the history (the
        positions of the game so far). Yields None at each stop, and (depth,
        score, move) for each better guess; stop asking to stop thinking."""
        self.nodes, self.history, self.tp_score = 0, set(history), {}
        pos = self.root = history[-1]
        pst["K"] = K_MID if "Q" in pos[0] and "q" in pos[0] else K_END
        gamma = 0
        for depth in range(1, 100):
            lower, upper = 1 - MATE_UPPER, MATE_UPPER
            while lower < upper - EVAL_ROUGHNESS:
                score = yield from self.bound(pos, gamma, depth, True)
                if score >= gamma:
                    lower = score
                else:
                    upper = score
                yield depth, score, self.tp_move.get(pos)
                gamma = (lower + upper + 1) // 2


def _ceiling(pos, val, depth):
    """The most a move worth val can turn out to be worth."""
    if depth > 4 or val >= MATE_LOWER:
        return MATE_UPPER
    return pos[1] + val + max(depth - 1, 0) * QS_A
