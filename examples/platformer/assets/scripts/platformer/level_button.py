"""A button of the level selection: starts its level, and shows what was reached there."""
import genie
from genie import Behaviour, Param
import scripts.platformer.progress as progress


class LevelButton(Behaviour):
    level: int = Param(1, 'Level Number', hint='1 to 9')

    def on_start(self):
        best = progress.result(self.level)
        for child in self.object.children:
            if child.name == 'Done':
                child.get_component('SpriteComponent').color = [1.0, 1.0, 1.0, 1.0 if best['done'] else 0.0]
            elif child.name.startswith('Star'):
                found = int(child.name[4:]) <= best['stars']
                child.get_component('SpriteComponent').color = [1.0, 0.8, 0.2, 1.0] if found else [0.1, 0.1, 0.2, 0.5]

    def on_ui_click(self, event):
        genie.scene.load(progress.scene_of(self.level))
