"""Triggers demo: pressure plates open their door; pickups add to the
score; both through TriggerComponent on_enter/on_exit."""
import genie
from genie import Behaviour, Param


class Plate(Behaviour):
    door: str = Param('Door', 'Door Object', hint='Name of the door this plate opens.')

    def on_enter(self, other):
        if not other.has_tag('player'):
            return
        self.object.anim.animation = 'press'
        self.object.anim.playing = True
        d = genie.scene.find(self.door)
        if d and d.get_component('RigidbodyComponent'):
            d.remove_component('RigidbodyComponent')
            d.anim.animation = 'open'
            d.anim.playing = True
            snd = self.object.get_component('AudioSourceComponent')
            if snd:
                snd.play()
            say('The ' + self.door.lower() + ' opens.')

    def on_exit(self, other):
        if other.has_tag('player'):
            say('')


class Pickup(Behaviour):
    value: int = Param(1, 'Value', hint='Points added to the score.')

    def on_enter(self, other):
        if not other.has_tag('player'):
            return
        score = genie.scene.find('Score')
        if score:
            # pocketpy's int() rejects surrounding whitespace.
            n = int(score.text.text.split(':')[1].strip()) + self.value
            score.text.text = 'Gems: ' + str(n)
        snd = genie.scene.find('PickupSound')
        if snd:
            snd.audio.play()
        genie.scene.destroy(self.object)


def say(text):
    s = genie.scene.find('Status')
    if s:
        s.text.text = text
