"""Plays the music of the scene, and a sound for each event of the game. The buttons make
their own sounds, and the volumes are the engine's settings."""
import genie
from genie import Behaviour, Param


SOUNDS = {
    'hero_jumped': 'jump', 'hero_landed': 'land', 'hero_hurt': 'hurt', 'game_over': 'over',
    'enemy_stomped': 'stomp', 'enemy_charges': 'charge', 'tongue_shot': 'charge',
    'coin_taken': 'coin', 'star_found': 'star', 'checkpoint_reached': 'checkpoint', 'goal_reached': 'goal',
    'spring_used': 'spring', 'plank_broke': 'box_break', 'box_hit': 'box_hit', 'box_broke': 'box_break',
    'cannon_fired': 'cannon', 'crusher_slammed': 'slam',
}


class Sound(Behaviour):
    music: str = Param('meadow', options=['menu', 'meadow', 'factory'])

    def on_start(self):
        genie.audio.crossfade_to('audio/music/' + self.music + '.ogg', 0.5, 900)
        for channel in SOUNDS:
            self.subscribe(channel, self.on_event)

    def on_event(self, event):
        source = self.object.get_component('AudioSourceComponent')
        source.sound_name = 'audio/sfx/' + SOUNDS[event['channel']] + '.wav'
        source.play()
