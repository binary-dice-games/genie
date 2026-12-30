"""How a ball spins: what the cue gives it, what the cloth does to it, and how it
leaves a cushion. Plain Python without genie, so that it can be tested alone; the
balls and the preview use the same functions.

x is right, y is down the screen, z is towards the viewer. A speed is (x, y) in
units a second; a spin is (x, y, z), the axis times radians a second. Box2D knows
only the speed: the spin is ours."""
import math

RADIUS = 2.0        # of a ball
ROLL = 16.0         # what a rolling ball loses each second: Linear Friction of its body
SLIDE = 160.0       # how hard the cloth rubs on a sliding one
SPIN = 40.0         # how fast the spin around the vertical axis dies away
RUB = 0.2           # friction of a ball's side on a cushion
SOFT = 0.75         # what a cushion gives back: Restitution of its body

STILL = (0.0, 0.0, 0.0)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def rolling_spin(v):
    """The spin of a ball that rolls at the speed v."""
    return (-v[1] / RADIUS, v[0] / RADIUS)


def strike(speed, aim, right, up, tilt):
    """The cue hits the ball: returns its speed and its spin. `aim` is the
    direction, length 1; `right` and `up` say where it is hit, in radii from the
    middle; `tilt` is the angle of the raised cue, in radians."""
    c, s = math.cos(tilt), math.sin(tilt)
    cue = (aim[0] * c, aim[1] * c, -s)                  # where the cue goes
    x = cross((-aim[1], aim[0], 0.0), cue)              # its right side
    y = cross((aim[0] * s, aim[1] * s, c), cue)         # its upper side
    k = 2.5 * speed / RADIUS
    spin = (k * (right * x[0] + up * y[0]), k * (right * x[1] + up * y[1]), k * (right * x[2] + up * y[2]))
    return (speed * c * aim[0], speed * c * aim[1]), spin


def step(v, spin, rolling, dt):
    """What the cloth does in dt seconds. `v` already lost the rolling friction.
    `rolling` is what this returned last time. Returns speed, spin, rolling."""
    wx, wy, wz = spin
    wz = max(0.0, wz - SPIN * dt) if wz > 0 else min(0.0, wz + SPIN * dt)
    if rolling:
        # Expected: the ball rolls on, a little slower. More than that is a hit.
        was = RADIUS * math.sqrt(wx * wx + wy * wy)
        keep = max(0.0, 1.0 - ROLL * dt / was) if was else 0.0
        wx, wy = wx * keep, wy * keep
    # How the lowest point of the ball moves over the cloth.
    ux, uy = v[0] - RADIUS * wy, v[1] + RADIUS * wx
    slip = math.sqrt(ux * ux + uy * uy)
    # The slip shrinks 3.5 times as fast as the speed changes.
    if slip <= 3.5 * SLIDE * dt:
        v = (v[0] - ux * 2 / 7, v[1] - uy * 2 / 7)
        wx, wy = rolling_spin(v)
        return v, (wx, wy, wz), True
    ax, ay = -SLIDE * ux / slip * dt, -SLIDE * uy / slip * dt
    return (v[0] + ax, v[1] + ay), (wx + 2.5 * ay / RADIUS, wy - 2.5 * ax / RADIUS, wz), False


def half_step(v, spin, rolling, dt):
    """Half of dt, rolling friction included. A ball moves for dt seconds with the speed
    of the middle of that time, or its curve would depend on the frame rate."""
    return step(slow_down(v, dt / 2), spin, rolling, dt / 2)


def slow_down(v, dt):
    """The rolling friction, which the balls get from their body."""
    speed = math.sqrt(v[0] * v[0] + v[1] * v[1])
    keep = max(0.0, 1.0 - ROLL * dt / speed) if speed else 0.0
    return (v[0] * keep, v[1] * keep)


def cushion(v, spin, normal, speed):
    """The ball's side rubs on a cushion. `v` is its speed after it bounced, `normal`
    points out of the cushion, and `speed` is how fast it came towards it."""
    tx, ty = -normal[1], normal[0]                      # along the cushion
    slip = v[0] * tx + v[1] * ty - RADIUS * spin[2]
    most = RUB * (1 + SOFT) * speed
    push = max(-most, min(most, -slip * 2 / 7))
    return (v[0] + push * tx, v[1] + push * ty), (spin[0], spin[1], spin[2] - 2.5 * push / RADIUS)
