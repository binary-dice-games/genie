"""Video demo: a light circling the portal so its packed normal and depth
channels light up as it moves."""
import math
import genie
from genie import Behaviour, Param, vec2


class Orbit(Behaviour):
    radius: float = Param(110.0, 'Radius', hint='World units.', range=(0, 500))
    speed: float = Param(1.2, 'Speed', hint='Degrees per second.', angle=True)

    def on_start(self):
        self.center = self.object.pose.position.xy

    def on_tick(self, dt):
        a = genie.time.time * self.speed
        self.object.pose.position = self.center + vec2(math.cos(a) * self.radius, math.sin(a) * self.radius * 0.6)
