"""Something on the floor for the hero who touches it."""
import math
import genie
from genie import Behaviour, Param


class Pickup(Behaviour):
    kind: str = Param('key', hint='What it is; the picture in textures/things.atlas has the same name')

    def on_start(self):
        self.taken = False
        self.picture = self.object.find_child('Picture')
        self.picture.get_component('SpriteComponent').image = 'textures/things.atlas#' + self.kind

    def on_tick(self, dt):          # it floats, by one pixel
        self.picture.pose.set_position(0.0, 0.0, 3 + math.sin(genie.time.time * 4))

    def on_enter(self, other):
        if not self.taken and other.has_tag('hero'):
            self.taken = True       # two heroes may touch it in the same moment
            genie.publish('picked_up', kind=self.kind)
            genie.scene.destroy(self.object)
