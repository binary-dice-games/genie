"""Tilemap demos tour (spec/30_tilemaps): Tab or N (Next) opens the next
tilemap demo -- orthogonal village, side-view ramps, isometric view, wall
shadows."""
import genie
from genie import Behaviour, Param
from scripts.common.demo import Buttons


class TileTour(Behaviour):
    next_scene: str = Param('scenes/tilemap.scene', 'Next Scene',
                            hint='Scene file loaded by the Next action.')

    def on_start(self):
        self.buttons = Buttons('Next')

    def on_tick(self, dt):
        if self.buttons.pressed('Next'):
            genie.scene.load(self.next_scene)
