"""The frog: walks; stops and shoots its tongue when the hero is near."""
import genie
from genie import Param
import scripts.platformer.level as level
from scripts.platformer.enemy import Enemy


class Licker(Enemy):
    reach: float = Param(48.0, hint='Length of the tongue, in units')
    pause: float = Param(1.0, hint='Seconds between two attacks')

    def on_start(self):
        self.attacking = False
        self.wait = 0.0

    def on_tick(self, dt):
        if not self.alive:
            return
        if self.attacking:
            self.object.rigidbody.set_linear_velocity(0, self.object.rigidbody.velocity.y)
            return
        self.play('run')
        self.walk(self.speed)
        self.wait -= dt
        at = self.hero_at()
        if self.wait <= 0 and at and 0 < at[0] < self.reach + 6 and -12 < at[1] < 24:
            self.attacking = True
            self.start(self.attack())

    def attack(self):
        self.play('attack')
        yield genie.wait_seconds(4 / 20)
        lick = 0.0
        genie.publish('tongue_shot')
        while lick < 2 / 20 and self.alive:             # the tongue is out for two frames
            hit = self.ray(0, 18, self.way * self.reach, 18, layers='Hero')
            if hit.hit:
                level.hero.hurt()
            lick += genie.time.dt
            yield genie.next_frame()
        yield genie.wait_seconds(2 / 20)
        self.wait = self.pause
        self.attacking = False
