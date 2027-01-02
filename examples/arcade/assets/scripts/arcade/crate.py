"""A crate or a pot: breaks at the first weapon that hits it. Some hold something."""
import genie
from genie import Behaviour, Param
import scripts.arcade.pickup as pickup


class Crate(Behaviour):
    kind: str = Param('crate', options=['crate', 'pot'])
    holds: str = Param('', hint='The name of a picture in textures/things.atlas, as for a Pickup; empty: nothing')
    points: int = Param(0, hint='What that is worth')

    def on_start(self):
        self.object.audio.sound_name = 'audio/sfx/' + self.kind + '.wav'
        self.object.get_component('SpriteComponent').image = 'textures/things.atlas#' + self.kind

    def hit(self, strength):
        """A weapon hits it."""
        if not self.object.has_tag('target'):
            return
        self.object.tags = ''
        self.object.rigidbody.collides_with = 'None'
        self.object.get_component('NavBlockingComponent').blocking = False
        self.object.get_component('SpriteComponent').image = (
            'textures/things.atlas#' + ('wreck-1' if self.kind == 'crate' else 'shards'))
        if self.holds:
            here = self.object.pose.position
            pickup.drop(here.x, here.y, here.z, self.holds, self.points)
        self.object.audio.play()
        genie.publish('crate_broken')
