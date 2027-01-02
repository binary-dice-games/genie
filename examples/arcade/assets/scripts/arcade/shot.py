"""A thrown weapon: flies straight until it meets something."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.sounds as sounds

CELL = 16


class Shot(Behaviour):
    speed: float = Param(15.0, hint='Cells a second')
    hits: str = Param('target', hint='The tag of what it hurts; it stops at everything else')
    time: float = Param(2.0, hint='Seconds until it is gone, should it meet nothing')

    def on_create(self):
        self.way = None
        self.age = 0.0
        self.turning = ''           # a weapon drawn in four positions, shown one after the other

    def fly(self, x, y, weapon, strength):
        """Said by who throws it: the direction, of length 1, and what it is."""
        self.way = (x * self.speed * CELL, y * self.speed * CELL)
        self.strength = strength
        self.picture = self.object.find_child('Picture')
        if weapon == 'arrow':
            self.picture.get_component('SpriteComponent').image = 'textures/things.atlas#arrow'
            self.picture.pose.rotation = math.degrees(math.atan2(y, x))
        elif weapon != 'fireball':
            self.turning = weapon

    def on_tick(self, dt):
        if not self.way:
            return
        self.object.rigidbody.set_linear_velocity(self.way[0], self.way[1])
        self.age += dt
        if self.turning:
            number = int(self.age * 16) % 4 + 1
            image = 'textures/things.atlas#' + self.turning + '-' + str(number)
            self.picture.get_component('SpriteComponent').image = image
        if self.age > self.time:
            genie.scene.destroy(self.object)

    def on_collide(self, other):
        if self.way:
            self.way = None         # only the first thing it meets
            if other.has_tag(self.hits):
                genie.send(other, 'hit', self.strength)     # which sounds as what it is
            else:
                sounds.play_at(self.object, 'wall')
            genie.scene.destroy(self.object)
