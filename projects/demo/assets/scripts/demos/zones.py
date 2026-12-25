"""Audio demo: entering a zone (TriggerComponent) crossfades its music and
names it on the HUD; spatial loops (AudioSourceComponent) pan and fade with
the hero, who carries the AudioListenerComponent."""
import genie
from genie import Behaviour, Param


class Zone(Behaviour):
    track: str = Param('', 'Track', hint='Music file, such as audio/music/village.wav.')
    label: str = Param('', 'Label', hint='Zone name shown on the HUD.')

    def on_enter(self, other):
        if not other.has_tag('player'):
            return
        genie.audio.crossfade_to(self.track, 0.7, 1500)
        z = genie.scene.find('ZoneName')
        if z:
            z.text.text = 'Zone: ' + self.label + '   (music crossfades)'
