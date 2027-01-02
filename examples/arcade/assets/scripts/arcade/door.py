"""A locked door: opens for a hero who touches it, if the party has a key."""
import genie
from genie import Behaviour


class Door(Behaviour):
    def on_create(self):
        self.open = False
        self.touching = []
        self.subscribe('keys_changed', lambda e: self.knock())     # somebody else may bring the key

    def on_collide(self, other):
        if other.has_tag('hero'):
            self.touching.append(other)
            self.knock()

    def on_collide_end(self, other):
        self.touching = [hero for hero in self.touching if hero != other]

    def knock(self):
        if self.touching and not self.open:
            genie.send(genie.scene.find('Level'), 'unlock', self.object)

    def swing(self):
        """Said by the level, which took a key for it."""
        self.open = True
        self.object.rigidbody.collides_with = 'None'
        self.object.get_component('NavBlockingComponent').blocking = False
        self.object.get_component('OccluderComponent').enabled = False
        self.object.anim.playing = True
        self.object.audio.play()
        genie.publish('door_opened')
