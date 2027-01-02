"""A hero who walks by behind the title, and comes again from the other side."""
import genie
from genie import Behaviour, Param


class Stroll(Behaviour):
    speed: float = Param(30.0, hint='Units a second; below 0 to the left')
    first: float = Param(-24.0, 'From', hint='Where the way begins')
    last: float = Param(450.0, 'To', hint='Where it ends')

    def on_start(self):
        self.object.pose.face(self.speed, 0.0)
        anim = self.object.anim
        anim.animation = 'walk'
        anim.playing = True

    def on_tick(self, dt):
        p = self.object.pose.position
        x = p.x + self.speed * dt
        if x > self.last:
            x = self.first
        elif x < self.first:
            x = self.last
        self.object.pose.set_position(x, p.y, p.z)
