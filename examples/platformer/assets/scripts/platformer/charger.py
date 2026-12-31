"""The dynamite: walks until it sees the hero, then rushes; dazed when it hits a wall.
It can only be defeated while dazed."""
import genie
from genie import Param
from scripts.platformer.enemy import Enemy


class Charger(Enemy):
    sight: float = Param(96.0, hint='How far it sees, in units')
    daze: float = Param(2.0, hint='Seconds it is dazed')

    def on_start(self):
        self.state = 'walk'
        self.clock = 0.0

    def on_tick(self, dt):
        if not self.alive:
            return
        body = self.object.rigidbody
        if self.state == 'walk':
            self.play('walk')
            self.walk(self.speed)
            at = self.hero_at()
            if at and 0 < at[0] < self.sight and -8 < at[1] < 24:
                self.state = 'charge'
                genie.publish('enemy_charges')
        elif self.state == 'charge':
            self.play('charge')
            if self.at_wall():
                self.state = 'dazed'
                self.clock = self.daze
            elif self.on_ground() and self.at_edge():
                self.state = 'walk'
            else:
                body.set_linear_velocity(self.way * self.speed * 3, body.velocity.y)
        else:
            self.play('stun')
            body.set_linear_velocity(0, body.velocity.y)
            self.clock -= dt
            if self.clock <= 0:
                self.state = 'walk'
                self.way = -self.way

    def stomped(self):
        if self.state == 'dazed':
            self.die()
