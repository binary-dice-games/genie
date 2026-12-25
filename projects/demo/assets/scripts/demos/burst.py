"""Particles demo: Space (Action) sets off an explosion burst at the hero,
and a timed burst fires around the arena every few seconds."""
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
            self.start(self.burst(vec2(random.uniform(-220, 220), random.uniform(-120, 120))))
        if self.buttons.pressed('Action'):
            hero = genie.scene.find('Hero')
            if hero:
                self.start(self.burst(hero.pose.position))

    def burst(self, at):
        sparks = genie.scene.spawn('Burst', at=at, components={'ParticleEmitterComponent': {
            'image': 'textures/fx.atlas#spark', 'size': [6.0, 10.0], 'life': [0.4, 0.9],
            'spawn_rate': 400.0, 'max_particles': 120, 'initial_speed': [60.0, 160.0],
            'initial_direction_spread_degrees': 360.0,
            'tint_curve': [0.0, 1.0, 0.9, 0.5, 1.0, 1.0, 1.0, 0.3, 0.1, 0.0], 'emissive': 1.0}})
        boom = genie.scene.spawn('Boom', at=at, components={
            'SpriteComponent': {'width': 64.0, 'height': 64.0, 'emissive': 1.0},
            'AnimatedSpriteComponent': {'image': 'textures/fx.atlas#explosion', 'animation': 'burst',
                                      'frame_rate': 14.0, 'loop': False}})
        boom.pose.sort_order = 100  # over the sprites around it (spec/27_sprite_sorting)
        yield genie.wait_seconds(0.15)
        sparks.particles.playing = False
        yield genie.wait_seconds(1.0)
        genie.scene.destroy(sparks)
        genie.scene.destroy(boom)
