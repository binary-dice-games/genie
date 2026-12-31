"""The elephant: stands still; turns to the hero and fires."""
import genie
from genie import Param
from scripts.platformer.enemy import Enemy


class Cannon(Enemy):
    every: float = Param(2.5, 'Fires Every', hint='Seconds')
    sight: float = Param(192.0, hint='How near the hero must be, in units')

    def on_start(self):
        self.wait = 1.0
        self.firing = False

    def on_tick(self, dt):
        if not self.alive:
            return
        self.object.rigidbody.set_linear_velocity(0, self.object.rigidbody.velocity.y)
        at = self.hero_at()
        if not at or abs(at[0]) > self.sight or self.firing:
            return
        if at[0] < -8:
            self.way = -self.way
        self.look()
        self.wait -= dt
        if self.wait <= 0:
            self.wait = self.every
            self.firing = True
            self.start(self.fire())

    def fire(self):
        self.play('attack')
        yield genie.wait_seconds(5 / 20)
        if self.alive:
            p = self.object.pose.position
            ball = genie.scene.instantiate('prefabs/cannonball.prefab', layer='World')
            ball.pose.set_position(p.x + self.way * 16, p.y, p.z + 19)
            genie.send(ball, 'fly', self.way)
            genie.publish('cannon_fired', x=p.x)
            yield genie.wait_seconds(2 / 20)
        if self.alive:
            self.play('idle')
        self.firing = False
