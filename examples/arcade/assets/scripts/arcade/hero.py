"""A hero: walks, throws and uses potions as its player wants, and takes what lies on the floor.
Every hero has this script; `player` tells them apart."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.party_camera as party_camera
import scripts.arcade.run as run
import scripts.arcade.sounds as sounds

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
        self.ready = False          # a potion for each press, not for each frame
        self.star = 0.0             # seconds left
        self.lantern = False
        self.burst = 0.0            # of light, from a potion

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
        self.own = run.players[player]
        self.numbers = data.hero(kind, self.own['powers'])
        self.object.anim.image = 'textures/' + kind + '.atlas#' + kind
        self.show('idle')
        self.tell()
        self.tell_things()

    def tell(self):
        self.own['health'] = self.health
        genie.publish('hero_health', player=self.player, kind=self.kind, health=self.health)

    def tell_things(self):
        """What he carries, as the names of their pictures."""
        things = ['potion-blue'] * self.own['potions']
        things += [power for power in data.POWERS if power in self.own['powers']]
        if self.lantern:
            things.append('lantern')
        if self.star > 0:
            things.append('star')
        genie.publish('hero_things', player=self.player, things=' '.join(things))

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
        if self.star > 0:
            self.twinkle(dt)

        self.shine()
        move = genie.input.action_value2d('Move', self.player)
        x, y = move.x, move.y
        length = math.sqrt(x * x + y * y)
        if length > 1:              # two keys at once are not faster than one
            x, y = x / length, y / length
        throws = genie.input.action_pressed('Throw', self.player)
        stands = throws and self.armed      # who throws does not run away, but can turn
        speed = 0.0 if stands else self.numbers['speed'] * CELL
        vx, vy = party_camera.hold(self.object, x * speed, y * speed)
        self.object.rigidbody.set_linear_velocity(vx, vy)
        if length > 0:
            self.object.pose.face(x, y)
            turn = round(math.atan2(y, x) / (math.pi / 4)) * (math.pi / 4)
            self.aim = (round(math.cos(turn)), round(math.sin(turn)))

        if not genie.input.action_pressed('Potion', self.player):
            self.ready = True
        elif self.ready:
            self.ready = False
            self.use_potion()

        if not throws:
            self.armed = True
        elif self.armed and self.wait <= 0:
            self.throw()
        if self.wait <= 0:
            self.show('walk' if length > 0 and not stands else 'idle')

    def shine(self):
        """Its lamp is the torch of the party: as that dies, light and view shrink."""
        part = run.light()
        if part > 0:
            far = part * (data.LANTERN if self.lantern else 1.0)
            self.lamp.range, self.lamp.inner_range = self.reach[0] * far, self.reach[1] * far
            self.eye.range = self.reach[2] * part
        here, lamps = self.object.pose.position, 0.0
        for hero in genie.scene.find_by_tag('hero'):        # itself too
            there = hero.pose.position
            away = math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2)
            lamps += max(0.0, 1 - away / self.lamp.range)
        bright = self.brightness * (0.4 + 0.6 * part) if part > 0 else 0.0
        if run.torch < 10:
            bright *= 0.85 + 0.15 * math.sin(genie.time.time * 23)
        self.burst = max(0.0, self.burst - genie.time.dt * 3)
        self.lamp.intensity = bright / max(1.0, lamps) + self.burst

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
        sounds.play_at(self.object, 'throw_' + weapon)

    # ── What lies on the floor ───────────────────────────────────────────────

    def offer(self, kind, points, thing):
        """Said by a thing it touches. What is of no use to him stays there for the others."""
        if self.health <= 0 or self.below or not self.use(kind):
            return
        genie.send(thing, 'rise')
        genie.publish('picked_up', kind=kind, points=points, player=self.player)
        self.tell_things()

    def use(self, kind):
        """Takes the effect of a thing, or tells that he has no use for it."""
        if kind in ('food', 'potion-red'):
            if self.health == 100:
                return False
            self.health = min(100, self.health + data.FOOD) if kind == 'food' else 100
            self.tell()
        elif kind == 'potion-blue':
            if self.own['potions'] == data.POTIONS:
                return False
            self.own['potions'] += 1
        elif kind in data.POWERS:
            powers = self.own['powers']
            if powers.get(kind, 0) == data.POWERS[kind]['most']:
                return False
            powers[kind] = powers.get(kind, 0) + 1
            self.numbers = data.hero(self.kind, powers)
        elif kind == 'lantern':
            if self.lantern:
                return False
            self.lantern = True
        elif kind == 'star':
            self.star = data.STAR
        return True                 # coins, keys and torches are the level's

    def use_potion(self):
        """A flash, and every monster he sees is hurt."""
        if self.own['potions'] == 0:
            return
        self.own['potions'] -= 1
        self.tell_things()
        self.burst = 1.5
        here = self.object.pose.position
        genie.publish('shake', x=here.x, y=here.y)
        sounds.play_at(self.object, 'boom')
        for monster in genie.scene.find_by_tag('monster'):
            if genie.vision.visibility_of(monster) > 0.5:
                genie.send(monster, 'hit', data.POTION * self.numbers['magic'])

    def twinkle(self, dt):
        """All colors, one after the other; slower in the last two seconds."""
        self.star = max(0.0, self.star - dt)
        picture = self.object.get_component('SpriteComponent')
        picture.shader_params.hue = [genie.time.time * (3 if self.star > 2 else 1) % 1 if self.star else 0.0]
        picture.emissive = 0.5 if self.star else 0.0
        if self.star == 0:
            self.tell_things()

    # ── Health ───────────────────────────────────────────────────────────────

    def hit(self, strength):
        """Something hits it, with a strength its armor makes smaller."""
        if self.health <= 0 or self.safe > 0 or self.star > 0 or self.below:
            return
        if not run.unhurt:
            self.health = max(0, self.health - max(1, strength - self.numbers['armor']))
        self.safe = self.safe_time
        self.tell()
        sounds.play_at(self.object, 'hurt')
        if self.health == 0:
            self.fall()

    def fall(self):
        """It stays where it fell, as a gravestone. Its powers are gone."""
        self.own['powers'] = {}
        self.lantern = False
        self.tell_things()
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
