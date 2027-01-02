"""The camera: on the middle of all heroes, never outside the level. Nobody walks out of its picture."""
import math
import genie
from genie import Behaviour, Param, vec2
import scripts.arcade.brightness as brightness

CELL = 16
EDGE = vec2(56.0, 64.0)             # of the picture, both sides together, where no hero goes


def hold(hero, x, y):
    """The part of the velocity (x, y) that keeps a hero in one picture with the others."""
    wide, high = genie.camera.view_size or (426.7, 240.0)
    here = hero.pose.position
    for other in genie.scene.find_by_tag('hero'):
        there = other.pose.position
        dx, dy = here.x - there.x, (here.y - here.z) - (there.y - there.z)
        if abs(dx) > wide - EDGE.x and dx * x > 0:
            x = 0.0
        if abs(dy) > high - EDGE.y and dy * y > 0:
            y = 0.0
    return x, y


class PartyCamera(Behaviour):
    speed: float = Param(6.0, hint='How fast it follows; higher is stiffer')
    level: vec2 = Param(vec2(44.0, 23.0), hint='Size of the level in cells')
    view: vec2 = Param(vec2(426.7, 240.0), hint='What a 16:9 picture shows, in units')

    def on_create(self):
        self.at = None              # its place without the shaking
        self.shaking = 0.0          # seconds
        self.subscribe('shake', self.on_shake)

    def on_shake(self, event):
        here, far = self.object.pose.position, self.view
        if abs(event['params']['x'] - here.x) < far.x / 2 and abs(event['params']['y'] - here.y) < far.y / 2:
            self.shaking = 0.2

    def middle(self):
        """Where the camera belongs, or None while nobody plays."""
        heroes = genie.scene.find_by_tag('hero')
        if not heroes:
            return None
        xs = [hero.pose.position.x for hero in heroes]
        # A raised floor is higher in the picture.
        ys = [hero.pose.position.y - hero.pose.position.z for hero in heroes]
        wide, high = genie.camera.view_size or (self.view.x, self.view.y)
        return (self.inside((min(xs) + max(xs)) / 2, wide, self.level.x * CELL),
                self.inside((min(ys) + max(ys)) / 2, high, self.level.y * CELL))

    def inside(self, at, seen, size):
        if seen >= size:
            return size / 2
        return genie.clamp(at, seen / 2, size - seen / 2)

    def on_late_tick(self, dt):
        brightness.apply(self.object)
        to = self.middle()
        if to:
            p = self.at or self.object.pose.position
            part = min(1.0, self.speed * dt)
            self.at = vec2(p.x + (to[0] - p.x) * part, p.y + (to[1] - p.y) * part)
            self.shaking = max(0.0, self.shaking - dt)
            shake = math.sin(self.shaking * 60) * self.shaking * 5      # one unit at most
            self.object.pose.position = vec2(self.at.x, self.at.y + shake)
