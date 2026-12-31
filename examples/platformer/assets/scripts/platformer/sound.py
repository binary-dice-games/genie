"""Plays the music of the scene, and a sound for each event of the game. The buttons make
their own sounds, and the volumes are the engine's settings."""
import genie
from genie import Behaviour, Param


class Sound(Behaviour):
    music: str = Param('meadow', options=['menu', 'meadow', 'factory'])

    def on_start(self):
        genie.audio.crossfade_to('audio/music/' + self.music + '.ogg', 0.5, 900)
        self.subscribe('hero_jumped', lambda e: self.play('jump'))
        self.subscribe('hero_landed', lambda e: self.play('land'))
        self.subscribe('hero_hurt', lambda e: self.play('hurt'))
        self.subscribe('enemy_stomped', lambda e: self.play('stomp'))
        self.subscribe('enemy_charges', lambda e: self.play('charge'))
        self.subscribe('tongue_shot', lambda e: self.play('charge'))
        self.subscribe('coin_taken', lambda e: self.play('coin'))
        self.subscribe('star_found', lambda e: self.play('star'))
        self.subscribe('checkpoint_reached', lambda e: self.play('checkpoint'))
        self.subscribe('goal_reached', lambda e: self.play('goal'))
        self.subscribe('game_over', lambda e: self.play('over'))
        self.subscribe('spring_used', lambda e: self.play('spring'))
        self.subscribe('plank_broke', lambda e: self.play('box_break'))
        self.subscribe('box_hit', lambda e: self.play('box_hit'))
        self.subscribe('box_broke', lambda e: self.play('box_break'))
        self.subscribe('cannon_fired', lambda e: self.play('cannon'))
        self.subscribe('crusher_slammed', lambda e: self.play('slam'))

    def play(self, name):
        source = self.object.get_component('AudioSourceComponent')
        source.sound_name = 'audio/sfx/' + name + '.wav'
        source.play()
