"""Shared demo behaviour, on every demo scene's camera: Back (Esc) returns
to the hub, Help (H) toggles the help text. Also the Buttons helper
(press edges from genie.input), used by the other demo scripts."""
import genie
from genie import Behaviour, Param


class Buttons:
    """Edge detection over genie.input.action_pressed()."""

    def __init__(self, *names):
        self.prev = {}
        for n in names:
            self.prev[n] = True  # ignore a button still held from the last scene

    def pressed(self, name):
        """True on the frame `name` goes down."""
        now = bool(genie.input.action_pressed(name))
        was = self.prev.get(name, True)
        self.prev[name] = now
        return now and not was


class Demo(Behaviour):
    hub: str = Param('scenes/hub.scene', 'Hub Scene', hint='Scene file loaded by the Back action.')
    help_object: str = Param('Help', 'Help Object',
                             hint='Name of the object the Help action shows and hides.')

    def on_start(self):
        self.buttons = Buttons('Back', 'Help')

    def on_tick(self, dt):
        if self.buttons.pressed('Back'):
            genie.audio.play_music('audio/music/title.wav', 0.7, 400)
            genie.scene.load(self.hub)
        if self.buttons.pressed('Help'):
            h = genie.scene.find(self.help_object)
            if h:
                t = h.text
                t.color = [1.0, 1.0, 1.0, 0.0 if t.color[3] > 0.5 else 1.0]
