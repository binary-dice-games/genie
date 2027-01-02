"""The ball of the cannon: flies straight until it meets the hero or a wall."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Shot(Behaviour):
    speed: float = Param(130.0, hint='Units a second')
    time: float = Param(4.0, hint='Seconds until it is gone')

    def on_create(self):
        self.way = -1

    def fly(self, way):
        self.way = way

    def on_tick(self, dt):
        p = self.object.pose.position
        x = p.x + self.way * self.speed * dt
        self.time -= dt
        wall = genie.physics.ray_cast(self.scene, p.x, -p.z, x + self.way * 5, -p.z, ignore=self.object,
                                        layers='Default')
        if self.time <= 0 or wall.hit:
            genie.scene.destroy(self.object)
        else:
            self.object.pose.set_position(x, p.y, p.z)

    def on_enter(self, other):
        if other.has_tag('hero'):
            level.hero.hurt()
            genie.scene.destroy(self.object)
