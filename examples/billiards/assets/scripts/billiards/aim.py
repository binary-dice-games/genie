"""The mouse on the table: aims, pulls the cue back, shoots, cancels, calls a pocket.
The object of this script also has match.py and placement.py."""
import math
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table

STRIKE_TIME = 0.05                  # seconds the cue needs to reach the ball


class Aim(Behaviour):
    def on_start(self):
        self.start_at = None        # where the pull began
        self.wait = 0.0
        self.drawn = 0.0            # how far the cue was drawn back at the release
        self.subscribe('table_shoot', self.on_button)
        self.subscribe('table_cancel', self.on_cancel)

    def on_button(self, event):
        if not event['params']['pressed']:
            if table.state == 'pulling':
                self.release()
            return
        p = pointer.place()
        if table.state != 'aiming' or p is None or genie.time.scale == 0 or genie.ui.is_pointer_over_ui():
            return
        if table.tool_at(p):
            return
        if table.game.on_the_eight():
            pocket = table.pocket_at(p)
            if pocket and (table.called is None or pocket != table.called):
                genie.send(self.object, 'call', pocket)
                return
            if table.called is None:
                return
        self.start_at, table.state = p, 'pulling'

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
        if table.state == 'aiming' and not genie.ui.is_pointer_over_ui() and not table.tool_at(p):
            ball = table.balls[0].place()
            x, y = p.x - ball.x, p.y - ball.y
            away = math.sqrt(x * x + y * y)
            if away > 1.0:
                table.aim = (x / away, y / away)
        elif table.state == 'pulling':
            back = (self.start_at.x - p.x) * table.aim[0] + (self.start_at.y - p.y) * table.aim[1]
            table.pull = 0.0 if back < table.LEAST_PULL else min(1.0, back / table.FULL_PULL)
