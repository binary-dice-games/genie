"""The music of a scene, and what is heard when a run ends. It plays on while the next scene has the same."""
import genie
from genie import Behaviour, Param
import scripts.arcade.run as run


class Music(Behaviour):
    music: str = Param('cellars', options=['title', 'cellars'])

    def on_start(self):
        self.subscribe('level_result', self.on_result)
        self.play(self.music)

    def on_result(self, event):
        if event['params']['last']:
            self.play('won' if event['params']['won'] else 'over', False)

    def play(self, name, repeats=True):
        if run.music != name:
            run.music = name
            genie.audio.crossfade_to('audio/music/' + name + '.ogg', 0.6, 900, repeats)
