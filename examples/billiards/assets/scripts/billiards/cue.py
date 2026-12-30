"""The cue: points at the chosen spot of the ball, is drawn back with the pull,
strikes, and fades while the balls move."""
import math
import genie
from genie import Behaviour
import scripts.billiards.aim as aim
import scripts.billiards.table as table

DRAWN = 16.0                    # units the cue goes back at full strength


class Cue(Behaviour):
    def on_start(self):
        self.sprite = self.object.get_component('SpriteComponent')
        self.alpha = 0.0
        self.back = 0.0

    def on_late_tick(self, dt):
        shown = table.state in ('aiming', 'pulling', 'striking')
        self.alpha = genie.move_towards(self.alpha, 1.0 if shown else 0.0, genie.time.unscaled_dt * 5)
        self.sprite.color = [1.0, 1.0, 1.0, self.alpha]
        if not shown:
            return
        if table.state == 'striking':
            self.back = genie.move_towards(self.back, 0.0, dt * DRAWN / aim.STRIKE_TIME)
        else:
            self.back = table.pull * DRAWN
        ball, d = table.balls[0].place(), table.aim
        away = table.BALL + 0.5 + self.back
        aside = table.side * table.BALL
        self.object.pose.set_position(ball.x - d[0] * away - d[1] * aside, ball.y - d[1] * away + d[0] * aside)
        self.object.pose.rotation = math.atan2(d[1], d[0])
        self.object.pose.set_scale(math.cos(table.tilt), 1.0)
