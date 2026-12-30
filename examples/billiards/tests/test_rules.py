"""Every row of the rules in section 4 of docs/GDD.md, run in the engine's script VM
by tests/test_example_billiards.cpp."""
from scripts.billiards.rules import Game, Shot, SOLIDS, STRIPES, group_of


def shot(first, cushioned, *pocketed):
    s = Shot()
    if first is not None:
        s.hit(first)
    for number in cushioned:
        s.cushion(number)
    for entry in pocketed:
        number, name = entry if type(entry) is tuple else (entry, 'Top')
        s.pocket(number, name)
    return s


def open_table():
    game = Game()
    out = game.judge(shot(1, [1, 2, 3, 4]))
    assert game.phase == 'open' and game.player == 1 and not out.foul and not out.hand
    return game


def with_groups(down=None):
    """Player 0 has the solids and shoots."""
    game = Game()
    game.phase, game.groups, game.down = 'groups', [SOLIDS, STRIPES], list(down or [])
    return game


def on_eight():
    return with_groups([1, 2, 3, 4, 5, 6, 7])


# -- The record of a shot --

def test_only_the_first_ball_counts():
    s = shot(3, [])
    s.hit(8)
    assert s.first == 3


def test_a_cushion_before_the_first_ball_does_not_count():
    s = Shot()
    s.cushion(0)
    assert s.cushioned == []
    s.hit(3)
    s.cushion(0)
    s.cushion(0)
    assert s.cushioned == [0]


def test_groups_of_the_balls():
    assert [group_of(n) for n in (0, 1, 7, 8, 9, 15)] == [None, SOLIDS, SOLIDS, None, STRIPES, STRIPES]


# -- The break --

def test_break_with_four_cushions_passes_the_turn():
    open_table()


def test_weak_break_racks_again_for_the_opponent():
    game = Game(1)
    out = game.judge(shot(1, [0, 1, 2, 3]))      # the cue ball is not a numbered one
    assert out.foul == 'break' and out.rack and out.hand == 'head'
    assert game.phase == 'break' and game.player == 0 and game.groups == [None, None]


def test_ball_pocketed_at_the_break_shoots_again_without_groups():
    game = Game()
    out = game.judge(shot(1, [], 3))
    assert out.again and game.player == 0 and not out.foul
    assert game.phase == 'open' and game.groups == [None, None] and game.down == [3]


def test_eight_at_the_break_returns():
    game = Game()
    out = game.judge(shot(1, [2], 8))
    assert out.spot and out.again and game.down == [] and game.winner is None


def test_scratch_at_the_break():
    game = Game()
    out = game.judge(shot(1, [2, 3, 4, 5], 0, 6))
    assert out.foul == 'scratch' and out.hand == 'head' and game.player == 1 and not out.rack
    assert game.phase == 'open' and game.down == [6]


def test_eight_and_scratch_at_the_break():
    game = Game()
    out = game.judge(shot(1, [2], 8, 0))
    assert out.spot and out.foul == 'scratch' and out.hand == 'head' and game.player == 1


# -- The open table --

def test_first_ball_down_decides_the_groups():
    game = open_table()
    out = game.judge(shot(2, [], 12, 3))
    assert out.group == STRIPES and out.again
    assert game.groups == [SOLIDS, STRIPES] and game.player == 1 and game.down == [12, 3]


def test_no_groups_after_a_foul():
    game = open_table()
    out = game.judge(shot(8, [], 3))
    assert out.foul == 'wrong' and out.hand == 'anywhere'
    assert game.phase == 'open' and game.groups == [None, None] and game.down == [3] and game.player == 0


def test_eight_on_the_open_table_loses():
    game = open_table()
    out = game.judge(shot(2, [], 8))
    assert out.winner == 0 and out.reason == 'early' and game.phase == 'over'


# -- Turns --

def test_own_ball_shoots_again():
    game = with_groups()
    assert game.judge(shot(1, [], 1)).again and game.player == 0


