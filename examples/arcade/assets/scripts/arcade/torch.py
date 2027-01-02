"""A torch on a wall. A cold one burns from the moment a hero touches it."""
import math
import random
import genie
from genie import Behaviour, Param


class Torch(Behaviour):
    lit: bool = Param(True, hint='Off: cold until a hero comes close')
    brightness: float = Param(1.0, hint='Intensity of its light at its brightest')
    flicker: float = Param(0.08, hint='How far it dims now and then; the reach never does')

    def on_create(self):
        self.subscribe('torches_out', self.on_out)

    def on_out(self, event):
        self.lit = False
        self.show()

    def on_start(self):
        self.moment = random.random() * 10      # no two flicker together
        self.glow = self.object.find_child('Glow').light
        self.show()

    def show(self):
        self.glow.intensity = self.brightness if self.lit else 0.0
        self.object.find_child('Flame').visible = self.lit
        if self.lit:
            self.start(self.crackle())
        else:
            self.object.audio.stop()

    def crackle(self):
        """Each torch begins at another moment, or all would sound like one."""
        yield genie.wait_seconds(self.moment / 3)
        if self.lit:
            self.object.audio.play()

    def on_enter(self, other):
        if not self.lit and other.has_tag('hero'):
            self.lit = True
            self.show()

    def on_tick(self, dt):
        if self.lit:
            t = genie.time.time + self.moment
            wave = (math.sin(t * 11) + math.sin(t * 17.3) + math.sin(t * 5.1)) / 3
            self.glow.intensity = self.brightness * (1 - self.flicker * (1 - wave))
