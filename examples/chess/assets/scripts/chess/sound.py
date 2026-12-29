"""Plays the music of the scene and a sound for each event. Buttons make their
own sounds (UiButtonComponent), and the volumes are the engine's settings."""
import genie
from genie import Behaviour
import scripts.chess.session as session
import scripts.chess.table as table


class Sound(Behaviour):
    def on_start(self):
        music = 'menu' if self.object.name == 'MenuSound' else 'game'
        genie.audio.crossfade_to('audio/music/' + music + '.ogg', 0.5, 900)
        self.subscribe('piece_selected', lambda e: self.play('select'))
        self.subscribe('move_played', self.on_move)
        self.subscribe('game_over', self.on_game_over)
        self.subscribe('peer_joined', lambda e: self.play('join'))
        self.subscribe('peer_left', lambda e: self.play('leave'))

    def play(self, name):
        source = self.object.get_component('AudioSourceComponent')
        source.sound_name = 'audio/sfx/' + name + '.wav'
        source.play()

    def on_move(self, event):
        written, name = table.game.notation[-1], event['params']['move']
        if table.game.position.in_check():
            self.play('check')
        elif len(name) == 5:
            self.play('promote')
        elif written.startswith('O'):
            self.play('castle')
        elif event['params']['captured']:
            self.play('capture')
        else:
            self.play('move')

    def on_game_over(self, event):
        self.start(self.fanfare('win' if table.result[0] else 'draw'))

    def fanfare(self, name):
        yield genie.wait_seconds(1.2)       # with the result screen
        self.play(name)
