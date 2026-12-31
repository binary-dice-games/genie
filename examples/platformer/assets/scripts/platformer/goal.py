"""The flag with the cup: reaching it finishes the level."""
import genie
from genie import Behaviour
import scripts.platformer.level as level


class Goal(Behaviour):
    def on_enter(self, other):
        if other.has_tag('hero') and not level.now.over:
            level.now.finish()
            self.start(self.unfurl())

    def unfurl(self):
        p = self.object.pose.position
        confetti = genie.scene.instantiate('prefabs/confetti.prefab', layer='World')
        confetti.pose.set_position(p.x, p.y, p.z + 40)
        self.object.anim.image = 'textures/flags.atlas#goal'
        self.object.anim.animation = 'unfurl'
        yield genie.wait_seconds(7 / 20)
        self.object.anim.animation = 'wave'
