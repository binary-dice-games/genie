"""A chest: opens for a hero who touches it, and what is in it falls out in front."""
import genie
from genie import Behaviour, Param
import scripts.arcade.pickup as pickup

FRONT = 14                          # to the south


class Chest(Behaviour):
    iron: bool = Param(False)
    holds: str = Param('coins', hint='The name of a picture in textures/things.atlas, as for a Pickup')
    points: int = Param(50, hint='What that is worth')

    def on_start(self):
        self.open = False
        self.object.anim.image = 'textures/chests.atlas#' + ('chest-iron' if self.iron else 'chest')

    def on_collide(self, other):
        if not self.open and other.has_tag('hero'):
            self.open = True
            self.object.anim.playing = True
            self.object.audio.play()
            genie.publish('chest_opened')

    def on_animation_end(self, name):
        here = self.object.pose.position
        pickup.drop(here.x, here.y + FRONT, here.z, self.holds, self.points)
