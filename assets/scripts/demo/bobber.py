# Moves its object up and down forever with a generator coroutine.
import genie
from genie import Behaviour, vec2


class Bobber(Behaviour):
    height: float = 40.0
    period: float = 1.2  # seconds for one full up-and-down

    def on_start(self):
        self.home = self.object.pose.position
        self.start(self.bob())

    def bob(self):
        while True:
            yield self.glide(self.home + vec2(0, -self.height))
            yield self.glide(self.home)

    def glide(self, target):
        start = self.object.pose.position
        t = 0.0
        while t < 1.0:
            t = min(1.0, t + genie.time.dt / (self.period / 2))
            self.object.pose.position = start + (target - start) * t
            yield genie.next_frame()
