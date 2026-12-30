"""The table and the game on it, as every script sees them. A module's variables
are shared by all scripts. Only match.py changes the state; the balls and the
pockets add to `shot` what happens to them."""

BALL = 2.0                      # radius of a ball, in world units
HALF = (72.0, 36.0)             # the playing area reaches this far from the middle
HEAD = -36.0                    # x of the head line; the break is played behind it
FOOT = 36.0                     # x of the foot spot, where the rack begins
MOUTH = 4.0                     # a ball falls when its middle is this near a pocket's
POCKETS = {'Pocket Top Left': (-73.0, -37.0), 'Pocket Top': (0.0, -39.0), 'Pocket Top Right': (73.0, -37.0),
           'Pocket Bottom Left': (-73.0, 37.0), 'Pocket Bottom': (0.0, 39.0), 'Pocket Bottom Right': (73.0, 37.0)}
SPOT = (85.7, -8.0, 4.5)        # the large cue ball at the right: middle and radius
ANGLE = (81.7, 14.0, 8.0)       # the arc below it: corner and radius
FASTEST = 360.0                 # speed of the strongest shot, 90 ball widths a second
FULL_PULL = 180.0 / 7           # the pull for it: 180 pixels
LEAST_PULL = 8.0 / 7            # below this the shot is cancelled
STEEPEST = 1.3089969            # the cue can be raised to 75 degrees

state = 'moving'                # 'placing', 'aiming', 'pulling', 'striking', 'moving' or 'over'
game = None                     # rules.Game
shot = None                     # rules.Shot, the one being played
called = None                   # name of the pocket called for the 8
hand = None                     # placing: 'anywhere' or 'head'
wins = [0, 0]                   # games won since Start Game
balls = {}                      # number -> its Ball script; 0 is the cue ball

aim = (1.0, 0.0)                # where the cue points, length 1
pull = 0.0                      # how far it is drawn back, 0 to 1
side = 0.0                      # where it hits the ball, in radii: to the right of the aim
up = 0.0                        # and above the middle
tilt = 0.0                      # how far it is raised, in radians


def speed(pulled):
    """Of a shot with this pull, 0 to 1."""
    return FASTEST * pulled ** 1.5


def ball_of(thing):
    """The Ball script of an object, or None."""
    for ball in balls.values():
        if ball.object == thing:
            return ball
    return None


def resting():
    """Nothing moves any more."""
    for ball in balls.values():
        if not ball.resting():
            return False
    return True


def tool_at(p):
    """What a mouse button would change at this point: 'spot', 'angle' or None."""
    x, y = p.x - SPOT[0], p.y - SPOT[1]
    if x * x + y * y < SPOT[2] * SPOT[2]:
        return 'spot'
    if ANGLE[0] - 1.5 < p.x < ANGLE[0] + ANGLE[2] + 1.5 and ANGLE[1] - ANGLE[2] - 1.5 < p.y < ANGLE[1] + 1.5:
        return 'angle'
    return None


def pocket_at(p):
    for name, middle in POCKETS.items():
        if (p.x - middle[0]) ** 2 + (p.y - middle[1]) ** 2 < 5.5 * 5.5:
            return name
    return None


def is_free(x, y, ignore=0):
    """Does a ball that stands here touch no other one?"""
    for number, ball in balls.items():
        if number != ignore and not ball.gone:
            there = ball.place()
            if (there.x - x) ** 2 + (there.y - y) ** 2 < 4.04 * 4.04:
                return False
    return True
