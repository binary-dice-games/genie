"""Throws the hero up when landed on."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Spring(Behaviour):
    speed: float = Param(367.0, hint='367 is 7 tiles high')

    def on_contact(self, contact):
        # The normal points out of the hero: down into the spring when landed on.
        if contact['other'].has_tag('hero') and contact['normal'].y > 0.5:
            level.hero.launch(self.speed)
            genie.publish('spring_used')
            self.start(self.jump())

    def jump(self):
        self.object.anim.animation = 'jump'
        yield genie.wait_seconds(7 / 20)
        self.object.anim.animation = ''             # the picture of its Sprite: pressed together
