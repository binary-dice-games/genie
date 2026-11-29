"""Tilemap demo (spec/29_tilemaps): shows the ground tile under the hero
(its "footstep" property) and repaints the cell under the hero with
water/grass on Space, through the same auto-tiling the editor uses."""
import genie
from genie import Behaviour
from scripts.common.demo import Buttons

GROUP_GRASS = 1
GROUP_WATER = 4


class TilesDemo(Behaviour):
    def on_start(self):
        self.buttons = Buttons('Action')
        self.ground = genie.scene.find('Ground Tiles')
        self.hero = genie.scene.find('Hero')
        self.status = genie.scene.find('Status')

    def on_tick(self, dt):
        if not (self.ground and self.hero):
            return
        tiles = self.ground.tilemap
        p = self.hero.pose.position
        cell = tiles.world_to_cell(p.x, p.y)
        step = tiles.tile_property(cell[0], cell[1], 'footstep')
        if self.status:
            self.status.text.text = 'Tile ' + str(cell[0]) + ',' + str(cell[1]) + ': ' + str(step) + \
                '   Space: dig a pond / fill it'
        if self.buttons.pressed('Action'):
            group = GROUP_GRASS if tiles.tile_property(cell[0], cell[1], 'collision') == 'Full' else GROUP_WATER
            tiles.paint_group([cell[0] + 1, cell[1]], group)
