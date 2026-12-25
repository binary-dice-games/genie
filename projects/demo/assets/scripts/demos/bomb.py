"""Physics demo: Space drops a bomb at the hero; after its fuse it pushes
every dynamic body in range with a radial impulse."""
import genie
from genie import Behaviour, Param, vec2
from scripts.common.demo import Buttons


class Bombs(Behaviour):
    radius: float = Param(130.0, 'Blast Radius', hint='World units.', range=(1, 1000))
    power: float = Param(900.0, 'Blast Power',
                         hint='Impulse at the center; fades to zero at the radius.', range=(0, 5000))

    def on_start(self):
        self.buttons = Buttons('Action')

    def on_tick(self, dt):
        if self.buttons.pressed('Action'):
            hero = genie.scene.find('Hero')
            if hero:
                self.start(self.bomb(hero.pose.position))

    def bomb(self, at):
        b = genie.scene.spawn('Bomb', at=at, components={
            'SpriteComponent': {'size_mode': 'Manual', 'width': 16.0, 'height': 16.0, 'image': 'textures/items.atlas#bomb'}})
        yield genie.wait_seconds(1.2)
        genie.scene.destroy(b)
        boom = genie.scene.spawn('Boom', at=at, components={
            'SpriteComponent': {'width': 64.0, 'height': 64.0, 'emissive': 1.0},
            'AnimatedSpriteComponent': {'image': 'textures/fx.atlas#explosion', 'animation': 'burst',
                                      'frame_rate': 14.0, 'loop': False}})
        boom.pose.sort_order = 100  # over the sprites around it (spec/27_sprite_sorting)
        for o in genie.scene.objects_with('RigidbodyComponent'):
            rb = o.rigidbody
            if str(rb.body_type) != 'Dynamic' or o.name == 'Hero':
                continue
            d = o.pose.position - at
            dist = (d.x * d.x + d.y * d.y) ** 0.5
            if 1.0 < dist < self.radius:
                k = self.power * (1.0 - dist / self.radius) / dist
                rb.apply_linear_impulse(x=d.x * k, y=d.y * k)
        yield genie.wait_seconds(0.6)
        genie.scene.destroy(boom)


class Shuttle(Behaviour):
    """A kinematic body moving back and forth."""
    speed: float = Param(50.0, 'Speed', hint='World units per second.', range=(0, 500))
    span: float = Param(120.0, 'Span', hint='World units moved to each side of the start.',
                        range=(0, 1000))

    def on_start(self):
        self.origin = self.object.pose.position.x
        self.dir = 1.0

    def on_tick(self, dt):
        x = self.object.pose.position.x
        if x > self.origin + self.span:
            self.dir = -1.0
        elif x < self.origin - self.span:
            self.dir = 1.0
        self.object.rigidbody.set_linear_velocity(x=self.speed * self.dir, y=0.0)


class Thud(Behaviour):
    """Plays the object's AudioSource on a collision."""
    def on_collide(self, other):
        a = self.object.get_component('AudioSourceComponent')
        if a:
            a.play()
