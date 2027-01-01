"""A hero: walks and throws as its player wants. Every hero has this script; `player` tells them apart."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data

CELL = 16
DIAGONAL = 0.7071


class Hero(Behaviour):
    player: int = Param(1, hint='The local player who moves it')
    kind: str = Param('knight', hint='One of data.HEROES')
    pause: float = Param(0.25, 'Time Between Throws', hint='Seconds')
    brightness: float = Param(0.9, hint='Intensity of its lamp; heroes close together share it')
    safe_time: float = Param(0.5, hint='Seconds nobody can hurt it after a hit')

    def on_create(self):
        self.health = 100
        self.aim = (0, 1)           # where it looks: one of eight directions, as a step in cells
        self.flying = []            # its weapons in the air
        self.wait = 0.0             # until the next throw
        self.safe = 0.0
        self.armed = False          # the press that joined the game does not throw

    def on_start(self):
        self.lamp = self.object.find_child('Lamp').light
        self.become(self.player, self.kind)

    def become(self, player, kind):
        """Said by who makes the hero."""
        self.player = player
        self.kind = kind
        self.numbers = data.HEROES[kind]
        self.object.anim.image = 'textures/' + kind + '.atlas#' + kind
        self.show('idle')
        self.tell()

    def tell(self):
        genie.publish('hero_health', player=self.player, kind=self.kind, health=self.health)

    def show(self, animation, loop=True):
        anim = self.object.anim
        if anim.animation != animation or not loop:
            anim.animation = animation
            anim.loop = loop
            anim.playing = True

    def on_tick(self, dt):
        if self.health <= 0:
            return
        self.wait -= dt
        if self.safe > 0:
            self.safe -= dt
            self.object.get_component('SpriteComponent').shader_params.flash = [1.0 if self.safe % 0.2 > 0.1 else 0.0]

        self.shine()
        move = genie.input.action_value2d('Move', self.player)
        x, y = move.x, move.y
        length = math.sqrt(x * x + y * y)
        if length > 1:              # two keys at once are not faster than one
            x, y = x / length, y / length
        speed = self.numbers['speed'] * CELL
        self.object.rigidbody.set_linear_velocity(x * speed, y * speed)
        if length > 0:
            self.object.pose.face(x, y)
            turn = round(math.atan2(y, x) / (math.pi / 4)) * (math.pi / 4)
            self.aim = (round(math.cos(turn)), round(math.sin(turn)))

        if not genie.input.action_pressed('Throw', self.player):
            self.armed = True
        elif self.armed and self.wait <= 0:
            self.throw()
        if self.wait <= 0:
            self.show('walk' if length > 0 else 'idle')

    def shine(self):
        here, lamps = self.object.pose.position, 0.0
        for hero in genie.scene.find_by_tag('hero'):        # itself too
            there = hero.pose.position
            away = math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2)
            lamps += max(0.0, 1 - away / self.lamp.range)
        self.lamp.intensity = self.brightness / max(1.0, lamps)

    def throw(self):
        self.flying = [shot for shot in self.flying if shot]
        if len(self.flying) >= self.numbers['air']:
            return
        part = DIAGONAL if self.aim[0] and self.aim[1] else 1.0
        x, y = self.aim[0] * part, self.aim[1] * part
        here = self.object.pose.position
        weapon = self.numbers['weapon']
        prefab = 'prefabs/fireball.prefab' if weapon == 'fireball' else 'prefabs/shot.prefab'
        shot = genie.scene.instantiate(prefab, name='Shot' + str(self.player), layer='World')
        shot.pose.set_position(here.x + x * 6, here.y + y * 6, here.z)
        genie.send(shot, 'fly', x, y, weapon, self.numbers['strength'])
        self.flying.append(shot)
        self.wait = self.pause
        self.show('attack', loop=False)

    # ── Health ───────────────────────────────────────────────────────────────

    def hit(self, strength):
        """Something hits it, with a strength its armor makes smaller."""
        if self.health <= 0 or self.safe > 0:
            return
        self.health = max(0, self.health - max(1, strength - self.numbers['armor']))
        self.safe = self.safe_time
        self.tell()
        if self.health == 0:
            self.fall()

    def fall(self):
        """It stays where it fell, sees nothing, gives no light and stops nobody."""
        self.object.tags = 'fallen'
        self.object.rigidbody.set_linear_velocity(0, 0)
        self.object.rigidbody.collides_with = 'Default'
        self.object.get_component('VisionComponent').enabled = False
        self.lamp.intensity = 0.0
        self.object.get_component('SpriteComponent').shader_params.flash = [0.0]
        self.show('death', loop=False)
        genie.publish('hero_down', player=self.player)
