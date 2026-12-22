"""Tilemap ambient occlusion demo (spec/60_tilemap_ambient_occlusion): a
room, pillars, a raised floor and a ramp of one tilemap, darkened where they
meet. T turns the effect on and off."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons


class AmbientOcclusion(Behaviour):

    def on_start(self):
        self.buttons = Buttons('Toggle')
        self.map = genie.scene.find('Dungeon').get_component('TilemapComponent')
        self.show()

    def show(self):
        state = 'on' if self.map.ambient_occlusion else 'off'
        genie.scene.find('Status').text.text = 'Ambient occlusion: ' + state + '   (T: switch)'

    def on_tick(self, dt):
        if self.buttons.pressed('Toggle'):
            self.map.ambient_occlusion = not self.map.ambient_occlusion
            self.show()
