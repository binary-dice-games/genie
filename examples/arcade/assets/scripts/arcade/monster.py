"""A monster: sleeps, walks to the nearest hero, hits or shoots, falls."""
import math
import random
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.pickup as pickup
import scripts.arcade.sounds as sounds

CELL = 16
BODY = 5                            # the radius of its Rigidbody at size 1


class Monster(Behaviour):
    kind: str = Param('goblin', hint='One of data.MONSTERS')
    strain: str = Param('common', options=['young', 'common', 'cave', 'fire', 'giant', 'king'],
                        hint='Its size, color and strength')
    awake: bool = Param(False, hint='On: walks to the heroes at once')
    wakes: float = Param(8.0, 'Wakes At', hint='Cells to a hero who can be seen; 0: only a hit wakes it')
    far: float = Param(20.0, 'Gives Up At', hint='Cells to the nearest hero')
    reach: float = Param(0.9, hint='Cells')
    pause: float = Param(1.0, 'Time Between Hits', hint='Seconds')
    reload: float = Param(2.0, 'Time Between Shots', hint='Seconds, for who shoots')
    holds: str = Param('', hint='What it leaves besides coins, such as key; empty: nothing')

    def on_create(self):
        self.think_in = random.random() * 0.3       # not all in the same frame
        self.goal = None            # a place to walk to, straight
        self.path = []              # the places after it
        self.ticket = 0             # of a path that is being searched
        self.stop = 0.0             # stands until then: it hits or was hit
        self.flash = 0.0
        self.prey = None            # whom its blow is for
        self.blow = 0.0
        self.loaded = 0.0           # when it can shoot again
        self.step = 0.0             # of a giant, until the ground shakes again
        self.silent = 0.0           # seconds until it is heard, when nobody does anything to it

    def on_start(self):
        self.become(self.kind, self.strain, self.awake, self.far)

    def become(self, kind, strain, awake, far):
        """Said by who makes the monster."""
        self.far = far
        self.kind = kind
        self.strain = strain
        self.awake = awake
        self.numbers = data.monster(kind, strain)
        self.health = self.numbers['health']
        size = data.STRAINS[strain]['size']
        self.body = BODY * size
        self.heavy = size >= 2
        self.object.pose.scale = genie.vec2(size, size)
        data.dye(self.object.get_component('SpriteComponent'), strain, kind == 'rat')
        if strain == 'fire':
            genie.scene.instantiate('prefabs/ember.prefab', parent=self.object)
        self.object.anim.image = 'textures/' + self.numbers['picture'] + '.atlas#' + self.numbers['picture']
        self.show('idle')

    def show(self, animation, loop=True):
        anim = self.object.anim
        if anim.animation != animation or not loop:
            anim.animation = animation
            anim.loop = loop
            anim.playing = True

    def on_tick(self, dt):
        if self.flash > 0:
            self.flash -= dt
            if self.flash <= 0:
                self.object.get_component('SpriteComponent').shader_params.flash = [0.0]
        if self.health <= 0:
            return
        self.think_in -= dt
        if self.think_in <= 0:
            self.think_in = 0.3
            self.think()
        self.strike(dt)
        self.walk(dt)
        self.mutter(dt)
        if self.heavy:
            self.stamp(dt)

    # ── Thinking ─────────────────────────────────────────────────────────────

    def think(self):
        hero, away = self.nearest()
        if not hero or away > self.far:
            self.goal = None
            self.path = []
            return
        here, there = self.object.pose.position, hero.pose.position
        clear = self.level() == int(there.z // CELL) and self.way_is_clear(here, there)
        if not self.awake and clear and away < self.wakes:
            self.wake()
        if not self.awake:
            return
        if clear:
            self.path = []
            if self.numbers['keeps']:
                self.keep_away(hero, here, there, away)
                return
            near = away < self.arm()        # near enough: it stands, or it would push the hero around
            self.goal = None if near else (there.x, there.y)
            if near and self.stop <= 0:
                self.prey, self.blow, self.stop = hero, 0.2, self.pause
                self.object.pose.face(there.x - here.x, there.y - here.y)
                self.show('attack', loop=False)
        elif not self.ticket:
            self.ticket = genie.nav.request_path(self.scene, here.x, here.y, there.x, there.y, start_level=self.level(),
                                                 end_level=int(there.z // CELL), allow_drops=True)

    def wake(self):
        if not self.awake:
            self.awake = True
            genie.publish('monster_wakes', kind=self.kind)

    def keep_away(self, hero, here, there, away):
        """Who shoots comes near enough, steps back from who comes too near, and shoots in between."""
        keeps = self.numbers['keeps']
        self.goal = None
        if away > keeps + 1:
            self.goal = (there.x, there.y)
        elif away < keeps - 1:
            most = max(away, 0.1)
            back = genie.vec2(here.x + (here.x - there.x) / most, here.y + (here.y - there.y) / most)
            if self.way_is_clear(here, back):
                self.goal = (back.x, back.y)
        if away < keeps + 2 and genie.time.time > self.loaded and self.stop <= 0:
            self.loaded = genie.time.time + self.reload
            self.prey, self.blow, self.stop = hero, 0.3, 0.6
            self.object.pose.face(there.x - here.x, there.y - here.y)
            self.show('attack', loop=False)

    def arm(self):
        """How far it reaches, in cells: the larger, the farther."""
        return self.reach + (self.body - BODY) / CELL

    def nearest(self):
        here, best, nearest = self.object.pose.position, None, 9999.0
        for hero in genie.scene.find_by_tag('hero'):
            there = hero.pose.position
            away = math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2) / CELL
            if away < nearest:
                best, nearest = hero, away
        return best, nearest

    def level(self):
        return int(self.object.pose.position.z // CELL)

    def way_is_clear(self, here, there):
        hit = genie.physics.circle_cast(self.scene, here.x, here.y, there.x, there.y, self.body - 1, ignore=self.object,
                                        level=self.level(), layers='Default,Building')
        return not hit.hit

    # ── Moving and hitting ───────────────────────────────────────────────────

    def walk(self, dt):
        if self.ticket:
            answer = genie.nav.take_path(self.ticket)
            if answer.status != 'pending':
                self.ticket = 0
                if answer.status == 'ready' and answer.found:
                    self.path = [(answer.points[i].x, answer.points[i].y) for i in range(1, len(answer.points))]
                    self.goal = self.path.pop(0) if self.path else None
        x, y = 0.0, 0.0
        self.stop -= dt
        if self.goal and self.stop <= 0:
            here = self.object.pose.position
            x, y = self.goal[0] - here.x, self.goal[1] - here.y
            away = math.sqrt(x * x + y * y)
            if away < 3:
                self.goal = self.path.pop(0) if self.path else None
            speed = self.numbers['speed'] * CELL / max(away, 1)
            x, y = x * speed, y * speed
            self.object.pose.face(x, y)
        self.object.rigidbody.set_linear_velocity(x, y)
        if self.stop <= 0:
            self.show('walk' if x or y else 'idle')

    def stamp(self, dt):
        """The ground shakes a little under its steps."""
        self.step -= dt
        if self.step <= 0 and self.goal and self.stop <= 0:
            self.step = 0.5
            genie.publish('shake', x=self.object.pose.position.x, y=self.object.pose.position.y)

    def say(self, volume):
        """The larger, the deeper."""
        sounds.play_at(self.object, self.numbers['picture'], volume, math.sqrt(BODY / self.body))

    def mutter(self, dt):
        """Who is awake can be heard, also where nobody sees it yet."""
        if self.awake:
            self.silent -= dt
            if self.silent <= 0:
                self.silent = random.uniform(4.0, 12.0)
                self.say(0.3)

    def strike(self, dt):
        """The blow falls a moment after it began: who steps back in time is not hit."""
        if self.prey:
            self.blow -= dt
            if self.blow <= 0:
                hero, self.prey = self.prey, None
                if hero and hero.has_tag('hero') and self.numbers['keeps']:
                    self.shoot(hero)
                elif hero and hero.has_tag('hero'):
                    here, there = self.object.pose.position, hero.pose.position
                    if math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2) < (self.arm() + 0.3) * CELL:
                        genie.send(hero, 'hit', self.numbers['strength'])

    def shoot(self, hero):
        here, there = self.object.pose.position, hero.pose.position
        x, y = there.x - here.x, there.y - here.y
        away = max(math.sqrt(x * x + y * y), 1.0)
        spell = genie.scene.instantiate('prefabs/spell.prefab', name='Spell', layer='World')
        spell.pose.set_position(here.x + x / away * 6, here.y + y / away * 6, here.z)
        genie.send(spell, 'fly', x / away, y / away, 'fireball', self.numbers['strength'])
        sounds.play_at(self.object, 'throw_fireball')

    def hit(self, strength):
        """A weapon hits it."""
        if self.health <= 0:
            return
        self.health -= strength
        self.wake()
        self.flash = 0.1
        self.object.get_component('SpriteComponent').shader_params.flash = [1.0]
        if self.strain != 'king':                   # nothing holds the King
            self.prey = None
        sounds.play_at(self.object, 'hit')
        self.say(0.6)
        if self.health > 0:
            if self.strain != 'king':
                self.stop = 0.2
                self.show('hurt', loop=False)
        else:
            self.prey = None
            self.object.tags = ''
            self.object.rigidbody.set_linear_velocity(0, 0)
            self.object.rigidbody.collides_with = 'None'
            self.show('death', loop=False)
            self.leave_things()

    def leave_things(self):
        """Coins for its points, and now and then food."""
        here = self.object.pose.position
        pickup.drop(here.x, here.y, here.z, 'coins', self.numbers['points'], data.GOES)
        if self.holds:
            pickup.drop(here.x - 12, here.y, here.z, self.holds)
        if random.random() < data.DROPS_FOOD:
            pickup.drop(here.x + 8, here.y, here.z, 'food', 0, data.GOES)

    def on_animation_end(self, name):
        if self.health <= 0:
            genie.scene.destroy(self.object)
