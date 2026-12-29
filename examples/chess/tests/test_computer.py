"""Tests the computer player: that Sunfish (assets/scripts/sunfish) and our own
rules agree about the moves, and that it finds what it should.

    python3 examples/chess/tests/test_computer.py
"""
import pathlib
import random
import sys
import types
import unittest

ASSETS = pathlib.Path(__file__).resolve().parent.parent / 'assets'
sys.dont_write_bytecode = True
sys.path.insert(0, str(ASSETS))

# What computer.py needs of genie, whose Python this is not.
genie = types.ModuleType('genie')
genie.Behaviour = object
sys.modules['genie'] = genie

import scripts.sunfish.sunfish as sunfish                       # noqa: E402
from scripts.chess.computer import from_sunfish, to_sunfish     # noqa: E402
from scripts.chess.rules import Game, legal_moves, move_name, parse_move    # noqa: E402


def theirs(name, white):
    start, target, promotion = parse_move(name)
    return to_sunfish(start, white), to_sunfish(target, white), promotion.upper()


def ours(move, white):
    return move_name((from_sunfish(move[0], white), from_sunfish(move[1], white), move[2].lower()))


def think(names, depth):
    """The best move after `names`, looking `depth` moves ahead."""
    positions = [sunfish.start]
    for i, name in enumerate(names):
        positions.append(sunfish.move(positions[-1], theirs(name, i % 2 == 0)))
    best = None
    for found in sunfish.Searcher().search(positions):
        if found and found[0] > depth:
            return ours(best, len(names) % 2 == 0)
        if found and found[2]:
            best = found[2]


class ComputerTest(unittest.TestCase):
    def test_squares_there_and_back(self):
        self.assertEqual(to_sunfish(0, True), sunfish.A8)
        self.assertEqual(to_sunfish(63, True), sunfish.H1)
        for square in range(64):
            for white in (True, False):
                self.assertEqual(from_sunfish(to_sunfish(square, white), white), square)

    def test_agrees_with_the_rules(self):
        """Random games, with castling, promotions and en passant."""
        chance = random.Random(5)
        for _ in range(12):
            game, position = Game(), sunfish.start
            for ply in range(120):
                legal = [move_name(m) for s in range(64) if game.position.board[s] != '.' and
                         (game.position.board[s] < 'a') == game.position.white for m in legal_moves(game.position, s)]
                white = game.position.white
                found = [ours(m, white) for m in sunfish.gen_moves(position)
                         if not sunfish.king_capture(sunfish.move(position, m))]
                self.assertEqual(sorted(legal), sorted(found), game.moves)
                if not legal:
                    break
                name = chance.choice(legal)
                game.play(parse_move(name))
                position = sunfish.move(position, theirs(name, white))

    def test_mates_in_one(self):
        self.assertEqual(think('f2f3 e7e5 g2g4'.split(), 2), 'd8h4')
        self.assertEqual(think('e2e4 e7e5 f1c4 b8c6 d1h5 g8f6'.split(), 2), 'h5f7')

    def test_takes_a_free_queen(self):
        self.assertEqual(think('e2e4 d7d5 e4d5 d8d5 b1c3 a7a6'.split(), 2), 'c3d5')

    def test_stops_often(self):
        """The search must pause every few positions to leave time for a frame."""
        searcher, seen = sunfish.Searcher(), 0
        for _ in zip(range(200), searcher.search([sunfish.start])):
            self.assertLessEqual(searcher.nodes - seen, sunfish.PAUSE + 1)
            seen = searcher.nodes


if __name__ == '__main__':
    unittest.main()
