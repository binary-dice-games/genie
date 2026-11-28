"""Audio demo: entering a zone (TriggerComponent) crossfades its music and
names it on the HUD; spatial loops (AudioSourceComponent) pan and fade with
the hero, who carries the AudioListenerComponent."""
import genie
from genie import Behaviour


class Zone(Behaviour):
    track: str = ''
    label: str = ''

    def on_enter(self, other):
        if not other.has_tag('player'):
            return
        genie.audio.crossfade_to(self.track, 0.7, 1500)
        z = genie.scene.find('ZoneName')
        if z:
            z.text.text = 'Zone: ' + self.label + '   (music crossfades)'
