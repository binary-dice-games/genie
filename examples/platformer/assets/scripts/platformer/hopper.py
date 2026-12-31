"""The cactus: walks, and jumps from time to time."""
from genie import Param
from scripts.platformer.enemy import Enemy


class Hopper(Enemy):
    every: float = Param(2.0, 'Jumps Every', hint='Seconds')
    jump: float = Param(219.0, 'Jump Speed', hint='219 is 2.5 tiles high')

    def on_start(self):
        self.wait = self.every

    def on_tick(self, dt):
        if not self.alive:
            return
        body = self.object.rigidbody
        self.wait -= dt
        if self.on_ground() and body.velocity.y > -20:
            self.walk(self.speed)
            self.play('run')
            if self.wait <= 0:
                self.wait = self.every
                body.set_linear_velocity(0, -self.jump)     # straight up: it never misses its ledge
        else:
            self.play('jump' if body.velocity.y < 0 else 'fall')
