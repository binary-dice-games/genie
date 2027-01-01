"""The red press: flies, drops on the hero when it is below, and rises slowly. Its spikes hurt,
its top can be stood on."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Crusher(Behaviour):
    reach: float = Param(28.0, hint='How near below the hero must be, to the side')
    pull: float = Param(1200.0, 'Falls Faster By', hint='Units a second, each second')
    fall: float = Param(360.0, 'Fastest Fall')
    rise: float = Param(35.0, 'Rising Speed')
    stay: float = Param(0.7, hint='Seconds on the ground')

    def on_start(self):
        self.home = self.object.pose.position.z
        self.state = 'hang'
        self.clock = 0.0
        self.speed = 0.0
        self.floor = None

    def on_tick(self, dt):
        if dt == 0:
            return
        body = self.object.rigidbody
        p = self.object.pose.position
        if self.floor is None:              # where the spikes will meet the ground
            hit = genie.physics.ray_cast(self.scene, p.x, -p.z + 12, p.x, -p.z + 260, ignore=self.object, layers='Default')
            if not hit.hit:                 # the ground is made in the first physics step
                return
            self.floor = -hit.y + 9
        if self.state == 'hang':
            if self.sees_hero(p):
                self.state = 'fall'
                self.speed = 0.0
                self.object.anim.playing = False
        elif self.state == 'fall':
            self.speed = min(self.fall, self.speed + self.pull * dt)
            body.set_linear_velocity(0, self.speed)
            if p.z - self.speed * dt <= self.floor:
                body.set_linear_velocity(0, 0)
                body.teleport(p.x, -self.floor)
                self.state = 'stay'
                self.clock = self.stay
                genie.publish('crusher_slammed', x=p.x)
        elif self.state == 'stay':
            self.clock -= dt
            if self.clock <= 0:
                self.state = 'rise'
                self.object.anim.playing = True
                self.object.anim.animation = 'fly'
        else:
            body.set_linear_velocity(0, -self.rise)
            if p.z >= self.home:
                body.set_linear_velocity(0, 0)
                self.state = 'hang'
                self.object.anim.animation = 'idle'

    def sees_hero(self, p):
        """Is it below, between the spikes and the ground?"""
        hero = level.hero
        if hero is None or not hero.alive:
            return False
        h = hero.object.pose.position
        return abs(h.x - p.x) < self.reach and self.floor - 24 < h.z < p.z

    def on_contact(self, contact):
        # Where the hero is tells more than the normal: a fast press is already deep in it when they meet.
        if contact['other'].has_tag('hero'):
            h, p = level.hero.object.pose.position, self.object.pose.position
            if h.z < p.z and abs(h.x - p.x) < 18:       # below, and not beside it
                level.hero.hurt()
