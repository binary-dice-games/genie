"""A saw: hurts, and may go to and fro."""
import math
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Saw(Behaviour):
    along: float = Param(0.0, 'Way Along', hint='How far it moves to the right, in units')
    up: float = Param(0.0, 'Way Up', hint='How far it moves up')
    time: float = Param(3.0, hint='Seconds there and back')

    def on_start(self):
        self.home = self.object.pose.position
        self.clock = 0.0

    def on_tick(self, dt):
        if not self.along and not self.up:
            return
        self.clock += dt
        part = 0.5 - 0.5 * math.cos(2 * math.pi * self.clock / self.time)
        self.object.pose.set_position(self.home.x + self.along * part, self.home.y, self.home.z + self.up * part)

    def on_enter(self, other):
        if other.has_tag('hero'):
            level.hero.hurt()
