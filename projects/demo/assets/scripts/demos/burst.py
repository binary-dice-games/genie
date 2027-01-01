"""Particles demo: Space (Action) sets off an explosion at the hero, and a
timed one goes off around the arena every few seconds. The prefab does the
rest: its emitter has one burst and then removes the object."""
import random
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons


class Burst(Behaviour):
    period: float = Param(3.0, 'Period', hint='Seconds between bursts.', range=(0.1, 30))

    def on_start(self):
        self.buttons = Buttons('Action')
        self.timer = 1.0

    def on_tick(self, dt):
        self.timer -= dt
        if self.timer <= 0:
            self.timer = self.period
            self.burst(vec2(random.uniform(-220, 220), random.uniform(-120, 120)))
        if self.buttons.pressed('Action'):
            hero = genie.scene.find('Hero')
            if hero:
                self.burst(hero.pose.position)

    def burst(self, at):
        boom = genie.scene.instantiate('prefabs/explosion.prefab', layer='World')
        boom.pose.set_position(at.x, at.y)
