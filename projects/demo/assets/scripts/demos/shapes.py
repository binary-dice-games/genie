"""Shapes demo: a trigger, a patch of mud and two ways, each drawn in the
Scene view with its component's gizmo. What moves, moves without a script."""
import genie
from genie import Behaviour


class Ward(Behaviour):
    """On a trigger with a concave polygon: the hero between its arms is not
    inside."""

    def on_enter(self, other):
        if other.has_tag('player'):
            self.say('Inside the ward', 260.0)

    def on_exit(self, other):
        if other.has_tag('player'):
            self.say('Outside', 90.0)

    def say(self, text, sparkles):
        self.object.particles.spawn_rate = sparkles
        status = genie.scene.find('Status')
        if status:
            status.text.text = text


class Guard(Behaviour):
    """Stands while its path waits at an end."""

    def on_path_end(self):
        self.object.anim.animation = 'idle'
        self.start(self.go_on())

    def go_on(self):
        yield genie.wait_seconds(self.object.path.wait)
        self.object.anim.animation = 'walk'
