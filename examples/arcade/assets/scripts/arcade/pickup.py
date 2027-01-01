"""Something on the floor for the hero who touches it: placed in a level, or dropped."""
import math
import genie
from genie import Behaviour, Param


def drop(x, y, z, kind, points=0, goes=0.0):
    """Puts something on the floor. It is worth points, and gone after so many seconds, or stays if 0."""
    made = genie.scene.instantiate('prefabs/pickup.prefab', name=kind, layer='World')
    made.pose.set_position(x, y, z)
    genie.send(made, 'become', kind, points, goes)


class Pickup(Behaviour):
    kind: str = Param('key', hint='What it is; the picture in textures/things.atlas has the same name')
    points: int = Param(0, hint='For who takes it')
    goes: float = Param(0.0, 'Gone After', hint='Seconds; 0: it stays')

    def on_start(self):
        self.taken = False
        self.age = 0.0
        self.picture = self.object.find_child('Picture')
        self.become(self.kind, self.points, self.goes)

    def become(self, kind, points, goes):
        """Said by who drops it."""
        self.kind, self.points, self.goes = kind, points, goes
        self.picture.get_component('SpriteComponent').image = 'textures/things.atlas#' + kind

    def on_tick(self, dt):          # it floats, by one pixel
        self.picture.pose.set_position(0.0, 0.0, 3 + math.sin(genie.time.time * 4))
        if self.goes > 0:
            self.age += dt
            left = self.goes - self.age
            self.picture.visible = left > 3 or left % 0.3 > 0.15        # it blinks at the end
            if left <= 0:
                self.taken = True
                genie.scene.destroy(self.object)

    def on_enter(self, other):
        if not self.taken and other.has_tag('hero'):
            self.taken = True       # two heroes may touch it in the same moment
            genie.send(other, 'take', self.kind, self.points)
            genie.scene.destroy(self.object)