def test_opponents_ball_passes_the_turn():
    game = with_groups()
    out = game.judge(shot(1, [], 9))
    assert not out.again and not out.foul and not out.hand and game.player == 1 and game.down == [9]


def test_own_and_opponents_ball_shoots_again():
    game = with_groups()
    assert game.judge(shot(1, [], 9, 1)).again


def test_a_miss_passes_the_turn():
    game = with_groups()
    out = game.judge(shot(1, [0]))
    assert not out.again and not out.foul and game.player == 1


# -- Fouls --

def test_fouls():
    for s, reason in ((shot(1, [1], 0), 'scratch'), (shot(9, [9]), 'wrong'), (shot(8, [8]), 'wrong'),
                      (shot(None, []), 'nothing'), (shot(1, []), 'cushion'), (shot(1, [1], 1, 0), 'scratch')):
        game = with_groups()
        out = game.judge(s)
        assert out.foul == reason, out.foul
        assert out.hand == 'anywhere' and not out.again and game.player == 1 and out.winner is None


# -- The 8 --

def test_which_ball_may_be_hit():
    assert Game().may_hit(8)
    assert not open_table().may_hit(8) and open_table().may_hit(9)
    game = with_groups()
    assert game.may_hit(1) and not game.may_hit(9) and not game.may_hit(8)
    game = on_eight()
    assert game.on_the_eight() and game.may_hit(8) and not game.may_hit(9)


def test_eight_in_the_called_pocket_wins():
    game = on_eight()
    out = game.judge(shot(8, [], (8, 'Top')), 'Top')
    assert out.winner == 0 and out.reason == 'eight' and game.winner == 0


def test_eight_in_another_pocket_loses():
    out = on_eight().judge(shot(8, [], (8, 'Bottom')), 'Top')
    assert out.winner == 1 and out.reason == 'pocket'


def test_eight_with_a_foul_loses():
    for s in (shot(8, [], (8, 'Top'), 0), shot(9, [], (8, 'Top'))):
        out = on_eight().judge(s, 'Top')
        assert out.winner == 1 and out.reason == 'foul'


def test_eight_with_the_last_own_ball_loses():
    game = with_groups([1, 2, 3, 4, 5, 6])
    out = game.judge(shot(7, [], 7, 8), 'Top')
    assert out.winner == 1 and out.reason == 'early'


def test_missing_the_eight_passes_the_turn():
    game = on_eight()
    out = game.judge(shot(8, [8]), 'Top')
    assert out.winner is None and game.player == 1 and not out.foul


def test_scratch_on_the_eight_is_a_normal_foul():
    game = on_eight()
    out = game.judge(shot(8, [8], 0), 'Top')
    assert out.winner is None and out.foul == 'scratch' and out.hand == 'anywhere'


def test_conceding_loses():
    game = with_groups()
    out = game.concede()
    assert out.winner == 1 and out.reason == 'conceded' and game.phase == 'over'


TESTS = [test_only_the_first_ball_counts, test_a_cushion_before_the_first_ball_does_not_count,
         test_groups_of_the_balls, test_break_with_four_cushions_passes_the_turn,
         test_weak_break_racks_again_for_the_opponent, test_ball_pocketed_at_the_break_shoots_again_without_groups,
         test_eight_at_the_break_returns, test_scratch_at_the_break, test_eight_and_scratch_at_the_break,
         test_first_ball_down_decides_the_groups, test_no_groups_after_a_foul,
         test_eight_on_the_open_table_loses, test_own_ball_shoots_again, test_opponents_ball_passes_the_turn,
         test_own_and_opponents_ball_shoots_again, test_a_miss_passes_the_turn, test_fouls,
         test_which_ball_may_be_hit, test_eight_in_the_called_pocket_wins, test_eight_in_another_pocket_loses,
         test_eight_with_a_foul_loses, test_eight_with_the_last_own_ball_loses,
         test_missing_the_eight_passes_the_turn, test_scratch_on_the_eight_is_a_normal_foul,
         test_conceding_loses]
