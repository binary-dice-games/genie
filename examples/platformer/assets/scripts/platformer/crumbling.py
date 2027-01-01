"""A plank that breaks a moment after the hero stepped on it, and comes back."""
import genie
from genie import Behaviour, Param


class Crumbling(Behaviour):
    holds: float = Param(0.5, hint='Seconds until it breaks')
    gone: float = Param(3.0, hint='Seconds until it is back')

    def on_create(self):
        self.breaking = False

    def on_contact(self, contact):
        if contact['other'].has_tag('hero') and contact['normal'].y > 0.5 and not self.breaking:
            self.breaking = True
            self.start(self.crumble())

    def crumble(self):
        home = self.object.get_component('SpriteComponent')
        waited = 0.0
        while waited < self.holds:                  # trembles
            home.pivot = genie.vec2(0.5 + (0.02 if int(waited * 30) % 2 else -0.02), 0.5)
            waited += genie.time.dt
            yield genie.next_frame()
        self.object.rigidbody.collides_with = 'None'
        genie.publish('plank_broke')
        home.pivot = genie.vec2(0.5, 0.5)
        self.object.anim.animation = 'break'
        yield genie.wait_seconds(7 / 20)
        home.color = [1.0, 1.0, 1.0, 0.0]
        yield genie.wait_seconds(self.gone)
        self.object.rigidbody.collides_with = ''
        self.object.anim.animation = ''             # the picture of its Sprite again: whole
        home.color = [1.0, 1.0, 1.0, 1.0]
        self.breaking = False
