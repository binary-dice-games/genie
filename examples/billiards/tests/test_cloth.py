"""The spin of the balls (scripts/billiards/cloth.py and turning.py), run in the
engine's script VM by tests/test_example_billiards.cpp."""
import math
import scripts.billiards.cloth as cloth
import scripts.billiards.turning as turning

DT = 1.0 / 60


def near(a, b, tolerance=0.001):
    assert abs(a - b) <= tolerance, str(a) + ' is not ' + str(b)


def after(v, spin, limit=3000):
    """Rolls a free ball until it rests: how far it went, in ball widths."""
    x, y, rolling = 0.0, 0.0, False
    for i in range(limit):
        v = cloth.slow_down(v, DT)
        v, spin, rolling = cloth.step(v, spin, rolling, DT)
        x, y = x + v[0] * DT, y + v[1] * DT
        if rolling and v[0] == 0 and v[1] == 0:
            return x / 4, y / 4
    assert False, 'it never rests'


def full_hit(speed, up):
    """The cue ball rolls 5 ball widths, hits a ball full, and rolls on (or back)."""
    v, spin = cloth.strike(speed * 4, (1.0, 0.0), 0.0, up, 0.0)
    x, rolling = 0.0, False
    while x < 20:
        v = cloth.slow_down(v, DT)
        v, spin, rolling = cloth.step(v, spin, rolling, DT)
        x += v[0] * DT
    return after((v[0] * 0.01, 0.0), spin)[0]


def test_draw_comes_back_and_follow_runs_on():
    assert -15 < full_hit(40, -0.5) < -8
    assert 0 < full_hit(40, 0.0) < 4
    assert 14 < full_hit(40, 0.5) < 23


def test_a_hit_at_four_tenths_rolls_at_once():
    v, spin = cloth.strike(100, (0.6, 0.8), 0.0, 0.4, 0.0)
    near(v[0] - cloth.RADIUS * spin[1], 0)
    near(v[1] + cloth.RADIUS * spin[0], 0)


def test_a_hit_in_the_middle_does_not_spin():
    v, spin = cloth.strike(100, (0.6, 0.8), 0.0, 0.0, 0.0)
    near(v[0], 60)
    near(v[1], 80)
    assert spin == (0, 0, 0)


def test_a_rolling_ball_loses_the_same_speed_each_second():
    v, spin, rolling = (80.0, 0.0), (0.0, 40.0, 0.0), True
    for i in range(60):
        v = cloth.slow_down(v, DT)
        v, spin, rolling = cloth.step(v, spin, rolling, DT)
    assert rolling
    near(v[0], 64, 0.01)
    near(spin[1], 32, 0.01)


def test_a_raised_cue_curves_to_the_side_it_hits():
    straight = after(*cloth.strike(120, (1.0, 0.0), 0.5, 0.0, 0.0))
    near(straight[1], 0)
    right = after(*cloth.strike(120, (1.0, 0.0), 0.5, 0.0, math.radians(30)))
    left = after(*cloth.strike(120, (1.0, 0.0), -0.5, 0.0, math.radians(30)))
    assert 9 < right[1] < 17     # y is down: to the right of a ball that goes right
    near(left[1], -right[1])
    assert right[0] < straight[0]


def test_side_spin_opens_the_angle_at_a_cushion():
    # Straight into a cushion at the right, and back.
    for side, sign in ((0.5, 1), (-0.5, -1), (0.0, 0)):
        v, spin = cloth.strike(120, (1.0, 0.0), side, 0.0, 0.0)
        v, spin = cloth.cushion((-v[0] * 0.75, 0.0), spin, (-1.0, 0.0), v[0])
        angle = math.degrees(math.atan2(v[1], -v[0]))
        near(angle, 25 * sign, 0.5)


def test_one_circumference_is_one_turn():
    # The point on top goes the way the ball rolls, and comes back up.
    for x, y in ((1, 0), (0, 1), (-1, 0), (0.6, -0.8)):
        spin = cloth.rolling_spin((40.0 * x, 40.0 * y))
        spin = (spin[0], spin[1], 0.0)
        quarter = 2 * math.pi * cloth.RADIUS / 40 / 4
        q = turning.turned((0.0, 0.0, 0.0, 1.0), spin, quarter)
        top = turning.point(q, (0.0, 0.0, 1.0))
        near(top[0], x)
        near(top[1], y)
        near(top[2], 0)
        for i in range(300):
            q = turning.turned(q, spin, quarter / 100)
        top = turning.point(q, (0.0, 0.0, 1.0))
        near(top[2], 1)


def test_small_steps_do_not_drift():
    q = turning.anyhow()
    for i in range(10000):
        q = turning.turned(q, (3.0, -5.0, 2.0), 0.01)
    near(q[0] ** 2 + q[1] ** 2 + q[2] ** 2 + q[3] ** 2, 1, 0.00001)


TESTS = [test_draw_comes_back_and_follow_runs_on, test_a_hit_at_four_tenths_rolls_at_once,
         test_a_hit_in_the_middle_does_not_spin, test_a_rolling_ball_loses_the_same_speed_each_second,
         test_a_raised_cue_curves_to_the_side_it_hits, test_side_spin_opens_the_angle_at_a_cushion,
         test_one_circumference_is_one_turn, test_small_steps_do_not_drift]
