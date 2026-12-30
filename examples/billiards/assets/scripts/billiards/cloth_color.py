"""Paints the cloth in the color of the settings, at once when it is changed."""
import genie
from genie import Behaviour

COLORS = {
    'green': [0.12, 0.48, 0.30, 1.0],
    'blue': [0.13, 0.40, 0.66, 1.0],
    'red': [0.62, 0.17, 0.19, 1.0],
    'grey': [0.40, 0.44, 0.48, 1.0],
}


def chosen():
    name = genie.settings.get('billiards.cloth', 'green')
    return name if name in COLORS else 'green'


class ClothColor(Behaviour):
    def on_start(self):
        self.subscribe('cloth_chosen', lambda e: self.paint())
        self.paint()

    def paint(self):
        self.object.get_component('SpriteComponent').color = COLORS[chosen()]
