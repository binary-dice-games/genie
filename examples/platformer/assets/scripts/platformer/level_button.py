"""A button of the level selection: starts its level, and shows what was reached in it."""
import genie
from genie import Behaviour, Param
import scripts.platformer.progress as progress

GOLD = [1.0, 0.8, 0.2, 1.0]
DARK = [0.1, 0.1, 0.2, 0.5]


class LevelButton(Behaviour):
    level: int = Param(1, 'Level Number', hint='1 to 9')

    def on_start(self):
        best = progress.result(self.level)
        self.object.find_child('Done').visible = best['done']
        for i in range(progress.STARS):
            star = self.object.find_child('Star' + str(i + 1))
            star.get_component('SpriteComponent').color = GOLD if i < best['stars'] else DARK

    def on_ui_click(self, event):
        genie.scene.load(progress.scene_of(self.level))
