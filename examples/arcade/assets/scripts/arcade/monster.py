"""A monster: sleeps, walks to the nearest hero, hits, falls."""
import math
import random
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data

CELL = 16
BODY = 5                            # the radius of its Rigidbody


class Monster(Behaviour):
    kind: str = Param('goblin', hint='One of data.MONSTERS')
    awake: bool = Param(False, hint='On: walks to the heroes at once')
    wakes: float = Param(8.0, 'Wakes At', hint='Cells to a hero who can be seen; 0: only a hit wakes it')
    far: float = Param(20.0, 'Gives Up At', hint='Cells to the nearest hero')
    reach: float = Param(0.9, hint='Cells')
    pause: float = Param(1.0, 'Time Between Hits', hint='Seconds')

    def on_create(self):
        self.think_in = random.random() * 0.3       # not all in the same frame
        self.goal = None            # a place to walk to, straight
        self.path = []              # the places after it
        self.ticket = 0             # of a path that is being searched
        self.stop = 0.0             # stands until then: it hits or was hit
        self.flash = 0.0
        self.prey = None            # whom its blow is for
        self.blow = 0.0

    def on_start(self):
        self.become(self.kind, self.awake)

    def become(self, kind, awake):
        """Said by who makes the monster."""
        self.kind = kind
        self.awake = awake
        self.numbers = data.MONSTERS[kind]
        self.health = self.numbers['health']
        self.object.anim.image = 'textures/' + kind + '.atlas#' + kind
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

    # ── Thinking ─────────────────────────────────────────────────────────────

    def think(self):
        hero, away = self.nearest()
        if not hero or away > self.far:
            self.goal = None
            self.path = []
            return
        here, there = self.object.pose.position, hero.pose.position
        clear = self.level() == int(there.z // CELL) and self.way_is_clear(here, there)
        if not self.awake:
            self.awake = clear and away < self.wakes
        if not self.awake:
            return
        if clear:
            near = away < self.reach        # near enough: it stands, or it would push the hero around
            self.goal = None if near else (there.x, there.y)
            self.path = []
            if near and self.stop <= 0:
                self.prey, self.blow, self.stop = hero, 0.2, self.pause
                self.object.pose.face(there.x - here.x, there.y - here.y)
                self.show('attack', loop=False)
        elif not self.ticket:
            self.ticket = genie.nav.request_path(self.scene, here.x, here.y, there.x, there.y, start_level=self.level(),
                                                 end_level=int(there.z // CELL), allow_drops=True)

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
        hit = genie.physics.circle_cast(self.scene, here.x, here.y, there.x, there.y, BODY - 1, ignore=self.object,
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

    def strike(self, dt):
        """The blow falls a moment after it began: who steps back in time is not hit."""
        if self.prey:
            self.blow -= dt
            if self.blow <= 0:
                hero, self.prey = self.prey, None
                if hero and hero.has_tag('hero'):
                    here, there = self.object.pose.position, hero.pose.position
                    if math.sqrt((there.x - here.x) ** 2 + (there.y - here.y) ** 2) < (self.reach + 0.3) * CELL:
                        genie.send(hero, 'hit', self.numbers['strength'])

    def hit(self, strength):
        """A weapon hits it."""
        if self.health <= 0:
            return
        self.health -= strength
        self.awake = True
        self.flash = 0.1
        self.object.get_component('SpriteComponent').shader_params.flash = [1.0]
        self.prey = None
        if self.health > 0:
            self.stop = 0.2
            self.show('hurt', loop=False)
        else:
            self.object.tags = ''
            self.object.rigidbody.set_linear_velocity(0, 0)
            self.object.rigidbody.collides_with = 'None'
            self.show('death', loop=False)
            genie.publish('monster_down', kind=self.kind)

    def on_animation_end(self, name):
        if self.health <= 0:
            genie.scene.destroy(self.object)
