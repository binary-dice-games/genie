"""Spikes in the floor: two seconds in, two seconds out. They hurt whoever is there, hero or monster."""
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data


class Spikes(Behaviour):
    late: float = Param(0.0, hint='Seconds after the others; spikes with the same number move together')

    def on_create(self):
        self.above = []             # who stands on them
        self.out = False

    def on_tick(self, dt):
        every = data.SPIKES['every']
        out = (genie.time.time - self.late) % (2 * every) > every
        if out != self.out:
            self.out = out
            anim = self.object.anim
            if out:
                self.object.audio.play()
                anim.animation = 'rise'
                anim.playing = True
                for one in self.above:
                    self.hurt(one)
            else:
                anim.animation = ''     # the picture itself: holes

    def on_enter(self, other):
        self.above.append(other)
        if self.out:
            self.hurt(other)

    def on_exit(self, other):
        self.above = [one for one in self.above if one != other]

    def hurt(self, one):
        if one and (one.has_tag('hero') or one.has_tag('monster')):
            genie.send(one, 'hit', data.SPIKES['strength'])
