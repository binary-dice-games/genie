"""The bar at the left: how far the cue is drawn back."""
import genie
from genie import Behaviour, vec2
import scripts.billiards.table as table

HEIGHT = 352.0                  # of the full bar


class Strength(Behaviour):
    def on_start(self):
        self.shown = None
        self.fill = genie.scene.find('StrengthFill')

    def on_late_tick(self, dt):
        pull = table.pull if table.state in ('pulling', 'striking') else 0.0
        if pull == self.shown:
            return
        self.shown = pull
        rect = self.fill.get_component('UiRectComponent')
        rect.offset_min = vec2(rect.offset_min.x, -4.0 - HEIGHT * pull)
        # Green, then gold, then red.
        red, green = min(1.0, 0.35 + pull * 1.3), min(0.85, 1.7 - pull * 1.5)
        self.fill.get_component('SpriteComponent').color = [red, green, 0.25, 1.0 if pull > 0.03 else 0.0]

