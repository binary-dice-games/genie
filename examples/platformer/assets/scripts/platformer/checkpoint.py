"""The white flag: once touched, the hero comes back here."""
import genie
from genie import Behaviour
import scripts.platformer.level as level


class Checkpoint(Behaviour):
    def on_create(self):
        self.reached = False

    def on_enter(self, other):
        if self.reached or not other.has_tag('hero'):
            return
        self.reached = True
        p = self.object.pose.position
        level.now.checkpoint = (p.x, p.z)
        genie.publish('checkpoint_reached')
        self.start(self.unfurl())

    def unfurl(self):
        self.object.anim.image = 'textures/flags.atlas#checkpoint'
        self.object.anim.animation = 'unfurl'
        yield genie.wait_seconds(7 / 20)
        self.object.anim.animation = 'wave'
