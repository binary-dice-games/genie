"""How a ball is turned, as a quaternion (x, y, z, w). Plain Python without genie."""
import math
import random


def multiply(a, b):
    """First turned by b, then by a."""
    return (a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2])


def normalized(q):
    length = math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3])
    return (q[0] / length, q[1] / length, q[2] / length, q[3] / length)


def turned(q, spin, dt):
    """q after turning with `spin` (the axis times radians a second) for dt seconds."""
    speed = math.sqrt(spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2])
    if speed * dt < 1e-6:
        return q
    half = speed * dt / 2
    s = math.sin(half) / speed
    return normalized(multiply((spin[0] * s, spin[1] * s, spin[2] * s, math.cos(half)), q))


def point(q, p):
    """Where the point p of the ball is after it was turned by q."""
    r = multiply(multiply(q, (p[0], p[1], p[2], 0.0)), (-q[0], -q[1], -q[2], q[3]))
    return (r[0], r[1], r[2])


def anyhow():
    return normalized((random.random() - 0.5, random.random() - 0.5, random.random() - 0.5, random.random() + 0.01))
