"""The mouse on the table: aims, pulls the cue back, shoots, cancels, calls a pocket.
On a touch screen a finger turns the cue, a tap points it, and power.py pulls it back.
The object of this script also has match.py and placement.py."""
import math
import genie
from genie import Behaviour, vec2
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table

STRIKE_TIME = 0.05                  # seconds the cue needs to reach the ball
TAP = 1.5                           # a finger that moved less than this has tapped


class Aim(Behaviour):
    def on_start(self):
        self.start_at = None        # where the pull began
        self.wait = 0.0
        self.drawn = 0.0            # how far the cue was drawn back at the release
        self.finger = None          # where it was last, while it is on the table
        self.moved = 0.0            # and how far it came
        self.subscribe('table_shoot', self.on_button)
        self.subscribe('table_cancel', self.on_cancel)

    def on_button(self, event):
        if not event['params']['pressed']:
            if table.state == 'pulling':
                self.release()
            elif self.finger and self.moved < TAP:
                self.point_at(self.finger)
            self.finger = None
            return
        if genie.platform.touch:
            return                  # touched() follows, or power.py
        p = pointer.place()
        if table.state != 'aiming' or p is None or genie.time.scale == 0 or genie.ui.is_pointer_over_ui():
            return
        if table.tool_at(p):
            return
        if table.game.on_the_eight() and (self.call_at(p) or table.called is None):
            return
        self.start_at, table.state = p, 'pulling'

    def call_at(self, p):
        """Calls the pocket at this point, if there is a new one."""
        pocket = table.pocket_at(p)
        if not pocket or pocket == table.called:
            return False
        genie.send(self.object, 'call', pocket)
        return True

    def point_at(self, p):
        ball = table.balls[0].place()
        x, y = p.x - ball.x, p.y - ball.y
        away = math.sqrt(x * x + y * y)
        if away > 1.0:
            table.aim = (x / away, y / away)

    # -- A finger --------------------------------------------------------------

    def touched(self, x, y):
        p = vec2(x, y)
        if table.state != 'aiming' or (table.game.on_the_eight() and self.call_at(p)):
            return
        if genie.input.action_pressed('Shoot'):
            self.finger, self.moved = p, 0.0
        else:                       # a quick tap: it is gone already
            self.point_at(p)

    def turn_with(self, p):
        """The cue turns as the finger goes around the cue ball, so it need not cover the
        target, and far from the ball it aims finely."""
        ball = table.balls[0].place()
        x0, y0, x1, y1 = self.finger.x - ball.x, self.finger.y - ball.y, p.x - ball.x, p.y - ball.y
        self.moved += math.sqrt((x1 - x0) ** 2 + (y1 - y0) ** 2)
        self.finger = p
        if self.moved < TAP or min(x0 * x0 + y0 * y0, x1 * x1 + y1 * y1) < 9.0:
            return
        turn = math.atan2(y1, x1) - math.atan2(y0, x0)
        c, s = math.cos(turn), math.sin(turn)
        table.aim = (table.aim[0] * c - table.aim[1] * s, table.aim[0] * s + table.aim[1] * c)

    # --------------------------------------------------------------------------

    def on_cancel(self, event):
        if not event['params']['pressed'] or genie.time.scale == 0:
            return
        if table.state == 'pulling':
            self.cancel()
        elif table.state == 'aiming' and table.called and not self.over_tool():
            genie.send(self.object, 'call', None)

    def over_tool(self):
        p = pointer.place()
        return p is not None and table.tool_at(p)

    def cancel(self):
        table.state, table.pull = 'aiming', 0.0

    def release(self):
        if table.pull <= 0:
            self.cancel()
            return
        table.state, self.wait = 'striking', STRIKE_TIME

    def on_tick(self, dt):
        if table.state == 'striking':
            self.wait -= dt
            if self.wait <= 0:
                genie.send(self.object, 'play')
                self.wait = 1000.0          # once
            return
        if genie.time.scale == 0:
            return
        p = pointer.place()
        if p is None:
            return
        if genie.platform.touch:
            if self.finger and table.state == 'aiming':
                self.turn_with(p)
            return
        if table.state == 'aiming' and not genie.ui.is_pointer_over_ui() and not table.tool_at(p):
            self.point_at(p)
        elif table.state == 'pulling':
            back = (self.start_at.x - p.x) * table.aim[0] + (self.start_at.y - p.y) * table.aim[1]
            table.pull = 0.0 if back < table.LEAST_PULL else min(1.0, back / table.FULL_PULL)
