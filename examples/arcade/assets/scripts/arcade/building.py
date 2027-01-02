"""A building: monsters come out of it until it is destroyed."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.pickup as pickup
import scripts.arcade.sounds as sounds

CELL = 16


class Building(Behaviour):
    kind: str = Param('hut', hint='One of data.BUILDINGS')
    strain: str = Param('common', options=['young', 'common', 'cave', 'fire', 'giant'],
                        hint='Of the monsters it makes')
    every: float = Param(0.0, hint='Seconds until the next monsters; 0: as in data.BUILDINGS')
    limit: int = Param(0, hint='Of its monsters, 2 more for each further player; 0: as in data.BUILDINGS')
    far: float = Param(20.0, 'Rests At', hint='Cells to the nearest hero')

    def on_create(self):
        self.born = []
        self.wait = 1.0
        self.flash = 0.0

    def on_start(self):
        self.numbers = data.BUILDINGS[self.kind]
        self.whole = self.health = data.STRAINS[self.strain]['building']
        data.dye(self.object.get_component('SpriteComponent'), self.strain, True)
        self.light = None
        if self.numbers.get('light'):
            self.light = genie.scene.instantiate('prefabs/ember.prefab', parent=self.object)
        self.show()

    def show(self):
        part = self.health / self.whole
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
            self.wait = self.every or self.numbers['every']
            self.send_out()

    def send_out(self):
        heroes = genie.scene.find_by_tag('hero')
        here = self.object.pose.position
        near = [h for h in heroes if math.sqrt((h.pose.position.x - here.x) ** 2 + (h.pose.position.y - here.y) ** 2)
                < self.far * CELL]
        self.born = [monster for monster in self.born if monster and monster.has_tag('target')]
        if not near or not self.door_is_free():
            return
        room = min((self.limit or self.numbers['limit']) + 2 * (len(heroes) - 1) - len(self.born),
                   data.MOST - len(genie.scene.find_by_tag('monster')))
        body = 5 * data.STRAINS[self.strain]['size']
        pack = self.numbers['pack']
        for i in range(min(pack, room)):
            monster = genie.scene.instantiate('prefabs/monster.prefab', name=self.numbers['makes'], layer='World')
            aside = (i - (pack - 1) / 2) * 2 * body
            monster.pose.set_position(here.x + aside, here.y + CELL + 1 + body, here.z)     # in front of the door
            genie.send(monster, 'become', self.numbers['makes'], self.strain, True, self.far)
            self.born.append(monster)

    def door_is_free(self):
        here = self.object.pose.position
        for monster in self.born:
            there = monster.pose.position
            if abs(there.x - here.x) < CELL and abs(there.y - here.y) < 2 * CELL:
                return False
        return True

    def hit(self, strength):
        """A weapon hits it."""
        if self.health <= 0:
            return
        self.health = max(0, self.health - strength)
        self.flash = 0.08
        self.object.get_component('SpriteComponent').shader_params.flash = [0.6]
        self.show()
        sounds.play_at(self.object, 'stone' if self.health else 'crash')
        if self.health == 0:        # a heap one walks over: it stops no body, no path, no light and no sight
            self.object.tags = ''
            self.object.rigidbody.collides_with = 'None'
            self.object.get_component('NavBlockingComponent').blocking = False
            self.object.get_component('OccluderComponent').enabled = False
            if self.light:
                genie.scene.destroy(self.light)
            here = self.object.pose.position
            points = self.numbers['points'] * self.whole // 10      # 100, 200 or 300
            pickup.drop(here.x - 8, here.y + CELL, here.z, 'treasure', points)
            pickup.drop(here.x + 8, here.y + CELL, here.z, 'spare-torch')
            genie.publish('building_destroyed')
            genie.publish('shake', x=here.x, y=here.y)
