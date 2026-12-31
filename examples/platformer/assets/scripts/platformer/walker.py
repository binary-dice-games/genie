"""The TV: walks to and fro."""
from scripts.platformer.enemy import Enemy


class Walker(Enemy):
    def on_start(self):
        self.play('run')

    def on_tick(self, dt):
        if self.alive:
            self.walk(self.speed)
