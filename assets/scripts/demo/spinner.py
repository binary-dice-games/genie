# Spins its object at a constant rate (on_tick + a declared parameter).
from genie import Behaviour


class Spinner(Behaviour):
    speed: float = 1.5  # radians per second, editable in the Inspector

    def on_tick(self, dt):
        pose = self.object.pose
        pose.rotation = pose.rotation + self.speed * dt
