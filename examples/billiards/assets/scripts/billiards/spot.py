"""The large cue ball at the right: its red dot is where the cue hits. Dragging the
dot turns the ball under it. Right click: the middle again."""
import math
import genie
import scripts.billiards.pointer as pointer
import scripts.billiards.table as table
import scripts.billiards.turning as turning
from scripts.billiards.ball_skin import BallSkin

FARTHEST = 0.5                  # the cue slips off beyond that, in radii


class Spot(BallSkin):
    def on_start(self):
        super().on_start()
        self.front = self.turn
        self.held = False
        self.subscribe('table_shoot', self.on_button)
        self.subscribe('table_cancel', self.on_cancel)

    def on_click(self, event):
        self.held = genie.input.action_pressed('Shoot') and table.state == 'aiming' and genie.time.scale > 0

    def on_button(self, event):
        if not event['params']['pressed']:
            self.held = False

    def on_cancel(self, event):
        p = pointer.place()
        if event['params']['pressed'] and table.state == 'aiming' and p is not None and table.tool_at(p):
            table.side = table.up = table.tilt = 0.0

    def on_tick(self, dt):
        p = pointer.place() if self.held else None
        if p is not None and table.state == 'aiming':
            x, y = (p.x - table.SPOT[0]) / table.SPOT[2], (table.SPOT[1] - p.y) / table.SPOT[2]
            away = math.sqrt(x * x + y * y)
            keep = min(1.0, FARTHEST / away) if away else 1.0
            table.side, table.up = x * keep, y * keep
            if away < (0.12 if genie.platform.touch else 0.06):
                table.side = table.up = 0.0

    def on_late_tick(self, dt):
        # The turn that brings the front of the ball to the chosen place.
        away = math.sqrt(table.side * table.side + table.up * table.up)
        half = math.asin(away) / 2
        s = math.sin(half) / away if away else 0.0
        self.turn = turning.multiply((table.up * s, table.side * s, 0.0, math.cos(half)), self.front)
        self.sprite.shader_params.orientation = [self.turn[0], self.turn[1], self.turn[2], self.turn[3]]
        self.sprite.shader_params.dim = [0.0 if table.state in ('aiming', 'pulling', 'striking') else 0.6]
