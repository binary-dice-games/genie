"""The camera: on the middle of all heroes, never outside the level."""
import genie
from genie import Behaviour, Param, vec2

CELL = 16


class PartyCamera(Behaviour):
    speed: float = Param(6.0, hint='How fast it follows; higher is stiffer')
    level: vec2 = Param(vec2(44.0, 23.0), hint='Size of the level in cells')
    view: vec2 = Param(vec2(426.7, 240.0), hint='What a 16:9 picture shows, in units')

    def middle(self):
        """Where the camera belongs, or None while nobody plays."""
        heroes = genie.scene.find_by_tag('hero')
        if not heroes:
            return None
        xs = [hero.pose.position.x for hero in heroes]
        ys = [hero.pose.position.y - hero.pose.position.z for hero in heroes]   # a raised floor is higher in the picture
        wide, high = genie.camera.view_size or (self.view.x, self.view.y)
        return (self.inside((min(xs) + max(xs)) / 2, wide, self.level.x * CELL),
                self.inside((min(ys) + max(ys)) / 2, high, self.level.y * CELL))

    def inside(self, at, seen, size):
        if seen >= size:
            return size / 2
        return genie.clamp(at, seen / 2, size - seen / 2)

    def on_late_tick(self, dt):
        to = self.middle()
        if to:
            p = self.object.pose.position
            part = min(1.0, self.speed * dt)
            self.object.pose.position = vec2(p.x + (to[0] - p.x) * part, p.y + (to[1] - p.y) * part)
