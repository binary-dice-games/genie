"""A building: monsters come out of it until it is destroyed."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data

CELL = 16


class Building(Behaviour):
    kind: str = Param('hut', hint='One of data.BUILDINGS')
    every: float = Param(3.0, hint='Seconds between two monsters')
    limit: int = Param(4, hint='So many of its monsters live at once; 2 more for each player after the first')
    far: float = Param(20.0, 'Rests At', hint='Cells to the nearest hero')

    def on_create(self):
        self.born = []
        self.wait = 1.0
        self.flash = 0.0

    def on_start(self):
        self.numbers = data.BUILDINGS[self.kind]
        self.health = self.numbers['health']
        self.show()

    def show(self):
        part = self.health / self.numbers['health']
        if part > 0.67:
            stage = ''
        elif part > 0.34:
            stage = '-cracked'
        else:
            stage = '-broken' if part > 0 else '-heap'
        self.object.get_component('SpriteComponent').image = 'textures/buildings.atlas#' + self.kind + stage

    def on_tick(self, dt):
        if self.flash > 0:
            self.flash -= dt
            if self.flash <= 0:
                self.object.get_component('SpriteComponent').shader_params.flash = [0.0]
        if self.health <= 0:
            return
        self.wait -= dt
        if self.wait <= 0:
            self.wait = self.every
            self.send_out()

    def send_out(self):
        heroes = genie.scene.find_by_tag('hero')
        here = self.object.pose.position
        near = [h for h in heroes if math.sqrt((h.pose.position.x - here.x) ** 2 + (h.pose.position.y - here.y) ** 2)
                < self.far * CELL]
        self.born = [monster for monster in self.born if monster and monster.has_tag('target')]
        if not near or len(self.born) >= self.limit + 2 * (len(heroes) - 1):
            return
        monster = genie.scene.instantiate('prefabs/monster.prefab', name=self.numbers['makes'], layer='World')
        monster.pose.set_position(here.x, here.y + CELL + 6, here.z)        # in front of the door
        genie.send(monster, 'become', self.numbers['makes'], True)
        self.born.append(monster)

    def hit(self, strength):
        """A weapon hits it."""
        if self.health <= 0:
            return
        self.health = max(0, self.health - strength)
        self.flash = 0.08
        self.object.get_component('SpriteComponent').shader_params.flash = [0.6]
        self.show()
        if self.health == 0:        # a heap one walks over: it stops no body, no path, no light and no sight
            self.object.tags = ''
            self.object.rigidbody.collides_with = 'None'
            self.object.get_component('NavBlockingComponent').blocking = False
            self.object.get_component('OccluderComponent').enabled = False
            genie.publish('building_destroyed', kind=self.kind)
