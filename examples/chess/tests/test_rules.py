"""Tests of rules.py. Runs in genie's script VM (tests/test_example_chess.cpp in the engine)."""
from scripts.chess.rules import *

PERFT = [
    (START, [20, 400]),
    ('r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -', [48, 2039]),
    ('8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -', [14, 191, 2812]),
    ('r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq -', [6, 264]),
    ('rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ -', [44, 1486]),
]

def count(position, depth):
    n = 0
    for s in range(64):
        for m in legal_moves(position, s):
            n += 1 if depth == 1 else count(after(position, m), depth - 1)
    return n

def play(moves, fen=''):
    game = Game(fen)
    for name in moves.split(' '):
        move = parse_move(name)
        assert move in legal_moves(game.position, move[0]), name
        game.play(move)
    return game

def result(game):
    return game.result(any([legal_moves(game.position, s) for s in range(64)]))

def test_move_counts():
    for fen, counts in PERFT:
        for i in range(len(counts)):
            assert count(from_fen(fen), i + 1) == counts[i], fen

def test_checkmate():
    g = play('f2f3 e7e5 g2g4 d8h4')
    assert result(g) == ('black', 'checkmate')
    assert g.notation == ['f3', 'e5', 'g4', 'Qh4#']

def test_going_on():
    assert result(play('e2e4')) is None

def test_draws():
    assert result(Game('7k/5Q2/6K1/8/8/8/8/8 b - -')) == ('', 'stalemate')
    assert result(Game('7k/8/6K1/8/8/8/8/6N1 b - -')) == ('', 'material')
    assert result(Game('7k/8/6K1/8/8/8/8/6R1 b - -')) is None
    back = 'g1f3 g8f6 f3g1 f6g8'
    assert result(play(back)) is None
    assert result(play(back + ' ' + back)) == ('', 'repetition')
    g = Game('7k/8/6K1/8/8/8/8/R7 w - -')
    g.quiet = 99
    g.play(parse_move('a1a2'))
    assert result(g) == ('', 'fifty moves')

def test_captures_and_notation():
    g = play('e2e4 d7d5 e4d5 d8d5 b1c3')
    assert g.captured == ['p', 'P']
    assert g.notation == ['e4', 'd5', 'exd5', 'Qxd5', 'Nc3']
    g = play('e2e4 a7a6 e4e5 d7d5 e5d6') # en passant
    assert g.captured == ['p'] and g.notation[-1] == 'exd6'
    assert g.position.board[square_index('d5')] == '.'
    g = play('a7b8n', '1n2k3/P7/8/8/8/8/8/4K3 w - -')
    assert g.notation == ['axb8=N'] and g.captured == ['n']
    g = play('e1g1', '4k3/8/8/8/8/8/8/4K2R w K -')
    assert g.notation == ['O-O'] and g.position.board[61] == 'R'
    g = play('e8c8', 'r3k3/8/8/8/8/8/8/4K3 b q -')
    assert g.notation == ['O-O-O'] and g.position.board[3] == 'r'

def test_notation_tells_pieces_apart():
    assert play('a1d1', '4k3/8/8/8/8/8/4K3/R6R w - -').notation == ['Rad1']
    assert play('a1a3', 'R7/4k3/8/8/8/8/4K3/R7 w - -').notation == ['R1a3']

TESTS = [test_move_counts, test_checkmate, test_going_on, test_draws, test_captures_and_notation,
         test_notation_tells_pieces_apart]
