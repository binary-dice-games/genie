"""A Tesla coil: harmless while it charges, harmful while it flashes."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Coil(Behaviour):
    rest: float = Param(2.0, hint='Seconds without a flash')
    flash: float = Param(1.0, hint='Seconds of flashing')
    delay: float = Param(0.0, hint='Seconds before the first rest, to alternate two of them')

    def on_start(self):
        self.object.trigger.collides_with = 'None'
        self.start(self.work())

    def work(self):
        yield genie.wait_seconds(self.delay)
        while True:
            self.object.anim.playing = False
            self.object.get_component('SpriteComponent').image = 'textures/traps.atlas#coil_flash_01'
            yield genie.wait_seconds(self.rest)
            self.object.anim.playing = True
            yield genie.wait_seconds(0.12)          # the first small sparks are a warning
            self.object.trigger.collides_with = 'Hero'
            genie.publish('coil_flashed', x=self.object.pose.position.x)
            yield genie.wait_seconds(self.flash)
            self.object.trigger.collides_with = 'None'

    def on_enter(self, other):
        if other.has_tag('hero'):
            level.hero.hurt()
