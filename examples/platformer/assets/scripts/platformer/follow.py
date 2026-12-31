"""The camera: a little ahead of the hero, never outside the level."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Follow(Behaviour):
    ahead: float = Param(28.0, hint='How far the camera looks ahead, in units')
    speed: float = Param(5.0, hint='How fast it follows; higher is stiffer')
    low: float = Param(118.0, 'Lowest Height')
    high: float = Param(170.0, 'Highest Height')
    half_width: float = Param(213.0, hint='Half of what the picture shows of the play row')

    def on_start(self):
        self.jump()

    def target(self):
        hero = level.hero.object.pose
        x = hero.position.x + self.ahead * hero.scale.x
        return (genie.clamp(x, self.half_width, level.now.width - self.half_width),
                genie.clamp(hero.position.z + 20, self.low, self.high))

    def jump(self):
        x, z = self.target()
        self.object.pose.set_position(x, self.object.pose.position.y, z)

    def on_late_tick(self, dt):
        if level.hero is None or not level.hero.object:
            return
        x, z = self.target()
        p = self.object.pose.position
        part = min(1.0, self.speed * dt)
        self.object.pose.set_position(p.x + (x - p.x) * part, p.y, p.z + (z - p.z) * part)
