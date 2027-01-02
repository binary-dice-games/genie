"""Something on the floor for a hero who touches it and has a use for it: placed in a level, or dropped."""
import math
import genie
from genie import Behaviour, Param


def drop(x, y, z, kind, points=0, goes=0.0):
    """Puts something on the floor. It is worth points, and gone after so many seconds, or stays if 0."""
    made = genie.scene.instantiate('prefabs/pickup.prefab', name=kind, layer='World')
    made.pose.set_position(x, y, z)
    genie.send(made, 'become', kind, points, goes)

RISES = 0.4                         # seconds: who takes it, and the others, see what it was


class Pickup(Behaviour):
    kind: str = Param('key', hint='What it is; the picture in textures/things.atlas has the same name')
    points: int = Param(0, hint='For who takes it')
    goes: float = Param(0.0, 'Gone After', hint='Seconds; 0: it stays')

    def on_start(self):
        self.taken = False
        self.touching = []
        self.turn = 0
        self.rising = 0.0
        self.age = 0.0
        self.picture = self.object.find_child('Picture')
        self.become(self.kind, self.points, self.goes)

    def become(self, kind, points, goes):
        """Said by who drops it."""
        self.kind, self.points, self.goes = kind, points, goes
        self.picture.get_component('SpriteComponent').image = 'textures/things.atlas#' + kind

    def on_tick(self, dt):
        if self.taken:
            self.rising += dt
            self.picture.pose.set_position(0.0, 0.0, 4 + 40 * self.rising)
            if self.rising > RISES:
                genie.scene.destroy(self.object)
            return
        if self.touching:           # one after the other: only one can have it
            self.turn += 1
            genie.send(self.touching[self.turn % len(self.touching)], 'offer', self.kind, self.points, self.object)
        # It floats, by one pixel.
        self.picture.pose.set_position(0.0, 0.0, 3 + math.sin(genie.time.time * 4))
        if self.goes > 0:
            self.age += dt
            left = self.goes - self.age
            self.picture.visible = left > 3 or left % 0.3 > 0.15        # it blinks at the end
            if left <= 0:
                genie.scene.destroy(self.object)

    def on_enter(self, other):
        if other.has_tag('hero'):
            self.touching.append(other)
        elif self.kind == 'food' and not self.taken:    # a weapon
            genie.publish('food_destroyed')
            genie.scene.destroy(self.object)

    def on_exit(self, other):
        self.touching = [hero for hero in self.touching if hero != other]

    def rise(self):
        """Said by the hero who takes it."""
        self.taken = True
        self.picture.visible = True
