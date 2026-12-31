"""The camera: a little ahead of the hero, never outside the level."""
import genie
from genie import Behaviour, Param, vec2
import scripts.platformer.level as level


class Follow(Behaviour):
    ahead: float = Param(28.0, hint='How far the camera looks ahead, in units')
    speed: float = Param(5.0, hint='How fast it follows; higher is stiffer')
    low: float = Param(118.0, 'Lowest Height')
    high: float = Param(170.0, 'Highest Height')
    view: vec2 = Param(vec2(426.7, 240.0), hint='What a 16:9 picture shows, for which the heights are made')

    def on_start(self):
        self.jump()

    def target(self):
        hero = level.hero.object.pose
        x = hero.position.x + self.ahead * hero.scale.x
        # Other screens show more on one side (genie.project: video.fit).
        wide, high = genie.camera.view_size or (self.view.x, self.view.y)
        more = max(0.0, high - self.view.y) / 2
        return (genie.clamp(x, wide / 2, max(wide / 2, level.now.width - wide / 2)),
                genie.clamp(hero.position.z + 20, self.low + more, self.high + more))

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
