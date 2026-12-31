"""A picture that is there for a moment: it may rise and fall, then goes away."""
import genie
from genie import Behaviour, Param


class Effect(Behaviour):
    time: float = Param(0.35, hint='Seconds until it is gone')
    up: float = Param(0.0, hint='Speed up at the beginning')
    fall: float = Param(0.0, hint='How it is pulled down')

    def on_tick(self, dt):
        self.time -= dt
        if self.time <= 0:
            genie.scene.destroy(self.object)
        elif self.up or self.fall:
            self.up -= self.fall * dt
            p = self.object.pose.position
            self.object.pose.set_position(p.x, p.y, p.z + self.up * dt)
