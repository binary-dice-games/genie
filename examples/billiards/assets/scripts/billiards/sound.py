"""Plays the music of the scene and a sound for each event. Balls and buttons make
their own sounds, and the volumes are the engine's settings."""
import genie
from genie import Behaviour


class Sound(Behaviour):
    def on_start(self):
        music = 'menu' if self.object.name == 'MenuSound' else 'game'
        genie.audio.crossfade_to('audio/music/' + music + '.ogg', 0.5, 900)
        self.subscribe('shot_played', lambda e: self.play('cue', 0.15 + 0.85 * e['params']['strength']))
        self.subscribe('ball_pocketed', lambda e: self.play('pocket', 0.8))
        self.subscribe('foul', lambda e: self.play('foul', 0.8))
        self.subscribe('groups_decided', lambda e: self.play('chime', 0.8))
        self.subscribe('pocket_called', lambda e: self.play('chime', 0.6))
        self.subscribe('result_shown', lambda e: self.play('win', 1.0))

    def play(self, name, volume):
        source = self.object.get_component('AudioSourceComponent')
        source.sound_name = 'audio/sfx/' + name + '.wav'
        source.volume = volume
        source.play()
