"""Creeps toward the hero, but only while nobody sees it (spec/52_visibility)."""
import genie
from genie import Behaviour, Param, vec2


class Stalker(Behaviour):
    speed: float = Param(25.0, 'Speed', hint='World units per second.', range=(0, 500))
    keep_away: float = Param(40.0, 'Keep Away',
                             hint='Stops this far from the hero, in world units.', range=(0, 500))

    def on_start(self):
        self.seen = False

    def on_became_visible(self):
        self.seen = True

    def on_became_hidden(self):
        self.seen = False

    def on_tick(self, dt):
        hero = genie.scene.find('Hero')
        if self.seen or not hero:
            return
        here = self.object.pose.position
        there = hero.pose.position
        x, y = there.x - here.x, there.y - here.y
        distance = (x * x + y * y) ** 0.5
        if distance > self.keep_away:
            step = self.speed * dt / distance
            self.object.pose.position = vec2(here.x + x * step, here.y + y * step)
