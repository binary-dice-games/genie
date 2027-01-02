"""A lever: a hero who touches it opens a gate somewhere, for good."""
import genie
from genie import Behaviour, Param


class Lever(Behaviour):
    opens: str = Param('Gate1', hint='The name of a gate; several gates may have the same')

    def on_create(self):
        self.pulled = False

    def on_enter(self, other):
        if not self.pulled and other.has_tag('hero'):
            self.pulled = True
            self.object.anim.playing = True
            self.object.audio.play()
            genie.publish('lever_pulled', gate=self.opens)
