"""A hero: walks and throws as its player wants. Every hero has this script; `player` tells them apart."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.party_camera as party_camera
import scripts.arcade.run as run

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
        self.below = False          # it took the stairs
        self.armed = False          # the press that joined the game does not throw

    def on_start(self):
        self.lamp = self.object.find_child('Lamp').light
        self.eye = self.object.get_component('VisionComponent')
        self.reach = (self.lamp.range, self.lamp.inner_range, self.eye.range)      # with a fresh torch

    def become(self, player, kind, health):
        """Said by who makes the hero."""
        self.player = player
        self.kind = kind
        self.health = health
        self.object.find_child('Ring').get_component('SpriteComponent').color = data.COLORS[player]
        self.numbers = data.HEROES[kind]
        self.object.anim.image = 'textures/' + kind + '.atlas#' + kind
        self.show('idle')
        self.tell()

    def tell(self):
        if self.player in run.players:
            run.players[self.player]['health'] = self.health
        genie.publish('hero_health', player=self.player, kind=self.kind, health=self.health)

    def show(self, animation, loop=True):
        anim = self.object.anim
        if anim.animation != animation or not loop:
            anim.animation = animation
            anim.loop = loop
            anim.playing = True

    def on_tick(self, dt):
        if self.health <= 0 or self.below:
            return
        self.wait -= dt
        if self.safe > 0:
            self.safe -= dt
            white = self.safe > 0 and self.safe % 0.2 > 0.1
            self.object.get_component('SpriteComponent').shader_params.flash = [1.0 if white else 0.0]

        self.shine()
        move = genie.input.action_value2d('Move', self.player)
        x, y = move.x, move.y
        length = math.sqrt(x * x + y * y)
        if length > 1:              # two keys at once are not faster than one
            x, y = x / length, y / length
        speed = self.numbers['speed'] * CELL
        vx, vy = party_camera.hold(self.object, x * speed, y * speed)
        self.object.rigidbody.set_linear_velocity(vx, vy)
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
        """Its lamp is the torch of the party: as that dies, light and view shrink."""
        part = run.light()
        if part > 0:
            self.lamp.range, self.lamp.inner_range = self.reach[0] * part, self.reach[1] * part
            self.eye.range = self.reach[2] * part
        here, lamps = self.object.pose.position, 0.0
        for hero in genie.scene.find_by_tag('hero'):        # itself too
            there = hero.pose.position
            away = math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2)
            lamps += max(0.0, 1 - away / self.lamp.range)
        bright = self.brightness * (0.4 + 0.6 * part) if part > 0 else 0.0
        if run.torch < 10:
            bright *= 0.85 + 0.15 * math.sin(genie.time.time * 23)
        self.lamp.intensity = bright / max(1.0, lamps)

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
        shot.pose.set_position(here.x, here.y, here.z)      # in front of him may be inside a wall
        genie.send(shot, 'fly', x, y, weapon, self.numbers['strength'])
        self.flying.append(shot)
        self.wait = self.pause
        self.show('attack', loop=False)

    def take(self, kind, points):
        """Said by a thing it touches."""
        if kind == 'food':
            self.health = min(100, self.health + data.FOOD)
            self.tell()
        genie.publish('picked_up', kind=kind, points=points, player=self.player)

    # ── Health ───────────────────────────────────────────────────────────────

    def hit(self, strength):
        """Something hits it, with a strength its armor makes smaller."""
        if self.health <= 0 or self.safe > 0 or self.below:
            return
        if not run.unhurt:
            self.health = max(0, self.health - max(1, strength - self.numbers['armor']))
        self.safe = self.safe_time
        self.tell()
        if self.health == 0:
            self.fall()

    def fall(self):
        """It stays where it fell, as a gravestone."""
        self.retire('fallen')
        self.show('death', loop=False)
        genie.publish('hero_down', player=self.player)

    def on_animation_end(self, name):
        if self.health <= 0 and name.startswith('death'):
            self.object.anim.animation = ''             # without one the sprite shows its own image
            self.object.get_component('SpriteComponent').image = 'textures/things.atlas#gravestone'

    def go_below(self):
        """Said by the stairs."""
        if self.health > 0 and not self.below:
            self.below = True
            self.retire('below')
            self.object.visible = False
            genie.publish('hero_below', player=self.player)

    def retire(self, tag):
        """It is no hero any more: sees nothing, gives no light, stops nobody, and nobody hunts it."""
        self.object.tags = tag
        self.object.rigidbody.set_linear_velocity(0, 0)
        self.object.rigidbody.collides_with = 'Default'
        self.object.get_component('VisionComponent').enabled = False
        self.lamp.intensity = 0.0
        self.object.find_child('Ring').visible = False
        self.object.get_component('SpriteComponent').shader_params.flash = [0.0]
