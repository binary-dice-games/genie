"""Shows where the shot goes: to the first ball or over one cushion, and where the
two balls go from there. The way comes from cloth.py, as in the game itself; the
engine's circle_cast says what a ball touches on it."""
import math
import genie
from genie import Behaviour, vec2
import scripts.billiards.cloth as cloth
import scripts.billiards.table as table

PASSED_ON = 0.99                # of the speed towards the other ball: half of 1 + Restitution
LINES = 60                      # sprites for the pieces of all lines
FAR = 220.0                     # longer than the table
RED = [0.95, 0.25, 0.22, 1.0]

hits = None                     # (number, direction) of the ball hit first; the tests read it


class Way:
    """A ball on its way: moves it by one small step at a time."""

    def __init__(self, x, y, v, spin):
        self.x, self.y, self.v, self.spin, self.rolling = x, y, v, spin, False

    def speed(self):
        return math.sqrt(self.v[0] * self.v[0] + self.v[1] * self.v[1])

    def advance(self, longest=3.0):
        """Rolls on for a moment; returns where it was."""
        self.was = (self.x, self.y, self.v, self.spin, self.rolling)
        self.dt = max(1 / 60, min(0.05, longest / max(self.speed(), 0.01)))
        self.move(self.dt)
        return self.was[0], self.was[1]

    def back(self, part):
        """Makes the last advance() only this part (0 to 1) of what it was."""
        self.x, self.y, self.v, self.spin, self.rolling = self.was
        self.move(self.dt * part)

    def move(self, dt):
        self.v, self.spin, self.rolling = cloth.half_step(self.v, self.spin, self.rolling, dt)
        self.x, self.y = self.x + self.v[0] * dt, self.y + self.v[1] * dt
        self.v, self.spin, self.rolling = cloth.half_step(self.v, self.spin, self.rolling, dt)

    def rests(self):
        return self.rolling and self.v[0] == 0 and self.v[1] == 0


def into_pocket(x, y, dx, dy):
    """How far along (dx, dy) a ball gets until it falls, or None."""
    nearest = None
    for px, py in table.POCKETS.values():
        along = (px - x) * dx + (py - y) * dy
        aside = (px - x) * dy - (py - y) * dx
        if along > 0 and abs(aside) < table.MOUTH:
            distance = max(0.0, along - math.sqrt(table.MOUTH * table.MOUTH - aside * aside))
            if nearest is None or distance < nearest:
                nearest = distance
    return nearest


