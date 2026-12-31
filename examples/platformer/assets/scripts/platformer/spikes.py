"""Spikes: always out, or in and out by turns."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level

FRAMES = ['01', '02', '03']         # in, half, out


class Spikes(Behaviour):
    moving: bool = Param(False, hint='In and out, instead of always out')
    out_time: float = Param(2.0, hint='Seconds out')
    in_time: float = Param(2.0, hint='Seconds in')
    delay: float = Param(0.0, hint='Seconds before the first time in, to alternate two of them')

    def on_start(self):
        self.out = True
        self.set_frame(2)
        if self.moving:
            self.start(self.move())

    def set_frame(self, frame):
        self.object.get_component('SpriteComponent').image = 'textures/traps.atlas#spikes_move_' + FRAMES[frame]

    def move(self):
        yield genie.wait_seconds(self.out_time + self.delay)
        while True:
            self.set_frame(1)
            yield genie.wait_seconds(0.08)
            self.out = False
            self.object.trigger.collides_with = 'None'
            self.set_frame(0)
            yield genie.wait_seconds(self.in_time)
            self.set_frame(1)               # a warning before they hurt
            yield genie.wait_seconds(0.25)
            self.out = True
            self.object.trigger.collides_with = 'Hero'
            self.set_frame(2)
            yield genie.wait_seconds(self.out_time)

    def on_enter(self, other):
        if self.out and other.has_tag('hero'):
            level.hero.hurt()
