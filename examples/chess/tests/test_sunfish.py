"""Tests that Sunfish thinks in genie's script VM (tests/test_example_chess.cpp in
the engine). test_computer.py, in ordinary Python, plays whole games with it."""
import scripts.sunfish.sunfish as sunfish

A_FILE = 'abcdefgh'

def play(names):
    positions = [sunfish.start]
    for name in names.split(' '):
        i = sunfish.A1 + A_FILE.index(name[0]) - 10 * (int(name[1]) - 1)
        j = sunfish.A1 + A_FILE.index(name[2]) - 10 * (int(name[3]) - 1)
        if len(positions) % 2 == 0:
            i, j = 119 - i, 119 - j
        positions.append(sunfish.move(positions[-1], (i, j, '')))
    return positions

def think(positions, depth):
    best, pauses = None, 0
    for found in sunfish.Searcher().search(positions):
        if not found:
            pauses += 1
        elif found[0] > depth:
            return best, pauses
        elif found[2]:
            best = found[2]

def test_first_moves():
    assert len(sunfish.gen_moves(sunfish.start)) == 20

def test_mate_in_one():
    best, _ = think(play('e2e4 e7e5 f1c4 b8c6 d1h5 g8f6'), 2)
    assert best == (58, 36, ''), best       # h5f7

def test_pauses():
    _, pauses = think(play('e2e4 e7e5'), 2)
    assert pauses > 5, pauses

TESTS = [test_first_moves, test_mate_in_one, test_pauses]