class Preview(Behaviour):
    def on_start(self):
        self.lines = []
        for i in range(LINES):
            line = genie.scene.instantiate('prefabs/line.prefab', at=vec2(0, 300), layer='Preview')
            self.lines.append((line, line.get_component('SpriteComponent')))
        self.used = 0
        self.shown = 0
        self.key = None
        self.ghost = genie.scene.find('Ghost')
        self.ghost_sprite = self.ghost.get_component('SpriteComponent')

    def on_late_tick(self, dt):
        kind = genie.settings.get('billiards.preview', 'full')
        if table.state not in ('aiming', 'pulling') or kind == 'off':
            key = None
        else:
            ball = table.balls[0].place()
            strength = table.pull if table.pull > 0 else 0.5
            key = (kind, ball.x, ball.y, table.aim, strength, table.side, table.up, table.tilt, table.called)
        if key == self.key:
            return
        global hits
        self.key, self.used, hits = key, 0, None
        self.ghost.pose.set_position(0.0, 300.0)
        if key:
            self.work_out(kind == 'full', ball.x, ball.y, strength)
        for i in range(self.used, self.shown):      # what the last preview needed more
            self.lines[i][0].pose.set_position(0.0, 300.0)
        self.shown = self.used

    def draw(self, x0, y0, x1, y1, color, alpha=0.8):
        dx, dy = x1 - x0, y1 - y0
        length = math.sqrt(dx * dx + dy * dy)
        if self.used == LINES or length < 0.05:
            return
        line, sprite = self.lines[self.used]
        self.used += 1
        line.pose.set_position((x0 + x1) / 2, (y0 + y1) / 2)
        line.pose.rotation = math.atan2(dy, dx)
        sprite.width = length + 0.1
        sprite.color = [color[0], color[1], color[2], alpha]

    def cast(self, x, y, dx, dy, length):
        """The first thing on a straight way: (kind, distance, answer of the engine)."""
        hit = genie.physics.circle_cast(self.scene, x, y, x + dx * length, y + dy * length, table.BALL,
                                        ignore=table.balls[0].object)
        falls = into_pocket(x, y, dx, dy)
        reach = hit.distance if hit.hit else length
        if falls is not None and falls < reach:
            return 'pocket', falls, None
        return ('hit', hit.distance, hit) if hit.hit else (None, length, None)

    def work_out(self, full, x, y, strength):
        v, spin = cloth.strike(table.speed(strength), table.aim, table.side, table.up, table.tilt)
        way = Way(x, y, v, spin)
        for leg in range(2):
            # After a cushion the spin no longer fits the way, and the cloth bends it.
            hit = self.follow(way, curved=leg == 1 or (table.side != 0 and table.tilt != 0))
            if hit is None:
                break
            ball = table.ball_of(hit.object)
            if ball:
                self.show_hit(way, ball, full)
                return
            if not full or leg == 1:
                break
            n = (hit.normal_x, hit.normal_y)
            across = way.v[0] * n[0] + way.v[1] * n[1]
            away = 1 + cloth.SOFT
            way.v = (way.v[0] - away * across * n[0], way.v[1] - away * across * n[1])
            way.v, way.spin = cloth.cushion(way.v, way.spin, n, abs(across))
            way.rolling = False
        self.show_ghost(way, [1.0, 1.0, 1.0, 0.6])

    def show_ghost(self, way, color):
        self.ghost.pose.set_position(way.x, way.y)
        self.ghost_sprite.color = color

    def follow(self, way, curved=False):
        """Moves `way` to the first thing it touches and draws the line. Returns the
        engine's answer, or None if the ball falls or rests before."""
        white = (1.0, 1.0, 1.0)
        if not curved:
            speed = way.speed()
            if speed < 0.01:
                return None
            dx, dy = way.v[0] / speed, way.v[1] / speed
            kind, distance, hit = self.cast(way.x, way.y, dx, dy, FAR)
            x, y = way.x, way.y
            gone = 0.0
            # What the cloth does to speed and spin until then.
            while True:
                before = gone
                way.advance(6.0)
                gone = (way.x - x) * dx + (way.y - y) * dy
                if gone >= distance:
                    way.back((distance - before) / max(gone - before, 0.001))
                    break
                if way.rests():             # too soft: faint is the way it does not get
                    self.draw(x, y, way.x, way.y, white)
                    self.draw(way.x, way.y, x + dx * distance, y + dy * distance, white, 0.2)
                    return None
            way.x, way.y = x + dx * distance, y + dy * distance
            self.draw(x, y, way.x, way.y, white)
            return hit
        for i in range(40):
            x, y = way.advance(6.0)
            dx, dy = way.x - x, way.y - y
            length = math.sqrt(dx * dx + dy * dy)
            if way.rests() or length < 0.001:
                return None
            dx, dy = dx / length, dy / length
            kind, distance, hit = self.cast(x, y, dx, dy, length)
            self.draw(x, y, x + dx * distance, y + dy * distance, white)
            if kind:
                way.back(distance / length)
                way.x, way.y = x + dx * distance, y + dy * distance
                return hit
        return None

    def show_hit(self, way, ball, full):
        global hits
        allowed = table.game.may_hit(ball.number)
        self.show_ghost(way, [1.0, 1.0, 1.0, 1.0] if allowed else RED)
        there = ball.place()
        nx, ny = there.x - way.x, there.y - way.y
        length = math.sqrt(nx * nx + ny * ny)
        nx, ny = nx / length, ny / length
        hits = (ball.number, (nx, ny))
        if not full:
            return
        towards = way.v[0] * nx + way.v[1] * ny
        share = towards / max(way.speed(), 0.01)
        ahead = 3.0 + 22.0 * share
        self.draw(there.x + nx * 2, there.y + ny * 2, there.x + nx * (2 + ahead), there.y + ny * (2 + ahead),
                  (1.0, 0.86, 0.45), 0.95)
        way.v = (way.v[0] - PASSED_ON * towards * nx, way.v[1] - PASSED_ON * towards * ny)
        way.rolling = False
        gone, time = 0.0, 0
        while time < 15 and gone < 22 and not way.rests():
            x, y = way.advance(2.0)
            self.draw(x, y, way.x, way.y, (0.65, 0.85, 1.0), 0.8)
            gone += math.sqrt((way.x - x) ** 2 + (way.y - y) ** 2)
            time += 1
