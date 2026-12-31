"""The red press: slams down when the hero is below, and rises slowly. Its spikes hurt,
its top can be stood on."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Crusher(Behaviour):
    reach: float = Param(20.0, hint='How near below the hero must be, to the side')
    fall: float = Param(300.0, 'Falling Speed')
    rise: float = Param(35.0, 'Rising Speed')
    stay: float = Param(0.6, hint='Seconds on the ground')

    def on_start(self):
        self.home = self.object.pose.position.z
        self.state = 'hang'
        self.clock = 0.0
        self.floor = None

    def on_tick(self, dt):
        body = self.object.rigidbody
        p = self.object.pose.position
        if self.floor is None:              # where the spikes will meet the ground
            hit = genie.physics.ray_cast(self.scene, p.x, -p.z + 12, p.x, -p.z + 260, ignore=self.object, layers='Default')
            if not hit.hit:                 # the ground is made in the first physics step
                return
            self.floor = -hit.y + 9
        if self.state == 'hang':
            hero = level.hero.object.pose.position
            if level.hero.alive and abs(hero.x - p.x) < self.reach and self.floor - 16 < hero.z < p.z:
                self.state = 'fall'
        elif self.state == 'fall':
            body.set_linear_velocity(0, self.fall)
            if p.z - self.fall * dt <= self.floor:
                body.set_linear_velocity(0, 0)
                body.teleport(p.x, -self.floor)
                self.state = 'stay'
                self.clock = self.stay
                genie.publish('crusher_slammed', x=p.x)
        elif self.state == 'stay':
            self.clock -= dt
            if self.clock <= 0:
                self.state = 'rise'
        else:
            body.set_linear_velocity(0, -self.rise)
            if p.z >= self.home:
                body.set_linear_velocity(0, 0)
                self.state = 'hang'

    def on_contact(self, contact):
        # The normal points out of the hero: up into the spikes when it is below.
        if contact['other'].has_tag('hero') and contact['normal'].y < -0.5:
            level.hero.hurt()
