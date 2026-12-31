"""A button of the level selection: starts its level."""
import genie
from genie import Behaviour, Param
import scripts.platformer.progress as progress


class LevelButton(Behaviour):
    level: int = Param(1, 'Level Number', hint='1 to 9')

    def on_ui_click(self, event):
        genie.scene.load(progress.scene_of(self.level))
